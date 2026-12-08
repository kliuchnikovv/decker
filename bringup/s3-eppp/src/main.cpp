// Phase-1 Task 2 (R1): prove the A3 model links + boots on the S3 —
//   ESP-IDF app + arduino-esp32 3.x AS A COMPONENT + espressif/eppp_link client.
// Acceptance (sw half, no C6 present yet):
//   (a) project with arduino component AND eppp_link client LINKS   <- the gate
//   (b) boots
//   (c) an eppp/PPP netif is created (link may stay DOWN — no C6 server)
//   (d) prints MALLOC_CAP_INTERNAL free (free_internal_baseline for Task 3)
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "nvs_flash.h"
#include "driver/spi_common.h"   // SPI2_HOST

#include "Arduino.h"      // arduino-as-component — must resolve & link (A3 premise)
#include "eppp_link.h"    // PPP-over-SPI client under test (R1)

static const char *TAG = "s3-eppp";

// Candidate S3-side SPI link pins (design doc §6). All outside octal-PSRAM
// 26..37 and the deck's used pins. STUBS for the compile/boot gate: the link is
// NOT expected to come up (no C6 server). Finalize + verify before Task 4.
#define LINK_SPI_HOST   SPI2_HOST
#define LINK_SCLK       38
#define LINK_MOSI       39
#define LINK_MISO       42
#define LINK_CS         47
#define LINK_INTR       48   // C6->S3 handshake / data-ready
// Reset/EN (S3->C6) = GPIO17, driven elsewhere; not part of eppp_config.

static void log_free_internal(const char *when)
{
    ESP_LOGI(TAG, "free_internal %s: %u bytes",
             when, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

extern "C" void app_main(void)
{
    // (a)/(b): if arduino-as-component did not link, we never get here and the
    // build never produced an elf. Calling an Arduino API proves it is live.
    initArduino();
    ESP_LOGI(TAG, "initArduino() ok, millis()=%lu", (unsigned long)millis());

    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    log_free_internal("before eppp_init");

    eppp_config_t cfg = EPPP_DEFAULT_CLIENT_CONFIG();
    cfg.transport     = EPPP_TRANSPORT_SPI;
    cfg.spi.host      = LINK_SPI_HOST;
    cfg.spi.sclk      = LINK_SCLK;
    cfg.spi.mosi      = LINK_MOSI;
    cfg.spi.miso      = LINK_MISO;
    cfg.spi.cs        = LINK_CS;
    cfg.spi.intr      = LINK_INTR;
    cfg.spi.is_master = true;            // client drives the bus; verify vs eppp example before Task 4
    cfg.spi.freq      = 10 * 1000 * 1000; // conservative start (design §6: 5-10MHz then raise)

    // eppp_init() creates the PPP netif + SPI driver WITHOUT blocking on a link
    // (unlike eppp_connect(), which would hang here with no C6). Satisfies (c).
    esp_netif_t *eppp_netif = eppp_init(EPPP_CLIENT, &cfg);
    if (eppp_netif != NULL) {
        ESP_LOGI(TAG, "eppp netif created @ %p (link DOWN expected — no C6 yet)", eppp_netif);
    } else {
        ESP_LOGE(TAG, "eppp_init returned NULL");
    }

    log_free_internal("after eppp_init");

    while (true) {
        log_free_internal("alive");
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
