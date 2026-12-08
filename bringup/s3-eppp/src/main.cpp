// Phase-1 S3 spike. Two build modes:
//   default            -> A3 / Task 4: arduino-as-component + eppp_link SPI
//                         CLIENT; eppp_connect() brings the PPP link up over
//                         SPI to the C6 gateway, then ping/DNS/SNTP via NAPT.
//   -DWITH_NATIVE_WIFI -> Task 3: native esp_wifi, to measure the WiFi-driver
//                         internal-SRAM cost (see RESULT.md).
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "nvs_flash.h"

#include "Arduino.h"      // arduino-as-component — must resolve & link (A3 premise)

#ifdef WITH_NATIVE_WIFI
#include "esp_wifi.h"
#include "secrets.h"      // gitignored: WIFI_SSID / WIFI_PASS
static EventGroupHandle_t s_wifi_eg;
#define GOT_IP_BIT BIT0
static void wifi_evt(void *a, esp_event_base_t base, int32_t id, void *d)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START)             esp_wifi_connect();
    else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) esp_wifi_connect();
    else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)           xEventGroupSetBits(s_wifi_eg, GOT_IP_BIT);
}
#else
#include "driver/spi_common.h"   // SPI2_HOST
#include "eppp_link.h"           // PPP-over-SPI client
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "ping/ping_sock.h"
#include "esp_netif_sntp.h"
#include <time.h>
// S3-side SPI master pins. MUST avoid GPIO19/20 -- those are the ESP32-S3
// native USB D-/D+ (USB-Serial-JTAG); using them for SPI kills the USB
// console the moment the app configures the bus. MOSI/MISO moved to the
// free UART0 pads TXD(43)/RXD(44) instead (console is on USB-JTAG, so UART0
// is free). C6 slave keeps 18/19/20/21/3 (C6 USB-JTAG is on 12/13).
//   S3: SCLK 18, MOSI 43(TXD), MISO 44(RXD), CS 17, HS/INTR 3.
#define LINK_SPI_HOST   SPI2_HOST
#define LINK_SCLK       18
#define LINK_MOSI       43   // TXD pad (was 19=USB D-)
#define LINK_MISO       44   // RXD pad (was 20=USB D+)
#define LINK_CS         17
#define LINK_INTR        3

static EventGroupHandle_t s_net_eg;
#define PING_DONE_BIT BIT0

static uint32_t s_ping_recv, s_ping_req, s_ping_ms;

static void on_ping_end(esp_ping_handle_t h, void *args)
{
    esp_ping_get_profile(h, ESP_PING_PROF_REPLY, &s_ping_recv, sizeof(s_ping_recv));
    esp_ping_get_profile(h, ESP_PING_PROF_REQUEST, &s_ping_req, sizeof(s_ping_req));
    esp_ping_get_profile(h, ESP_PING_PROF_DURATION, &s_ping_ms, sizeof(s_ping_ms));
    xEventGroupSetBits(s_net_eg, PING_DONE_BIT);
}

// ping ladder hop: returns replies received. Localizes where egress breaks.
static uint32_t ping_host(const char *ip, const char *label)
{
    s_ping_recv = s_ping_req = s_ping_ms = 0;
    xEventGroupClearBits(s_net_eg, PING_DONE_BIT);
    ip_addr_t target = {};
    ipaddr_aton(ip, &target);
    esp_ping_config_t pc = ESP_PING_DEFAULT_CONFIG();
    pc.target_addr = target;
    pc.count = 4;
    esp_ping_callbacks_t cbs = { .cb_args = NULL, .on_ping_success = NULL,
                                 .on_ping_timeout = NULL, .on_ping_end = on_ping_end };
    esp_ping_handle_t h = NULL;
    if (esp_ping_new_session(&pc, &cbs, &h) == ESP_OK) {
        esp_ping_start(h);
        xEventGroupWaitBits(s_net_eg, PING_DONE_BIT, pdTRUE, pdTRUE, pdMS_TO_TICKS(8000));
        esp_ping_delete_session(h);
    } else {
        ESP_LOGE("s3-eppp", "[net] ping session create failed");
    }
    ESP_LOGI("s3-eppp", "[ladder] %-10s %-15s %u/%u in %u ms -> %s",
             label, ip, (unsigned)s_ping_recv, (unsigned)s_ping_req, (unsigned)s_ping_ms,
             s_ping_recv ? "OK" : "FAIL");
    return s_ping_recv;
}

static void run_net_tests(void)
{
    s_net_eg = xEventGroupCreate();
    // Ladder: each hop is one step further out. First FAIL marks the break.
    ping_host("192.168.11.1", "C6-eppp");    // the C6 PPP endpoint (on-link)
    ping_host("192.168.0.220", "C6-wifi");   // the C6's own WiFi IP (forward, no ext NAT)
    ping_host("192.168.0.1",   "gigacube");  // the AP, 1 hop past C6 (forward+NAT, local)
    ping_host("8.8.8.8",       "internet");  // public (forward+NAT to WAN)

    // (d) DNS: resolve a hostname through the C6-provided resolver.
    struct addrinfo hints = {}; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    int r = getaddrinfo("pool.ntp.org", "123", &hints, &res);
    if (r == 0 && res) {
        char ip[16];
        struct in_addr a = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
        inet_ntoa_r(a, ip, sizeof(ip));
        ESP_LOGI("s3-eppp", "[net] DNS pool.ntp.org -> %s -> DNS_OK", ip);
        freeaddrinfo(res);
    } else {
        ESP_LOGE("s3-eppp", "[net] DNS resolve failed (%d) -> DNS_FAIL", r);
    }

    // (e) SNTP: set the clock through the link.
    esp_sntp_config_t sc = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_netif_sntp_init(&sc);
    if (esp_netif_sntp_sync_wait(pdMS_TO_TICKS(15000)) == ESP_OK) {
        time_t now = time(NULL);
        ESP_LOGI("s3-eppp", "[net] SNTP synced: %s -> SNTP_OK", ctime(&now));
    } else {
        ESP_LOGE("s3-eppp", "[net] SNTP sync timeout -> SNTP_FAIL");
    }
    esp_netif_sntp_deinit();
}
#endif

static const char *TAG = "s3-eppp";

static unsigned free_internal(void)
{
    return (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
}

extern "C" void app_main(void)
{
    initArduino();   // proves arduino-as-component is live at runtime
    ESP_LOGI(TAG, "initArduino() ok, millis()=%lu", (unsigned long)millis());

    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    ESP_LOGI(TAG, "[measure] free_internal BEFORE: %u B", free_internal());

#ifdef WITH_NATIVE_WIFI
    // ---- Task 3: native WiFi driver on the S3 (SRAM-cost measurement) ----
    s_wifi_eg = xEventGroupCreate();
    esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_evt, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_evt, NULL, NULL));
    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&ic));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    wifi_config_t wc = {};
    snprintf((char *)wc.sta.ssid, sizeof(wc.sta.ssid), "%s", WIFI_SSID);
    snprintf((char *)wc.sta.password, sizeof(wc.sta.password), "%s", WIFI_PASS);
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "native WiFi: waiting for IP (SSID='%s')...", WIFI_SSID);
    xEventGroupWaitBits(s_wifi_eg, GOT_IP_BIT, pdFALSE, pdTRUE, pdMS_TO_TICKS(20000));
    ESP_LOGI(TAG, "[measure] free_internal AFTER esp_wifi init+connect: %u B", free_internal());
#else
    // ---- Task 4: eppp_link SPI client; bring the PPP link UP to the C6 ----
    eppp_config_t cfg = EPPP_DEFAULT_CLIENT_CONFIG();
    cfg.transport     = EPPP_TRANSPORT_SPI;
    cfg.spi.host      = LINK_SPI_HOST;
    cfg.spi.sclk      = LINK_SCLK;
    cfg.spi.mosi      = LINK_MOSI;
    cfg.spi.miso      = LINK_MISO;
    cfg.spi.cs        = LINK_CS;
    cfg.spi.intr      = LINK_INTR;
    cfg.spi.is_master = true;             // S3 = SPI master
    cfg.spi.freq      = 10 * 1000 * 1000; // §6: start 5-10MHz, raise later

    ESP_LOGI(TAG, "eppp_connect: bringing PPP link up over SPI to C6...");
    esp_netif_t *eppp_netif = eppp_connect(&cfg);   // blocks until link up
    if (eppp_netif == NULL) {
        ESP_LOGE(TAG, "eppp_connect failed -> LINK_FAIL");
    } else {
        esp_netif_ip_info_t ip = {};
        esp_netif_get_ip_info(eppp_netif, &ip);
        ESP_LOGI(TAG, "LINK_UP, S3_GOT_IP: " IPSTR " (gw " IPSTR ")", IP2STR(&ip.ip), IP2STR(&ip.gw));
        ESP_LOGI(TAG, "[measure] free_internal AFTER eppp_connect: %u B", free_internal());
        // Client must set its own DNS + make the PPP link the default route
        // (the eppp host example does the same: no DNS is pushed over PPP here).
        esp_netif_set_default_netif(eppp_netif);
        esp_netif_dns_info_t dns = {};
        dns.ip.type = ESP_IPADDR_TYPE_V4;
        dns.ip.u_addr.ip4.addr = esp_netif_htonl(0x08080808); // 8.8.8.8
        esp_netif_set_dns_info(eppp_netif, ESP_NETIF_DNS_MAIN, &dns);
        run_net_tests();
    }
#endif

    while (true) {
        ESP_LOGI(TAG, "[measure] free_internal alive: %u B", free_internal());
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
