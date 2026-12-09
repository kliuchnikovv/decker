// Onboard WS2812 status LED on GPIO8 (DevKitC-1 style). A single FreeRTOS task
// polls the live WiFi + VPN state every 500 ms and drives one pixel by color:
//
//   WiFi down ................ red (solid)
//   WiFi up, VPN off/idle .... blue
//   VPN working .............. amber, pulsing (wifi_wait/connecting/
//                              registering/reconnecting)
//   VPN connected ............ green
//   VPN error ................ magenta (pulsing, to stand apart from WiFi-down red)
//
// Brightness is kept low (unobtrusive, well within the LED's budget); it does
// not affect WS2812 bit timing. GPIO8 is a strapping pin but is free to drive
// RMT output once the ROM bootloader has latched it at reset.
#include "c6_led.h"
#include "c6_wifi.h"
#include "c6_vpn.h"

#include <string.h>
#include "led_strip.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#define LED_GPIO   8
#define LED_COUNT  1
#define LED_LVL    24    // per-channel "on" level (0..255), kept dim

static const char      *TAG = "c6-led";
static led_strip_handle_t s_strip;

static void set_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    if (!s_strip) return;
    led_strip_set_pixel(s_strip, 0, r, g, b);
    led_strip_refresh(s_strip);
}

static bool vpn_in(const char *s, const char *a, const char *b,
                   const char *c, const char *d)
{
    return strcmp(s, a) == 0 || strcmp(s, b) == 0 ||
           strcmp(s, c) == 0 || strcmp(s, d) == 0;
}

static void led_task(void *arg)
{
    bool phase = false;
    for (;;) {
        phase = !phase;                      // 2 Hz pulse for transient states
        bool wifi = c6_wifi_connected();
        const char *vpn = c6_vpn_state_str();

        uint8_t r = 0, g = 0, b = 0;
        if (!wifi) {
            r = LED_LVL;                                     // no WiFi -> red
        } else if (strcmp(vpn, "connected") == 0) {
            g = LED_LVL;                                     // VPN up -> green
        } else if (strcmp(vpn, "error") == 0) {
            if (phase) { r = LED_LVL; b = LED_LVL; }         // error -> magenta pulse
        } else if (vpn_in(vpn, "wifi_wait", "connecting", "registering", "reconnecting")) {
            if (phase) { r = LED_LVL; g = LED_LVL * 2 / 3; } // working -> amber pulse
        } else {
            b = LED_LVL;                                     // WiFi up, VPN idle -> blue
        }
        set_rgb(r, g, b);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void c6_led_start(void)
{
    led_strip_config_t strip_config = {
        .strip_gpio_num   = LED_GPIO,
        .max_leds         = LED_COUNT,
        .led_pixel_format = LED_PIXEL_FORMAT_GRB,
        .led_model        = LED_MODEL_WS2812,
        .flags.invert_out = false,
    };
    led_strip_rmt_config_t rmt_config = {
        .clk_src       = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,   // 10 MHz -> 0.1 us per tick
        .flags.with_dma = false,
    };
    esp_err_t e = led_strip_new_rmt_device(&strip_config, &rmt_config, &s_strip);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "WS2812 init failed: %s", esp_err_to_name(e));
        return;
    }
    led_strip_clear(s_strip);
    xTaskCreate(led_task, "c6_led", 3072, NULL, 3, NULL);
    ESP_LOGI(TAG, "status LED on GPIO%d", LED_GPIO);
}
