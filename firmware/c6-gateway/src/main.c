// Phase 2 Task 1: C6 network-gateway firmware (productized from the Phase-1
// bringup/c6-eppp-nat spike) with an NVS boot-mode dispatch.
//
// Acceptance (build-and-observe, not a unit test):
//   PASS = (a) `pio run -e c6-gateway` builds for esp32c6 / 4MB;
//          (b) boots without a reboot-loop (Unicore app, rst count 0);
//          (c) with empty NVS it starts in C6_MODE_GATEWAY and logs
//              "mode=gateway";
//          (d) WiFi STA + eppp PPP server + NAPT come up as in Phase-1
//              (no regression of the gateway path).
//
// gateway_run() holds the Phase-1 gateway path verbatim (WiFi STA uplink ->
// eppp_listen PPP server over SPI -> NAPT). WiFi creds still come from
// secrets.h here; Task 2 replaces that with an NVS-backed WiFi store.
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "driver/spi_common.h"
#include "eppp_link.h"
#include "ping/ping_sock.h"
#include "lwip/ip_addr.h"
#include "c6_mode.h"
#include "secrets.h"   // gitignored: WIFI_SSID / WIFI_PASS (Task 2 removes this)

static const char *TAG = "c6-gw";

static esp_netif_t *s_sta_netif;
static EventGroupHandle_t s_ping_eg;
#define PING_DONE_BIT BIT0

static void on_ping_end(esp_ping_handle_t h, void *args)
{
    uint32_t recv = 0, req = 0, t_ms = 0;
    esp_ping_get_profile(h, ESP_PING_PROF_REPLY, &recv, sizeof(recv));
    esp_ping_get_profile(h, ESP_PING_PROF_REQUEST, &req, sizeof(req));
    esp_ping_get_profile(h, ESP_PING_PROF_DURATION, &t_ms, sizeof(t_ms));
    ESP_LOGI(TAG, "[self] ping 8.8.8.8: %u/%u replies in %u ms -> %s",
             (unsigned)recv, (unsigned)req, (unsigned)t_ms, recv ? "C6_UPLINK_OK" : "C6_UPLINK_FAIL");
    xEventGroupSetBits(s_ping_eg, PING_DONE_BIT);
}

static void c6_self_ping(void)
{
    s_ping_eg = xEventGroupCreate();
    ip_addr_t target = {};
    ipaddr_aton("8.8.8.8", &target);
    esp_ping_config_t pc = ESP_PING_DEFAULT_CONFIG();
    pc.target_addr = target;
    pc.count = 4;
    esp_ping_callbacks_t cbs = { .cb_args = NULL, .on_ping_success = NULL,
                                 .on_ping_timeout = NULL, .on_ping_end = on_ping_end };
    esp_ping_handle_t h = NULL;
    if (esp_ping_new_session(&pc, &cbs, &h) == ESP_OK) {
        esp_ping_start(h);
        xEventGroupWaitBits(s_ping_eg, PING_DONE_BIT, pdTRUE, pdTRUE, pdMS_TO_TICKS(15000));
        esp_ping_delete_session(h);
    } else {
        ESP_LOGE(TAG, "[self] ping session create failed");
    }
}

// C6-side SPI slave pins (free GPIO0-23; avoid strapping 4/5/8/9/15 & USB 12/13).
// Same GPIO numbers as the S3 master (pin-to-pin wiring) — final deck wiring is
// re-picked in Phase-3 Task 4:
//   SCLK 18, MOSI 19, MISO 20, CS 21 (S3 side uses 17), HS/INTR 3.
#define LINK_SPI_HOST   SPI2_HOST
#define C6_SCLK         18
#define C6_MOSI         19
#define C6_MISO         20
#define C6_CS           21   // S3 master drives CS on its GPIO17 (pin 17 not broken out on C6)
#define C6_INTR          3   // handshake/data-ready, C6 -> S3

static EventGroupHandle_t s_wifi_eg;
#define WIFI_GOT_IP_BIT BIT0

static void wifi_evt(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START)              esp_wifi_connect();
    else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED)  esp_wifi_connect();
    else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)            xEventGroupSetBits(s_wifi_eg, WIFI_GOT_IP_BIT);
}

static void wifi_sta_start(void)
{
    s_wifi_eg = xEventGroupCreate();
    s_sta_netif = esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_evt, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_evt, NULL, NULL));
    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&ic));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    wifi_config_t wc = {0};
    snprintf((char *)wc.sta.ssid, sizeof(wc.sta.ssid), "%s", WIFI_SSID);
    snprintf((char *)wc.sta.password, sizeof(wc.sta.password), "%s", WIFI_PASS);
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "WiFi STA connecting to '%s'...", WIFI_SSID);
    xEventGroupWaitBits(s_wifi_eg, WIFI_GOT_IP_BIT, pdFALSE, pdTRUE, portMAX_DELAY);
    esp_netif_ip_info_t ip = {};
    esp_netif_get_ip_info(s_sta_netif, &ip);
    esp_netif_dns_info_t dns = {};
    esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &dns);
    ESP_LOGI(TAG, "WiFi up: STA ip=" IPSTR " gw=" IPSTR " mask=" IPSTR " dns=" IPSTR,
             IP2STR(&ip.ip), IP2STR(&ip.gw), IP2STR(&ip.netmask),
             IP2STR(&dns.ip.u_addr.ip4));
    ESP_LOGI(TAG, "self-ping: does the C6 itself have internet?");
    c6_self_ping();
}

// The gateway role: WiFi STA uplink -> eppp PPP server over SPI -> NAPT.
// (Task 5 adds MicroLink + the 100.x route after NAPT.)
static void gateway_run(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    wifi_sta_start();   // bring the uplink up first

    eppp_config_t cfg = EPPP_DEFAULT_SERVER_CONFIG();
    cfg.transport     = EPPP_TRANSPORT_SPI;
    cfg.spi.host      = LINK_SPI_HOST;
    cfg.spi.is_master = false;          // C6 = SPI slave (S3 is master)
    cfg.spi.sclk      = C6_SCLK;
    cfg.spi.mosi      = C6_MOSI;
    cfg.spi.miso      = C6_MISO;
    cfg.spi.cs        = C6_CS;
    cfg.spi.intr      = C6_INTR;
    cfg.spi.freq      = 10 * 1000 * 1000;

    ESP_LOGI(TAG, "eppp_listen: waiting for S3 PPP client over SPI...");
    esp_netif_t *eppp_netif = eppp_listen(&cfg);   // blocks until client connects
    if (eppp_netif == NULL) {
        ESP_LOGE(TAG, "eppp_listen failed");
        return;
    }
    ESP_LOGI(TAG, "PPP client connected; enabling NAPT");
    // Match the esp-protocols eppp slave example: NAPT on the eppp netif.
    ESP_ERROR_CHECK(esp_netif_napt_enable(eppp_netif));
    ESP_LOGI(TAG, "gateway up: S3 PPP <-> NAPT <-> WiFi");

    while (1) {
        ESP_LOGI(TAG, "gw alive");
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());

    c6_mode_t mode = c6_mode_get();
    switch (mode) {
    case C6_MODE_GATEWAY:
        ESP_LOGI(TAG, "mode=gateway");
        gateway_run();   // never returns in normal operation
        break;
    case C6_MODE_SNIFFER:
        // The sniffer image is not unified into this firmware yet (spec §8 open
        // item: the C6 sniffer firmware location must be recovered). Idle with a
        // clear message rather than esp_restart() — the mode flag persists, so a
        // restart here would bootloop, violating the no-bootloop guarantee.
        ESP_LOGW(TAG, "mode=sniffer requested but sniffer image is not unified yet; idling");
        break;
    }

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}
