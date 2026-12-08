// Phase-1 S3 spike. Two modes selected at build time:
//   default            -> A3 model: arduino-as-component + eppp_link SPI client
//                         (Task 2: links/boots/creates eppp netif).
//   -DWITH_NATIVE_WIFI  -> current-deck model: native esp_wifi init + connect
//                         (Task 3: isolate the WiFi-driver internal-SRAM cost).
// sram_delta = free_internal(no esp_wifi) - free_internal(esp_wifi init+connect).
// That delta is the internal SRAM the C6 offload (eppp) frees on the S3.
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "nvs_flash.h"

#include "Arduino.h"      // arduino-as-component — must resolve & link (A3 premise)

#ifdef WITH_NATIVE_WIFI
#include "esp_wifi.h"
#include "freertos/event_groups.h"
#include "secrets.h"      // gitignored: WIFI_SSID / WIFI_PASS
static EventGroupHandle_t s_wifi_eg;
#define GOT_IP_BIT BIT0
static void wifi_evt(void *a, esp_event_base_t base, int32_t id, void *d)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START)        esp_wifi_connect();
    else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) esp_wifi_connect();
    else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)      xEventGroupSetBits(s_wifi_eg, GOT_IP_BIT);
}
#else
#include "driver/spi_common.h"   // SPI2_HOST
#include "eppp_link.h"           // PPP-over-SPI client (A3 model)
// Candidate S3-side SPI link pins (design doc §6); stubs for this spike.
#define LINK_SPI_HOST   SPI2_HOST
#define LINK_SCLK       38
#define LINK_MOSI       39
#define LINK_MISO       42
#define LINK_CS         47
#define LINK_INTR       48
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

    // Common reference point BEFORE any radio/transport is brought up.
    ESP_LOGI(TAG, "[measure] free_internal BEFORE: %u B", free_internal());

#ifdef WITH_NATIVE_WIFI
    // ---- current-deck model: native WiFi driver on the S3 ----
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
    // ---- A3 model: eppp_link SPI client (no native WiFi on S3) ----
    eppp_config_t cfg = EPPP_DEFAULT_CLIENT_CONFIG();
    cfg.transport     = EPPP_TRANSPORT_SPI;
    cfg.spi.host      = LINK_SPI_HOST;
    cfg.spi.sclk      = LINK_SCLK;
    cfg.spi.mosi      = LINK_MOSI;
    cfg.spi.miso      = LINK_MISO;
    cfg.spi.cs        = LINK_CS;
    cfg.spi.intr      = LINK_INTR;
    cfg.spi.is_master = true;
    cfg.spi.freq      = 10 * 1000 * 1000;
    esp_netif_t *eppp_netif = eppp_init(EPPP_CLIENT, &cfg);
    ESP_LOGI(TAG, "eppp netif created @ %p (link DOWN expected — no C6 yet)", eppp_netif);
    ESP_LOGI(TAG, "[measure] free_internal AFTER eppp_init: %u B", free_internal());
#endif

    while (true) {
        ESP_LOGI(TAG, "[measure] free_internal alive: %u B", free_internal());
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
