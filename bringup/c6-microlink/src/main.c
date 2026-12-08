/*
 * Phase-1 Task 1 (R0): MicroLink bring-up on ESP32-C6 (RISC-V).
 * Acceptance (flash-and-observe, see plan): builds for esp32c6; boots without
 * reboot-loop; connects to tailnet over a WiFi hotspot; prints free internal
 * heap after connect (target >= ~140 KB). Throwaway spike.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "nvs_flash.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "microlink.h"
#include "sdkconfig.h"

static const char *TAG = "c6ml";
static EventGroupHandle_t s_wifi_eg;
#define GOT_IP BIT0

static unsigned free_internal(void) {
    return (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(s_wifi_eg, GOT_IP);
    }
}

static void wifi_start_sta(void) {
    s_wifi_eg = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&ic));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL, NULL));

    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, CONFIG_ML_WIFI_SSID, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, CONFIG_ML_WIFI_PASSWORD, sizeof(wc.sta.password));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
}

void app_main(void) {
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_LOGI(TAG, "R0 bring-up boot: free internal = %u B", free_internal());

    wifi_start_sta();
    ESP_LOGI(TAG, "waiting for WiFi (SSID='%s')...", CONFIG_ML_WIFI_SSID);
    xEventGroupWaitBits(s_wifi_eg, GOT_IP, pdFALSE, pdTRUE, portMAX_DELAY);
    ESP_LOGI(TAG, "WiFi up: free internal = %u B", free_internal());

    microlink_config_t cfg = {
        .auth_key = CONFIG_ML_TAILSCALE_AUTH_KEY,
        .device_name = (CONFIG_ML_DEVICE_NAME[0] ? CONFIG_ML_DEVICE_NAME
                                                 : microlink_default_device_name()),
        .enable_derp = true,
        .enable_stun = true,
        .enable_disco = true,
        .max_peers = CONFIG_ML_MAX_PEERS,
    };
    microlink_t *ml = microlink_init(&cfg);
    if (!ml) {
        ESP_LOGE(TAG, "microlink_init failed");
        return;
    }
    ESP_ERROR_CHECK(microlink_start(ml));

    bool announced = false;
    while (1) {
        int st = microlink_get_state(ml);
        if (!announced && st == ML_STATE_CONNECTED) {
            ESP_LOGI(TAG, "CONNECTED: free internal after connect = %u B",
                     free_internal());
            announced = true;
        }
        /* periodic footprint: free internal RAM with MicroLink tasks running */
        ESP_LOGI(TAG, "[heap] state=%d free internal = %u B", st, free_internal());
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
