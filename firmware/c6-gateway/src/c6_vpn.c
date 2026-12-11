#include "c6_vpn.h"
#include "c6_wifi.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_err.h"
#include "nvs.h"
#include "microlink.h"

// ===========================================================================
// DATA-PATH DESIGN RULING (Phase-2 Task 5, Step 2) — 100.x routing for the S3
// ---------------------------------------------------------------------------
// This file brings the Tailscale tunnel up ON THE C6 and exposes its state to
// the control channel. It does NOT yet forward the S3 deck's 100.x traffic
// into the tunnel. Why, and what the mechanism will be:
//
//   MicroLink's WireGuard interface is a RAW lwIP netif (ml_wg_mgr.c adds it
//   with netif->input=tcpip_input, bypassing esp_netif), and its ENTIRE public
//   API is socket-based (microlink_tcp_connect / microlink_tcp_detach_fd —
//   the latter hands an already-tunnel-routed fd to ssh). There is no
//   esp_netif handle to attach esp_netif_napt_enable() to, so the plan's
//   sketch of "IP-forward eppp->WG with SNAT" cannot be expressed through the
//   library's public API without reaching into its internals.
//
//   The library-intended variant-iii data-path is therefore a SOCKET PROXY
//   over the PPP link: the S3's deck_core vpn_tcp_connect(ip,port) (Phase-3
//   Task 6) asks the C6 to open a tunnel connection; the C6 calls
//   microlink_tcp_connect() to the 100.x target and splices bytes back over
//   PPP. That half is co-designed with the S3 counterpart (Phase-3 Task 6)
//   and can only be validated once the soldered C6<->S3 link is on the bench,
//   so it is deliberately deferred rather than shipped blind here.
//
//   Deliverable now (verifiable by build + the Task-4 CONNECTED gate):
//   the tunnel reaches ML_STATE_CONNECTED on WiFi and the control channel
//   reports live vpn.state / vpn_ip. The end-to-end 100.x splice lands with
//   Phase-3 Task 6 + the hardware gate.
//
// SECURITY — forward isolation (automated review, MEDIUM, unintended IP
// forwarding). CONFIG_LWIP_IP_FORWARD=y (needed for the eppp<->WiFi NAPT path)
// plus the WG lwIP netif means lwIP could, in principle, forward tailnet->LAN
// (WG->WiFi) or inbound WG packets whose inner dest is not the C6's own VPN IP.
// That is NOT intended: WG traffic is handled by MicroLink's own sockets, never
// by ip_forward, so forwarding to/from the WG netif should be denied outright.
// The exploit path (an eppp<->WG route) is not wired yet — the data-path above
// is deliberately a userspace socket proxy — so there is no WG forwarding path
// in this build. The hook (LWIP_HOOK_IP4_CANFORWARD denying any forward whose
// src or dest netif is the WG netif; allow only the explicit eppp<->WiFi NAPT
// pair) MUST be added together with the data-path wiring (Phase-3 Task 6), when
// forwarding to/from WG is actually enabled and testable on the soldered bench.
// Tracked as a required part of that task, not optional hardening.
// ===========================================================================

static const char *TAG = "c6-vpn";

static microlink_t *s_ml;
static microlink_udp_socket_t *s_udp;
static microlink_udp_rx_cb_t s_udp_cb;
static void *s_udp_cb_arg;
static SemaphoreHandle_t s_udp_lock;
static bool         s_enabled = true;
static char         s_auth_key[192];   // tskey-auth-... with headroom; never logged
static char         s_dev_name[64];

// Read a string from NVS "c6cfg"; returns true on a non-empty value.
static bool nvs_get_cfg_str(const char *key, char *buf, size_t cap)
{
    nvs_handle_t h;
    buf[0] = '\0';
    if (nvs_open("c6cfg", NVS_READONLY, &h) != ESP_OK) return false;
    size_t len = cap;
    esp_err_t e = nvs_get_str(h, key, buf, &len);
    nvs_close(h);
    return e == ESP_OK && buf[0] != '\0';
}

static void vpn_start_task(void *arg)
{
    // Wait for WiFi to associate AND obtain an IP before the tunnel comes up.
    // MicroLink attaches to WIFI_STA_DEF; without an IP its handshake can't go.
    char ip[16];
    for (;;) {
        c6_wifi_ip(ip, sizeof(ip));
        if (c6_wifi_connected() && strcmp(ip, "0.0.0.0") != 0) break;
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    ESP_LOGI(TAG, "WiFi up (ip=%s); starting MicroLink tunnel", ip);

    microlink_config_t cfg = {
        .auth_key    = s_auth_key,
        .device_name = (s_dev_name[0] ? s_dev_name : microlink_default_device_name()),
        .enable_derp = true,
        .enable_stun = true,
        .enable_disco = true,
        .max_peers   = 16,
    };
    s_ml = microlink_init(&cfg);
    if (!s_ml) {
        ESP_LOGE(TAG, "microlink_init failed");
        vTaskDelete(NULL);
        return;
    }
    esp_err_t e = microlink_start(s_ml);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "microlink_start: %s", esp_err_to_name(e));
    }
    vTaskDelete(NULL);
}

void c6_vpn_start(const char *auth_key)
{
    if (!s_udp_lock) s_udp_lock = xSemaphoreCreateMutex();
    nvs_handle_t cfg;
    uint8_t enabled = 1;
    if (nvs_open("c6cfg", NVS_READONLY, &cfg) == ESP_OK) {
        nvs_get_u8(cfg, "tsen", &enabled);
        nvs_close(cfg);
    }
    s_enabled = enabled != 0;
    // Resolve the auth-key: explicit arg wins, else NVS c6cfg/tskey. Never log it.
    if (auth_key && auth_key[0]) {
        strlcpy(s_auth_key, auth_key, sizeof(s_auth_key));
    } else {
        nvs_get_cfg_str("tskey", s_auth_key, sizeof(s_auth_key));
    }
    if (!s_enabled) {
        ESP_LOGI(TAG, "VPN disabled in NVS");
        return;
    }
    // Optional device hostname on the tailnet (NVS c6cfg/dev); default otherwise.
    nvs_get_cfg_str("dev", s_dev_name, sizeof(s_dev_name));

    if (!s_auth_key[0]) {
        ESP_LOGW(TAG, "no Tailscale auth-key (NVS c6cfg/tskey empty) -> VPN down; "
                      "NAPT egress unaffected");
        return;   // state stays "idle"; s_ml == NULL
    }
    s_enabled = true;
    xTaskCreate(vpn_start_task, "c6vpn", 6144, NULL, 5, NULL);
}

const char *c6_vpn_state_str(void)
{
    static const char *const names[] = {
        "idle", "wifi_wait", "connecting", "registering",
        "connected", "reconnecting", "error",
    };
    if (!s_ml || !s_enabled) return "idle";
    microlink_state_t st = microlink_get_state(s_ml);
    if ((int)st < 0 || (int)st >= (int)(sizeof(names) / sizeof(names[0]))) {
        return "error";
    }
    return names[st];
}

bool c6_vpn_is_enabled(void) { return s_enabled; }
bool c6_vpn_has_auth_key(void) { return s_auth_key[0] != '\0'; }

uint32_t c6_vpn_ip(void)
{
    return s_ml ? microlink_get_vpn_ip(s_ml) : 0;
}

microlink_t *c6_vpn_handle(void)
{
    return s_enabled ? s_ml : NULL;
}

static void vpn_restart_task(void *arg)
{
    (void)arg;
    if (s_udp_lock) xSemaphoreTake(s_udp_lock, portMAX_DELAY);
    if (s_udp) { microlink_udp_close(s_udp); s_udp = NULL; }
    if (s_udp_lock) xSemaphoreGive(s_udp_lock);
    if (s_ml) {
        microlink_stop(s_ml);
        microlink_destroy(s_ml);
        s_ml = NULL;
    }
    s_enabled = true;
    c6_vpn_start(NULL);
    vTaskDelete(NULL);
}

bool c6_vpn_set_auth_key(const char *auth_key)
{
    if (!auth_key || !auth_key[0] || strlen(auth_key) >= sizeof(s_auth_key)) return false;
    nvs_handle_t h;
    if (nvs_open("c6cfg", NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t e = nvs_set_str(h, "tskey", auth_key);
    if (e == ESP_OK) e = nvs_set_u8(h, "tsen", 1);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    if (e != ESP_OK) return false;

    strlcpy(s_auth_key, auth_key, sizeof(s_auth_key));
    if (xTaskCreate(vpn_restart_task, "c6vpn_restart", 6144, NULL, 5, NULL) != pdPASS)
        return false;
    return true;
}

static microlink_udp_socket_t *vpn_udp_get_locked(void)
{
    if (!s_enabled || !s_ml || !microlink_is_connected(s_ml)) return NULL;
    if (!s_udp) {
        s_udp = microlink_udp_create(s_ml, 0);
        if (s_udp && s_udp_cb)
            microlink_udp_set_rx_callback(s_udp, s_udp_cb, s_udp_cb_arg);
    }
    return s_udp;
}

/* Create the tailnet UDP socket as soon as the tunnel is up, so the first
 * mosh packet does not have to race the socket creation. Without this the
 * deck's first mosh packets were dropped with ESP_ERR_INVALID_STATE (the
 * socket did not exist yet) and the mosh session started several seconds
 * late. */
void c6_vpn_udp_ensure_socket(void)
{
    if (!s_udp_lock) s_udp_lock = xSemaphoreCreateMutex();
    if (!s_udp_lock) return;
    xSemaphoreTake(s_udp_lock, portMAX_DELAY);
    vpn_udp_get_locked();
    xSemaphoreGive(s_udp_lock);
}

bool c6_vpn_udp_ready(void)
{
    if (!s_udp_lock) s_udp_lock = xSemaphoreCreateMutex();
    if (!s_udp_lock) return false;
    xSemaphoreTake(s_udp_lock, portMAX_DELAY);
    bool ready = (s_udp != NULL);
    xSemaphoreGive(s_udp_lock);
    return ready;
}

esp_err_t c6_vpn_udp_set_rx_callback(microlink_udp_rx_cb_t cb, void *user_data)
{
    if (!s_udp_lock) s_udp_lock = xSemaphoreCreateMutex();
    if (!s_udp_lock) return ESP_ERR_NO_MEM;
    xSemaphoreTake(s_udp_lock, portMAX_DELAY);
    s_udp_cb = cb;
    s_udp_cb_arg = user_data;
    microlink_udp_socket_t *sock = vpn_udp_get_locked();
    esp_err_t e = sock ? microlink_udp_set_rx_callback(sock, cb, user_data) : ESP_ERR_INVALID_STATE;
    xSemaphoreGive(s_udp_lock);
    return e;
}

esp_err_t c6_vpn_udp_send(uint32_t dest_ip, uint16_t dest_port,
                          const void *data, size_t len)
{
    if (!data || !len || len > 1400) return ESP_ERR_INVALID_ARG;
    if (!s_udp_lock) s_udp_lock = xSemaphoreCreateMutex();
    if (!s_udp_lock) return ESP_ERR_NO_MEM;
    xSemaphoreTake(s_udp_lock, portMAX_DELAY);
    microlink_udp_socket_t *sock = vpn_udp_get_locked();
    esp_err_t e = sock ? microlink_udp_send(sock, dest_ip, dest_port, data, len)
                       : ESP_ERR_INVALID_STATE;
    xSemaphoreGive(s_udp_lock);
    return e;
}

void c6_vpn_set_enabled(bool on)
{
    nvs_handle_t h;
    if (nvs_open("c6cfg", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "tsen", on ? 1 : 0);
        nvs_commit(h);
        nvs_close(h);
    }
    if (on) {
        s_enabled = true;
        if (!s_ml) {
            c6_vpn_start(NULL);          // fresh init+start (reads NVS key)
        } else {
            microlink_start(s_ml);       // resume a previously stopped tunnel
        }
    } else {
        s_enabled = false;
        if (s_udp_lock) xSemaphoreTake(s_udp_lock, portMAX_DELAY);
        if (s_udp) { microlink_udp_close(s_udp); s_udp = NULL; }
        if (s_udp_lock) xSemaphoreGive(s_udp_lock);
        if (s_ml) microlink_stop(s_ml);  // state reported as "idle" while disabled
    }
}
