#include "c6_wifi.h"
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs.h"

// Dev-only convenience: if a local (gitignored) secrets.h is present and the
// NVS store is empty on first boot, seed it once from WIFI_SSID/WIFI_PASS so a
// fresh C6 self-provisions without a console. The seed is persisted to NVS, so
// later boots autoconnect from NVS even with secrets.h removed. Never committed.
#if defined(__has_include)
#  if __has_include("secrets.h")
#    include "secrets.h"
#    define C6_WIFI_DEV_SEED 1
#  endif
#endif

static const char *TAG = "c6-wifi";
#define WIFI_NS "wifi"

static c6_wifi_entry_t s_known[C6_WIFI_MAX];
static int             s_known_count;

static esp_netif_t      *s_sta_netif;
static SemaphoreHandle_t s_scan_mtx;   // serializes scans (task vs control chan)
static SemaphoreHandle_t s_known_mtx;  // guards s_known / NVS mutation
static volatile bool     s_connected;
static char              s_connect_target[33];

// ---- NVS store (byte-compatible with S3 lib/deck_core/wifi.cpp) ------------

static void nvs_read_str(nvs_handle_t h, const char *key, char *out, size_t cap)
{
    size_t len = cap;
    out[0] = '\0';
    if (nvs_get_str(h, key, out, &len) != ESP_OK) out[0] = '\0';
}

static void wifi_load_all(void)
{
    s_known_count = 0;
    nvs_handle_t h;
    if (nvs_open(WIFI_NS, NVS_READONLY, &h) != ESP_OK) return;
    uint8_t n = 0;
    nvs_get_u8(h, "n", &n);
    if (n > C6_WIFI_MAX) n = C6_WIFI_MAX;
    for (int i = 0; i < n; i++) {
        char sk[4], pk[4];
        snprintf(sk, sizeof(sk), "s%d", i);
        snprintf(pk, sizeof(pk), "p%d", i);
        nvs_read_str(h, sk, s_known[i].ssid, sizeof(s_known[i].ssid));
        nvs_read_str(h, pk, s_known[i].pass, sizeof(s_known[i].pass));
    }
    s_known_count = n;
    nvs_close(h);
    ESP_LOGI(TAG, "loaded %d known network(s) from NVS", s_known_count);
}

static void wifi_persist(void)
{
    nvs_handle_t h;
    if (nvs_open(WIFI_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "n", (uint8_t)s_known_count);
    for (int i = 0; i < s_known_count; i++) {
        char sk[4], pk[4];
        snprintf(sk, sizeof(sk), "s%d", i);
        snprintf(pk, sizeof(pk), "p%d", i);
        nvs_set_str(h, sk, s_known[i].ssid);
        nvs_set_str(h, pk, s_known[i].pass);
    }
    for (int i = s_known_count; i < C6_WIFI_MAX; i++) {
        char sk[4], pk[4];
        snprintf(sk, sizeof(sk), "s%d", i);
        snprintf(pk, sizeof(pk), "p%d", i);
        nvs_erase_key(h, sk);   // drop ghosts on shrink (ESP_ERR_NVS_NOT_FOUND ok)
        nvs_erase_key(h, pk);
    }
    nvs_commit(h);
    nvs_close(h);
}

esp_err_t c6_wifi_add(const char *ssid, const char *pass)
{
    if (!ssid || !ssid[0]) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_known_mtx, portMAX_DELAY);
    // update existing
    for (int i = 0; i < s_known_count; i++) {
        if (strcmp(s_known[i].ssid, ssid) == 0) {
            strlcpy(s_known[i].pass, pass ? pass : "", sizeof(s_known[i].pass));
            wifi_persist();
            xSemaphoreGive(s_known_mtx);
            return ESP_OK;
        }
    }
    // add — evict oldest (index 0) if full; newest goes to the end (recency)
    if (s_known_count == C6_WIFI_MAX) {
        for (int i = 1; i < C6_WIFI_MAX; i++) s_known[i - 1] = s_known[i];
        s_known_count = C6_WIFI_MAX - 1;
    }
    strlcpy(s_known[s_known_count].ssid, ssid, sizeof(s_known[0].ssid));
    strlcpy(s_known[s_known_count].pass, pass ? pass : "", sizeof(s_known[0].pass));
    s_known_count++;
    wifi_persist();
    xSemaphoreGive(s_known_mtx);
    ESP_LOGI(TAG, "added network '%s' (%d known)", ssid, s_known_count);
    return ESP_OK;
}

esp_err_t c6_wifi_forget(const char *ssid)
{
    if (!ssid) return ESP_ERR_INVALID_ARG;
    esp_err_t r = ESP_ERR_NVS_NOT_FOUND;
    bool disconnect = false;
    bool cancel_target = false;
    wifi_ap_record_t rec;
    if (s_connected && esp_wifi_sta_get_ap_info(&rec) == ESP_OK &&
        strcmp((const char *)rec.ssid, ssid) == 0)
        disconnect = true;
    xSemaphoreTake(s_known_mtx, portMAX_DELAY);
    for (int i = 0; i < s_known_count; i++) {
        if (strcmp(s_known[i].ssid, ssid) == 0) {
            for (int j = i + 1; j < s_known_count; j++) s_known[j - 1] = s_known[j];
            s_known_count--;
            if (strcmp(s_connect_target, ssid) == 0) {
                s_connect_target[0] = '\0';
                cancel_target = true;
            }
            wifi_persist();
            r = ESP_OK;
            break;
        }
    }
    xSemaphoreGive(s_known_mtx);
    if (r == ESP_OK && (disconnect || cancel_target)) esp_wifi_disconnect();
    return r;
}

esp_err_t c6_wifi_connect(const char *ssid, const char *pass)
{
    if (!ssid || !ssid[0]) return ESP_ERR_INVALID_ARG;
    if (pass) {
        esp_err_t e = c6_wifi_add(ssid, pass);
        if (e != ESP_OK) return e;
    }

    wifi_config_t wc = {0};
    esp_err_t e = ESP_ERR_NVS_NOT_FOUND;
    xSemaphoreTake(s_known_mtx, portMAX_DELAY);
    for (int i = 0; i < s_known_count; i++) {
        if (strcmp(s_known[i].ssid, ssid) == 0) {
            strlcpy((char *)wc.sta.ssid, ssid, sizeof(wc.sta.ssid));
            strlcpy((char *)wc.sta.password, s_known[i].pass, sizeof(wc.sta.password));
            strlcpy(s_connect_target, ssid, sizeof(s_connect_target));
            // Serialize config/connect with forget() under the same mutex. If
            // forget wins afterward, it clears the target and disconnects us.
            esp_wifi_disconnect();
            e = esp_wifi_set_config(WIFI_IF_STA, &wc);
            if (e == ESP_OK) e = esp_wifi_connect();
            if (e != ESP_OK) s_connect_target[0] = '\0';
            break;
        }
    }
    xSemaphoreGive(s_known_mtx);
    if (e != ESP_OK) ESP_LOGW(TAG, "requested connect failed: %s", esp_err_to_name(e));
    return e;
}

int c6_wifi_list(c6_wifi_entry_t *out, int max)
{
    xSemaphoreTake(s_known_mtx, portMAX_DELAY);
    int n = s_known_count < max ? s_known_count : max;
    for (int i = 0; i < n; i++) out[i] = s_known[i];
    xSemaphoreGive(s_known_mtx);
    return n;
}

static bool is_known(const char *ssid, char *pass_out, size_t cap)
{
    bool found = false;
    xSemaphoreTake(s_known_mtx, portMAX_DELAY);
    for (int i = 0; i < s_known_count; i++) {
        if (strcmp(s_known[i].ssid, ssid) == 0) {
            if (pass_out) strlcpy(pass_out, s_known[i].pass, cap);
            found = true;
            break;
        }
    }
    xSemaphoreGive(s_known_mtx);
    return found;
}

// ---- scan ------------------------------------------------------------------

int c6_wifi_scan(char ssids[][33], int8_t *rssi, int max)
{
    if (max <= 0) return 0;
    xSemaphoreTake(s_scan_mtx, portMAX_DELAY);
    wifi_scan_config_t sc = { .show_hidden = false };
    esp_err_t err = esp_wifi_scan_start(&sc, true);   // blocking
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan_start failed: %s", esp_err_to_name(err));
        xSemaphoreGive(s_scan_mtx);
        return 0;
    }
    uint16_t num = 0;
    esp_wifi_scan_get_ap_num(&num);
    if (num > max) num = max;
    wifi_ap_record_t *recs = calloc(num, sizeof(wifi_ap_record_t));
    int out_n = 0;
    if (recs) {
        uint16_t got = num;
        if (esp_wifi_scan_get_ap_records(&got, recs) == ESP_OK) {
            for (int i = 0; i < got && out_n < max; i++) {
                strlcpy(ssids[out_n], (const char *)recs[i].ssid, 33);
                if (ssids[out_n][0] == '\0') continue;  // skip hidden/blank
                rssi[out_n] = recs[i].rssi;
                out_n++;
            }
        }
        free(recs);
    }
    // esp_wifi_scan_get_ap_records frees the internal list; if we bailed, clear.
    esp_wifi_clear_ap_list();
    xSemaphoreGive(s_scan_mtx);
    return out_n;
}

void c6_wifi_reconnect(void)
{
    // Drop the current association; the DISCONNECTED event clears s_connected
    // and the autoconnect task rescans + picks the strongest known AP (which
    // now includes any just-added network).
    s_connected = false;
    esp_wifi_disconnect();
}

// ---- status ----------------------------------------------------------------

bool c6_wifi_connected(void) { return s_connected; }

int8_t c6_wifi_rssi(void)
{
    if (!s_connected) return 0;
    wifi_ap_record_t rec;
    return (esp_wifi_sta_get_ap_info(&rec) == ESP_OK) ? rec.rssi : 0;
}

void c6_wifi_ssid(char *out, int cap)
{
    out[0] = '\0';
    if (!s_connected) return;
    wifi_ap_record_t rec;
    if (esp_wifi_sta_get_ap_info(&rec) == ESP_OK)
        strlcpy(out, (const char *)rec.ssid, cap);
}

void c6_wifi_ip(char *out, int cap)
{
    strlcpy(out, "0.0.0.0", cap);
    if (!s_sta_netif) return;
    esp_netif_ip_info_t ip = {0};
    if (esp_netif_get_ip_info(s_sta_netif, &ip) == ESP_OK)
        snprintf(out, cap, IPSTR, IP2STR(&ip.ip));
}

// ---- autoconnect -----------------------------------------------------------

// Scan, pick the strongest KNOWN AP, and connect to it. Returns true if a
// connect was issued. Mirrors WiFiMulti's "best known by RSSI" behaviour.
static bool pick_and_connect(void)
{
    char ssids[20][33];
    int8_t rssi[20];
    int n = c6_wifi_scan(ssids, rssi, 20);
    int best = -1;
    int8_t best_rssi = -128;
    char pass[64];
    char best_pass[64] = {0};
    for (int i = 0; i < n; i++) {
        if (is_known(ssids[i], pass, sizeof(pass)) && rssi[i] > best_rssi) {
            best = i;
            best_rssi = rssi[i];
            strlcpy(best_pass, pass, sizeof(best_pass));
        }
    }
    if (best < 0) return false;
    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, ssids[best], sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, best_pass, sizeof(wc.sta.password));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_LOGI(TAG, "connecting to '%s' (rssi %d)", ssids[best], best_rssi);
    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) ESP_LOGW(TAG, "connect: %s", esp_err_to_name(err));
    return true;
}

static void autoconnect_task(void *arg)
{
    for (;;) {
        if (!s_connected) {
            char target[33] = {0};
            xSemaphoreTake(s_known_mtx, portMAX_DELAY);
            strlcpy(target, s_connect_target, sizeof(target));
            // Hold the list lock through connect(): forget() cannot clear a
            // target after this snapshot but before we issue the stale retry.
            if (target[0] && strcmp(target, s_connect_target) == 0)
                esp_wifi_connect();
            xSemaphoreGive(s_known_mtx);
            if (target[0]) {
                vTaskDelay(pdMS_TO_TICKS(5000));
                continue;
            }
            bool have_known;
            xSemaphoreTake(s_known_mtx, portMAX_DELAY);
            have_known = s_known_count > 0;
            xSemaphoreGive(s_known_mtx);
            if (have_known) pick_and_connect();
        }
        vTaskDelay(pdMS_TO_TICKS(s_connected ? 10000 : 5000));
    }
}

// ---- events ----------------------------------------------------------------

static void wifi_evt(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_connected) ESP_LOGW(TAG, "disconnected; will retry");
        s_connected = false;   // autoconnect task rescans + reconnects
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_connected = true;
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        xSemaphoreTake(s_known_mtx, portMAX_DELAY);
        wifi_ap_record_t rec;
        if (esp_wifi_sta_get_ap_info(&rec) == ESP_OK &&
            strcmp(s_connect_target, (const char *)rec.ssid) == 0)
            s_connect_target[0] = '\0';
        xSemaphoreGive(s_known_mtx);
        ESP_LOGI(TAG, "WiFi up: ip=" IPSTR, IP2STR(&e->ip_info.ip));
    }
}

void c6_wifi_start(void)
{
    s_scan_mtx  = xSemaphoreCreateMutex();
    s_known_mtx = xSemaphoreCreateMutex();

    s_sta_netif = esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_evt, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_evt, NULL, NULL));

    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&ic));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());

    wifi_load_all();

#ifdef C6_WIFI_DEV_SEED
    if (s_known_count == 0) {
        ESP_LOGW(TAG, "NVS empty; seeding from secrets.h (dev only)");
        c6_wifi_add(WIFI_SSID, WIFI_PASS);
    }
#endif

    xTaskCreate(autoconnect_task, "c6_wifi_ac", 4096, NULL, 5, NULL);
    ESP_LOGI(TAG, "autoconnect started (%d known)", s_known_count);
}
