// eppp (PPP-over-SPI) client uplink to the C6 gateway. Ported from the Phase-1
// spike bringup/s3-eppp/src/main.cpp: eppp_connect() as SPI master, then
// esp_netif_set_default_netif() + a static DNS (no DNS is pushed over PPP here),
// exactly the Phase-1 finding #3 recipe. Here it runs in a background task so the
// deck boots into the launcher regardless of whether the C6 is powered.
#include "net_link.h"
#include "deck_core.h"      // deck::C6Role / deck::c6_role()
#include "c6_client.h"      // c6_set_mode()

#include <Arduino.h>
#include <Preferences.h>
#include <string.h>

#include "esp_netif.h"           // esp_netif_t / esp_ip4_addr_t — MUST precede eppp_link.h
#include "esp_event.h"
#include "driver/spi_common.h"   // SPI2_HOST
#include "eppp_link.h"           // PPP-over-SPI client (espressif/eppp_link)
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// ---- S3-side SPI master pins (👤 Task 4 Step 2: final deck wiring) ----
// The soldered pair (bringup/RESULT-phase1.md "Final wiring"):
//   S3 GPIO43 (U0TXD) -> C6 GPIO19 (MOSI)
//   S3 GPIO44 (U0RXD) <- C6 GPIO20 (MISO)
//   S3 GPIO18 (SCLK)   -> C6 GPIO18
//   S3 GPIO17 (CS)     -> C6 GPIO21
//   S3 GPIO3  (INTR)   -> C6 GPIO3
// MUST avoid GPIO19/20 (ESP32-S3 native USB D-/D+: driving them for SPI kills
// the USB-Serial console at runtime) — hence MOSI/MISO on the UART0 pads; the
// deck console is USB-CDC (TinyUSB), so UART0 is free.
//
// The same GPIO43/44 pair doubles as the sniffer's UART (see net_link_mode_t):
// in gateway mode they carry SPI, in sniffer mode they carry UART. The C6 runs
// one role at a time (it has a single 2.4 GHz radio shared by WiFi6/BLE/802.15.4),
// so the two never contend. See
// docs/superpowers/plans/2026-12-12-decker-c6-dual-role-sniffer-gateway.md.
#define LINK_SPI_HOST   SPI2_HOST
#define LINK_SCLK       18
#define LINK_MOSI       43   // UART0 TXD pad (NOT 19 = USB D-)
#define LINK_MISO       44   // UART0 RXD pad (NOT 20 = USB D+)
#define LINK_CS         17
#define LINK_INTR        3

// Sniffer-role UART on the SAME two pads (gateway mode: SPI MOSI/MISO).
// The solder fixes each wire's DIRECTION, so the UART roles are the mirror of
// the SPI roles on the same pair:
//   wire S3_43 <-> C6_19 : SPI was S3->C6 (MOSI) -> UART: S3 TX -> C6 RX
//   wire S3_44 <-> C6_20 : SPI was C6->S3 (MISO) -> UART: C6 TX -> S3 RX
#define LINK_SNIFF_RX   44   // U0RXD pad <- C6 GPIO20 (TX)
#define LINK_SNIFF_TX   43   // U0TXD pad -> C6 GPIO19 (RX)
#define LINK_FREQ_HZ    (5 * 1000 * 1000)    // 5MHz: 10MHz was marginal on the
                                             // provisional wiring (slow/failing
                                             // control RPCs); must match C6 slave.

static const char *TAG = "net_link";

static volatile bool  s_up      = false;
static volatile bool  s_running = false;   // a link task is live
static esp_netif_t   *s_netif   = nullptr;
static volatile net_link_state_t s_state = NET_LINK_STATE_DOWN;

// ---------------------------------------------------------------------------
// Role flag — which transport the deck expects on the C6 link.
//
// The C6 runs ONE role at a time (gateway XOR sniffer). The deck must know
// which one, because in gateway mode it drives SPI over GPIO43/44 and in
// sniffer mode the app-sniffer app drives UART over the very same pads.
//
// The control channel that could tell the deck ("mode=gateway|sniffer" in
// c6_control.c) rides on the eppp/PPP link, so it is unavailable once the C6
// is in sniffer mode — the deck cannot ask over the wire. The roles are
// therefore switched EXPLICITLY on both sides, C6 first:
//   * C6: "mode=sniffer" over its USB-serial console, or over the control
//     channel while eppp is still up. c6_mode_set() persists it to NVS and the
//     C6 reboots into that role.
//   * deck: this flag, written by "mode ..." on the deck's USB-serial console
//     (net_link_serial_exec_line). It only selects the transport; it does not
//     talk to the C6.
//
// Missing/corrupt flag -> gateway (the safe default: the deck keeps its
// network, and the sniffer app simply sees no frames).
// ---------------------------------------------------------------------------
static net_link_mode_t s_mode = NET_LINK_MODE_GATEWAY;

net_link_mode_t net_link_mode_get(void) {
  Preferences prefs;
  if (!prefs.begin("decklink", true)) return NET_LINK_MODE_GATEWAY;
  uint8_t v = prefs.getUChar("mode", (uint8_t)NET_LINK_MODE_GATEWAY);
  prefs.end();
  if (v != (uint8_t)NET_LINK_MODE_GATEWAY && v != (uint8_t)NET_LINK_MODE_SNIFFER) {
    return NET_LINK_MODE_GATEWAY;
  }
  return (net_link_mode_t)v;
}

bool net_link_mode_set(net_link_mode_t m) {
  Preferences prefs;
  if (!prefs.begin("decklink", false)) return false;
  prefs.putUChar("mode", (uint8_t)m);
  prefs.end();
  s_mode = m;
  ESP_LOGW(TAG, "role -> %s (takes effect after reboot)",
           m == NET_LINK_MODE_SNIFFER ? "sniffer" : "gateway");
  return true;
}

// USB-serial console command: "mode gateway" | "mode sniffer" | "mode".
void net_link_serial_exec_line(const String &line) {
  const char *s = line.c_str();
  if (strncmp(s, "mode", 4) != 0) return;
  const char *arg = s + 4;
  while (*arg == ' ') arg++;
  if (*arg == 0) {
    // Read from NVS rather than the cache: the cache is only primed by
    // net_link_start(), and the query must reflect the persisted value.
    net_link_mode_t m = net_link_mode_get();
    Serial.printf("[mode] %s\n", m == NET_LINK_MODE_SNIFFER ? "sniffer" : "gateway");
    return;
  }
  if (strcmp(arg, "gateway") == 0) {
    net_link_mode_set(NET_LINK_MODE_GATEWAY);
  } else if (strcmp(arg, "sniffer") == 0) {
    net_link_mode_set(NET_LINK_MODE_SNIFFER);
  } else {
    Serial.printf("[mode] unknown role '%s' (use gateway|sniffer)\n", arg);
  }
}

static void net_link_task(void *)
{
  eppp_config_t cfg = EPPP_DEFAULT_CLIENT_CONFIG();
  cfg.transport     = EPPP_TRANSPORT_SPI;
  cfg.spi.host      = LINK_SPI_HOST;
  cfg.spi.sclk      = LINK_SCLK;
  cfg.spi.mosi      = LINK_MOSI;
  cfg.spi.miso      = LINK_MISO;
  cfg.spi.cs        = LINK_CS;
  cfg.spi.intr      = LINK_INTR;
  cfg.spi.is_master = true;             // S3 = SPI master / PPP client
  cfg.spi.freq      = LINK_FREQ_HZ;

  ESP_LOGI(TAG, "eppp_connect: bringing PPP link up over SPI to C6...");
  esp_netif_t *n = eppp_connect(&cfg);  // blocks in THIS task until the link is up
  if (n == nullptr) {
    ESP_LOGE(TAG, "eppp_connect failed");
    s_running = false;
    vTaskDelete(nullptr);
    return;
  }

  // Client installs its own default route + DNS (nothing is pushed over PPP).
  esp_netif_set_default_netif(n);
  esp_netif_dns_info_t dns = {};
  dns.ip.type            = ESP_IPADDR_TYPE_V4;
  dns.ip.u_addr.ip4.addr = esp_netif_htonl(0x08080808);   // 8.8.8.8
  esp_netif_set_dns_info(n, ESP_NETIF_DNS_MAIN, &dns);

  esp_netif_ip_info_t ip = {};
  esp_netif_get_ip_info(n, &ip);
  ESP_LOGI(TAG, "LINK_UP, S3 IP " IPSTR " (gw " IPSTR ")", IP2STR(&ip.ip), IP2STR(&ip.gw));

  s_netif = n;
  s_up    = true;
  s_state = NET_LINK_STATE_UP;
  vTaskDelete(nullptr);
}

bool net_link_start(void)
{
  if (s_running) return true;           // idempotent: task already live

  s_mode = net_link_mode_get();

  // Sniffer role: the C6 is not an eppp server, it streams 802.15.4 frames as
  // plain text over UART on the same GPIO43/44 pads. Do NOT bring the SPI
  // transport up — it would claim those pads and starve the UART.
  //
  // The UART is opened HERE rather than in the app's enter(): the C6 starts
  // streaming the moment it boots, and the Arduino default RX buffer is only
  // 256 bytes (~22 ms at 115200), so an unopened port would overflow and drop
  // frames. The app-sniffer app re-uses this port (Serial1.begin is idempotent
  // for the same pins) and drains it in its render loop.
  if (s_mode == NET_LINK_MODE_SNIFFER) {
    // Buffer size must be set BEFORE begin() — Arduino refuses to resize a
    // running port ("RX Buffer can't be resized when Serial is already
    // running"). The default 256 B is ~22 ms at 115200.
    Serial1.setRxBufferSize(4096);
    Serial1.begin(115200, SERIAL_8N1, LINK_SNIFF_RX, LINK_SNIFF_TX);
    s_state = NET_LINK_STATE_SNIFFER_ROLE;
    ESP_LOGW(TAG, "role=sniffer: GPIO44/43 = UART (RX/TX); no eppp");
    s_running = true;                   // nothing else to start; keep idempotency
    return true;
  }

  // The native WiFi driver used to pull these up; with it gone the eppp client
  // must ensure the netif stack + default event loop exist. Both are idempotent —
  // ESP_ERR_INVALID_STATE just means arduino already did it, which is fine.
  esp_netif_init();
  esp_event_loop_create_default();

  s_running = true;
  s_state = NET_LINK_STATE_CONNECTING;
  if (xTaskCreate(net_link_task, "net_link", 4096, nullptr, 5, nullptr) != pdPASS) {
    ESP_LOGE(TAG, "failed to spawn link task");
    s_running = false;
    s_state = NET_LINK_STATE_DOWN;
    return false;  }
  return true;
}

bool net_link_up(void) { return s_up; }

net_link_state_t net_link_state(void) { return s_state; }

// ---------------------------------------------------------------------------
// Auto role-switch.
//
// The C6 runs one role at a time. The deck's own role flag lives in its NVS
// and the C6's in the C6's NVS, and the only thing that can move the C6's
// flag is the control channel -- which rides on the PPP link, so it is
// available exactly while the C6 is in gateway role.
//
// That gives a clean one-way path into sniffer mode:
//   1. the deck is in gateway role, PPP is up -> ask the C6 to switch
//      ("mode=sniffer" over the control channel). The C6 acks, persists the
//      flag and reboots.
//   2. the C6 comes up in sniffer role and announces it with a
//      "# role=sniffer" line on GPIO44.
//
// Step 2 needs the deck to LISTEN on GPIO44 while eppp still owns the pads.
// That is safe: the wire directions are the same for both transports --
// GPIO43 is S3->C6 in SPI (MOSI) and S3->C6 in UART (TX), GPIO44 is C6->S3 in
// both (MISO / UART RX). So a UART receiver on GPIO44 can listen while the
// eppp SPI master keeps running; reading a pin never disturbs the other
// peripheral on it.
//
// Once the role line arrives, the deck switches to sniffer role: the eppp
// link is torn down (the C6 is no longer a PPP server) and GPIO43/44 are
// handed over to the UART.
// ---------------------------------------------------------------------------
static volatile bool s_switch_pending = false;   // asked the C6 to switch
static volatile bool s_c6_sniffer = false;        // the C6 said it is a sniffer

// Open a UART receiver on GPIO44 without disturbing eppp's use of the pads.
// Serial1.begin() would re-configure the pins and break the SPI master, so
// the listener uses the raw UART driver on a spare peripheral... which does
// not exist on the S3 (UART1 is the only free one and it is the same port
// eppp does not use -- eppp uses SPI2, not UART).
//
// eppp uses SPI2_HOST, so UART1 is free even in gateway role. Starting
// Serial1 with the SAME pins is the problem (it re-muxes GPIO43/44); but the
// S3's GPIO matrix can route UART1's RX to GPIO44 while leaving GPIO43 to
// SPI2. Serial1.begin(rx=44, tx=-1) does exactly that: RX on GPIO44, TX
// unconnected.
static bool s_listener_open = false;

static void role_listener_task(void *);
static void net_link_notify_c6_role_impl(bool is_sniffer);

static void start_role_listener()
{
  if (s_listener_open) return;
  // RX on GPIO44 only; leave TX alone (-1) so the pin matrix does not claim
  // GPIO43 (SPI2's MOSI) and the eppp link keeps working.
  Serial1.setRxBufferSize(1024);
  Serial1.begin(115200, SERIAL_8N1, LINK_SNIFF_RX, -1);
  s_listener_open = true;
  if (xTaskCreate(role_listener_task, "role_listen", 3072, nullptr, 3, nullptr) != pdPASS) {
    s_listener_open = false;
  }
}

// The C6's role announcement, as seen on GPIO44.
//
// NOTE: this does NOT run its own reader task. The sniffer APP owns Serial1
// (it drains the frame stream) and would race a second reader for the same
// bytes -- whoever reads first wins, and the "# role=..." line could easily
// be swallowed by the app. So the app parses the line and reports it here via
// net_link_notify_c6_role(); the core then decides whether to follow.
//
// That is why the listener is only started when the app is NOT running (e.g.
// the user asked for a switch from the USB console): in that case nobody else
// reads the port.
static void role_listener_task(void *)
{
  char line[64];
  int len = 0;
  for (;;) {
    while (Serial1.available()) {
      char c = (char)Serial1.read();
      if (c == '\n' || c == '\r') {
        if (len > 0) {
          line[len] = 0;
          if (strncmp(line, "# role=", 7) == 0) {
            net_link_notify_c6_role_impl(strcmp(line + 7, "sniffer") == 0);
          }
          len = 0;
        }
      } else if (len < (int)sizeof(line) - 1) {
        line[len++] = c;
      } else {
        len = 0;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

// Ask the C6 to switch to sniffer role. The deck follows automatically once
// the C6 announces its new role. Returns false if the request could not be
// delivered (e.g. no PPP link).
static bool request_sniffer_impl(void)
{
  if (s_mode != NET_LINK_MODE_GATEWAY) {
    ESP_LOGW(TAG, "sniffer switch skipped: deck role is already sniffer");
    return true;                                      // already there
  }
  if (!net_link_up()) {
    ESP_LOGW(TAG, "sniffer switch skipped: no PPP link to the C6");
    return false;                                     // no control channel
  }
  // Set the flag BEFORE sending the command: the C6 acks and reboots
  // immediately, and its "# role=sniffer" line can come back before
  // c6_set_mode() has even returned. Setting it afterwards would lose the
  // announcement and leave the deck stuck in gateway role.
  s_switch_pending = true;
  if (!c6_set_mode("sniffer")) {
    s_switch_pending = false;
    return false;
  }
  start_role_listener();
  ESP_LOGW(TAG, "asked the C6 to switch to sniffer role");
  return true;
}

// True once the C6 has announced that it is in sniffer role.
static bool c6_is_sniffer_impl(void) { return s_c6_sniffer; }

// Called when a "# role=..." line arrives on the wire. If we had asked for a
// switch and the C6 says it is now a sniffer, follow it: the eppp link is
// dead anyway (the C6 is no longer a PPP server), so hand the pads over to
// the UART.
static void net_link_notify_c6_role_impl(bool is_sniffer)
{
  s_c6_sniffer = is_sniffer;
  ESP_LOGW(TAG, "C6 role announced: %s (switch_pending=%d)",
           is_sniffer ? "sniffer" : "gateway", (int)s_switch_pending);
  // Follow the C6 into sniffer role whenever it says so — not only when we
  // asked for it. The C6's flag lives in the C6's NVS and can be changed from
  // its own USB console, and once the C6 is a sniffer the PPP link is gone,
  // so the deck could never ask it to switch back. The announcement on the
  // wire is the only channel left, and it is authoritative.
  if (!is_sniffer) return;
  net_link_mode_set(NET_LINK_MODE_SNIFFER);
  ESP_LOGW(TAG, "C6 switched to sniffer role; following it");
  // Re-open the port with TX enabled (the listener had TX off).
  Serial1.end();
  s_listener_open = false;
  Serial1.setRxBufferSize(4096);
  Serial1.begin(115200, SERIAL_8N1, LINK_SNIFF_RX, LINK_SNIFF_TX);
  s_state = NET_LINK_STATE_SNIFFER_ROLE;
}

namespace deck {
C6Role c6_role() {
  return net_link_mode_get() == NET_LINK_MODE_SNIFFER ? C6Role::Sniffer
                                                      : C6Role::Gateway;
}
bool net_link_request_sniffer(void) { return request_sniffer_impl(); }
bool net_link_c6_is_sniffer(void) { return c6_is_sniffer_impl(); }
void net_link_notify_c6_role(bool is_sniffer) { net_link_notify_c6_role_impl(is_sniffer); }
}  // namespace deck
