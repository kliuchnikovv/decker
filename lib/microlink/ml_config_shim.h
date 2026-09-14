#pragma once
// MicroLink Kconfig defaults for building outside ESP-IDF menuconfig (arduino
// framework has no Kconfig). Force-included via -include in platformio.ini.
// Values mirror lib/microlink/Kconfig defaults. Bool options that default 'n'
// are left undefined (evaluate to 0 in #if). Runtime creds come from NVS, so
// the WiFi/auth/device-name strings stay empty here.

#ifndef CONFIG_ML_MAX_PEERS
#define CONFIG_ML_MAX_PEERS 16
#endif
#ifndef CONFIG_ML_PRIORITY_PEER_IP
#define CONFIG_ML_PRIORITY_PEER_IP ""
#endif
#ifndef CONFIG_ML_NVS_MAX_PEERS
#define CONFIG_ML_NVS_MAX_PEERS 64
#endif
#ifndef CONFIG_ML_H2_BUFFER_SIZE_KB
#define CONFIG_ML_H2_BUFFER_SIZE_KB 512
#endif
#ifndef CONFIG_ML_JSON_BUFFER_SIZE_KB
#define CONFIG_ML_JSON_BUFFER_SIZE_KB 512
#endif

#ifndef CONFIG_ML_WIFI_SSID
#define CONFIG_ML_WIFI_SSID ""
#endif
#ifndef CONFIG_ML_WIFI_PASSWORD
#define CONFIG_ML_WIFI_PASSWORD ""
#endif
#ifndef CONFIG_ML_TAILSCALE_AUTH_KEY
#define CONFIG_ML_TAILSCALE_AUTH_KEY ""
#endif
#ifndef CONFIG_ML_DEVICE_NAME
#define CONFIG_ML_DEVICE_NAME ""
#endif

#ifndef CONFIG_ML_ENABLE_CONFIG_HTTPD
#define CONFIG_ML_ENABLE_CONFIG_HTTPD 1
#endif
#ifndef CONFIG_ML_CONFIG_MAX_ALLOWED_PEERS
#define CONFIG_ML_CONFIG_MAX_ALLOWED_PEERS 512
#endif

// Network switching (WiFi<->cellular) — disabled, but ints may be referenced.
#ifndef CONFIG_ML_NET_SWITCH_WIFI_TIMEOUT_MS
#define CONFIG_ML_NET_SWITCH_WIFI_TIMEOUT_MS 30000
#endif
#ifndef CONFIG_ML_NET_SWITCH_HEALTH_INTERVAL_MS
#define CONFIG_ML_NET_SWITCH_HEALTH_INTERVAL_MS 30000
#endif
#ifndef CONFIG_ML_NET_SWITCH_FAILBACK_MS
#define CONFIG_ML_NET_SWITCH_FAILBACK_MS 120000
#endif

// Cellular — disabled (WiFi/hotspot only), but pin/string ints may be referenced.
#ifndef CONFIG_ML_CELLULAR_TX_PIN
#define CONFIG_ML_CELLULAR_TX_PIN 43
#endif
#ifndef CONFIG_ML_CELLULAR_RX_PIN
#define CONFIG_ML_CELLULAR_RX_PIN 44
#endif
#ifndef CONFIG_ML_CELLULAR_PWRKEY_PIN
#define CONFIG_ML_CELLULAR_PWRKEY_PIN -1
#endif
#ifndef CONFIG_ML_CELLULAR_DTR_PIN
#define CONFIG_ML_CELLULAR_DTR_PIN -1
#endif
#ifndef CONFIG_ML_CELLULAR_APN
#define CONFIG_ML_CELLULAR_APN ""
#endif
#ifndef CONFIG_ML_CELLULAR_SIM_PIN
#define CONFIG_ML_CELLULAR_SIM_PIN ""
#endif
#ifndef CONFIG_ML_CELLULAR_PPP_USER
#define CONFIG_ML_CELLULAR_PPP_USER ""
#endif
#ifndef CONFIG_ML_CELLULAR_PPP_PASS
#define CONFIG_ML_CELLULAR_PPP_PASS ""
#endif
