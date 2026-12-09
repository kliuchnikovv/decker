// C6 WiFi uplink: NVS-backed known-network store + WiFiMulti-style autoconnect,
// plus scan/status accessors for the control channel (Task 3) and VPN (Task 5).
//
// The NVS layout is byte-compatible with the S3 deck's lib/deck_core/wifi.cpp
// (namespace "wifi": key "n" = u8 count, "s0".."s7" = SSID strings,
// "p0".."p7" = passphrase strings, oldest evicted at index 0). Arduino
// Preferences writes those via nvs_set_str/u8, so IDF nvs_get_* reads them back.
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define C6_WIFI_MAX 8   // matches the S3 deck's WIFI_MAX_KNOWN

typedef struct {
    char ssid[33];   // 32 + NUL
    char pass[64];
} c6_wifi_entry_t;

// Load the known-network list from NVS, bring up STA, and start the background
// autoconnect task (scan -> pick the strongest KNOWN AP -> connect; retry on
// disconnect). Non-blocking: returns immediately, so the eppp server + NAPT can
// come up regardless of WiFi state (wrong creds must not wedge the gateway).
void c6_wifi_start(void);

// Known-network management (persisted to NVS; mirrors wifi_add_or_update /
// wifi_remove). c6_wifi_add upserts and evicts the oldest when full.
esp_err_t c6_wifi_add(const char *ssid, const char *pass);
esp_err_t c6_wifi_connect(const char *ssid, const char *pass);
esp_err_t c6_wifi_forget(const char *ssid);
// Copy known entries (passwords included — internal use; the control channel
// must NOT leak passwords, so it uses only the ssid field). Returns the count.
int c6_wifi_list(c6_wifi_entry_t *out, int max);

// Synchronous scan. Fills out[] SSIDs and rssi[] (both sized >= max), returns
// the number of APs found (<= max), or 0 on error. Thread-safe against the
// autoconnect task.
int c6_wifi_scan(char ssids[][33], int8_t *rssi, int max);

// Force the autoconnect task to re-evaluate now (disconnect -> rescan -> pick
// strongest known). Used by the control channel after a `connect` so a newly
// added network is joined immediately instead of on the next poll cycle.
void c6_wifi_reconnect(void);

// Live status.
bool   c6_wifi_connected(void);
int8_t c6_wifi_rssi(void);              // 0 when not connected
void   c6_wifi_ssid(char *out, int cap); // "" when not connected
void   c6_wifi_ip(char *out, int cap);   // "0.0.0.0" when no IP

#ifdef __cplusplus
}
#endif
