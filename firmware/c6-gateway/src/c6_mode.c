#include "c6_mode.h"
#include "nvs.h"
#include "esp_log.h"

static const char *TAG = "c6-mode";
#define C6_MODE_NS   "c6cfg"
#define C6_MODE_KEY  "mode"

c6_mode_t c6_mode_get(void)
{
    nvs_handle_t h;
    if (nvs_open(C6_MODE_NS, NVS_READONLY, &h) != ESP_OK) {
        // Namespace absent (never provisioned) -> default gateway.
        return C6_MODE_GATEWAY;
    }
    uint8_t v = C6_MODE_GATEWAY;
    esp_err_t err = nvs_get_u8(h, C6_MODE_KEY, &v);
    nvs_close(h);
    if (err != ESP_OK) {
        return C6_MODE_GATEWAY;
    }
    if (v != C6_MODE_GATEWAY && v != C6_MODE_SNIFFER) {
        ESP_LOGW(TAG, "stored mode %u out of range -> gateway", (unsigned)v);
        return C6_MODE_GATEWAY;
    }
    return (c6_mode_t)v;
}

esp_err_t c6_mode_set(c6_mode_t m)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(C6_MODE_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u8(h, C6_MODE_KEY, (uint8_t)m);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}
