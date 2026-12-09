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
    // Resolve the auth-key: explicit arg wins, else NVS c6cfg/tskey. Never log it.
    if (auth_key && auth_key[0]) {
        strlcpy(s_auth_key, auth_key, sizeof(s_auth_key));
    } else {
        nvs_get_cfg_str("tskey", s_auth_key, sizeof(s_auth_key));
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

uint32_t c6_vpn_ip(void)
{
    return s_ml ? microlink_get_vpn_ip(s_ml) : 0;
}

void c6_vpn_set_enabled(bool on)
{
    if (on) {
        s_enabled = true;
        if (!s_ml) {
            c6_vpn_start(NULL);          // fresh init+start (reads NVS key)
        } else {
            microlink_start(s_ml);       // resume a previously stopped tunnel
        }
    } else {
        s_enabled = false;
        if (s_ml) microlink_stop(s_ml);  // state reported as "idle" while disabled
    }
}
