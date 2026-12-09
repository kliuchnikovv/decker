// eppp (PPP-over-SPI) client uplink to the C6 gateway. Ported from the Phase-1
// spike bringup/s3-eppp/src/main.cpp: eppp_connect() as SPI master, then
// esp_netif_set_default_netif() + a static DNS (no DNS is pushed over PPP here),
// exactly the Phase-1 finding #3 recipe. Here it runs in a background task so the
// deck boots into the launcher regardless of whether the C6 is powered.
#include "net_link.h"

#include "esp_netif.h"           // esp_netif_t / esp_ip4_addr_t — MUST precede eppp_link.h
#include "esp_event.h"
#include "driver/spi_common.h"   // SPI2_HOST
#include "eppp_link.h"           // PPP-over-SPI client (espressif/eppp_link)
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// ---- S3-side SPI master pins (👤 Task 4 Step 2: final deck wiring) ----
// PROVISIONAL — carried over from bringup/s3-eppp pending the on-deck solder +
// continuity step. MUST avoid GPIO19/20 (ESP32-S3 native USB D-/D+: driving them
// for SPI kills the USB-Serial console at runtime). MOSI/MISO sit on the free
// UART0 pads TXD(43)/RXD(44) — the deck console is USB-CDC (TinyUSB), so UART0 is
// free. C6 slave keeps 18/19/20/21/3. Confirm against bringup/RESULT-phase1.md
// "deck final wiring" once the loop is soldered.
#define LINK_SPI_HOST   SPI2_HOST
#define LINK_SCLK       18
#define LINK_MOSI       43   // UART0 TXD pad (NOT 19 = USB D-)
#define LINK_MISO       44   // UART0 RXD pad (NOT 20 = USB D+)
#define LINK_CS         17
#define LINK_INTR        3
#define LINK_FREQ_HZ    (5 * 1000 * 1000)    // 5MHz: 10MHz was marginal on the
                                             // provisional wiring (slow/failing
                                             // control RPCs); must match C6 slave.

static const char *TAG = "net_link";

static volatile bool  s_up      = false;
static volatile bool  s_running = false;   // a link task is live
static esp_netif_t   *s_netif   = nullptr;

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
  vTaskDelete(nullptr);
}

bool net_link_start(void)
{
  if (s_running) return true;           // idempotent: task already live

  // The native WiFi driver used to pull these up; with it gone the eppp client
  // must ensure the netif stack + default event loop exist. Both are idempotent —
  // ESP_ERR_INVALID_STATE just means arduino already did it, which is fine.
  esp_netif_init();
  esp_event_loop_create_default();

  s_running = true;
  if (xTaskCreate(net_link_task, "net_link", 4096, nullptr, 5, nullptr) != pdPASS) {
    ESP_LOGE(TAG, "failed to spawn link task");
    s_running = false;
    return false;
  }
  return true;
}

bool net_link_up(void) { return s_up; }
