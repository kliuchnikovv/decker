// eppp (PPP-over-SPI) client uplink to the C6 gateway. Ported from the Phase-1
// spike bringup/s3-eppp/src/main.cpp: eppp_connect() as SPI master, then
// esp_netif_set_default_netif() + a static DNS (no DNS is pushed over PPP here),
// exactly the Phase-1 finding #3 recipe. Here it runs in a background task so the
// deck boots into the launcher regardless of whether the C6 is powered.
#include "net_link.h"
#include "deck_core.h"      // deck::C6Role / deck::c6_role()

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
    return false;
  }
  return true;
}

bool net_link_up(void) { return s_up; }

net_link_state_t net_link_state(void) { return s_state; }

namespace deck {
C6Role c6_role() {
  return net_link_mode_get() == NET_LINK_MODE_SNIFFER ? C6Role::Sniffer
                                                      : C6Role::Gateway;
}
}  // namespace deck
