// Phase 2: C6 network-gateway firmware. NVS boot-mode dispatch; in gateway
// mode: NVS-backed WiFi autoconnect (c6_wifi) -> eppp PPP server over SPI ->
// NAPT. (Task 5 adds MicroLink + the 100.x route.)
//
// Acceptance (build-and-observe):
//   PASS = (a) `pio run -e c6-gateway` builds for esp32c6 / 4MB;
//          (b) boots without a reboot-loop;
//          (c) empty NVS -> C6_MODE_GATEWAY (default), "mode=gateway";
//          (d) a provisioned network autoconnects (no secrets.h needed) and the
//              eppp server + NAPT come up; wrong creds -> retry, gateway alive.
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "esp_console.h"
#include "driver/spi_common.h"
#include "eppp_link.h"
#include "c6_mode.h"
#include "c6_sniffer.h"
#include "c6_wifi.h"
#include "c6_control.h"
#include "c6_vpn.h"
#include "c6_led.h"

static const char *TAG = "c6-gw";

// S3<->C6 SPI link pins (same GPIO numbers as the S3 master; final deck wiring
// is re-picked in Phase-3 Task 4): SCLK 18, MOSI 19, MISO 20, CS 21, HS/INTR 3.
#define LINK_SPI_HOST   SPI2_HOST
#define C6_SCLK         18
#define C6_MOSI         19
#define C6_MISO         20
#define C6_CS           21   // S3 master drives CS on its GPIO17 (17 not broken out on C6)
#define C6_INTR          3   // handshake/data-ready, C6 -> S3

// ---- bootstrap console: `wifi add|forget|list|show` over USB-Serial-JTAG ----
// Dev provisioning path; the authoritative one is the control channel (Task 3).
// Passwords with spaces are not supported here (console splits on spaces) — use
// the control channel for those.
static int cmd_wifi(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "list") == 0) {
        c6_wifi_entry_t e[C6_WIFI_MAX];
        int n = c6_wifi_list(e, C6_WIFI_MAX);
        printf("%d known:\n", n);
        for (int i = 0; i < n; i++) printf("  [%d] %s\n", i, e[i].ssid);  // no passwords
    } else if (argc >= 4 && strcmp(argv[1], "add") == 0) {
        printf("%s\n", c6_wifi_add(argv[2], argv[3]) == ESP_OK ? "ok" : "err");
    } else if (argc >= 3 && strcmp(argv[1], "forget") == 0) {
        printf("%s\n", c6_wifi_forget(argv[2]) == ESP_OK ? "ok" : "not found");
    } else if (argc >= 2 && strcmp(argv[1], "show") == 0) {
        char ssid[33], ip[16];
        c6_wifi_ssid(ssid, sizeof(ssid));
        c6_wifi_ip(ip, sizeof(ip));
        printf("connected=%d ssid=%s rssi=%d ip=%s\n",
               c6_wifi_connected(), ssid, c6_wifi_rssi(), ip);
    } else {
        printf("usage: wifi add <ssid> <pass> | forget <ssid> | list | show\n");
    }
    return 0;
}

// "mode gateway|sniffer" — switch the C6's role. The flag is persisted to NVS
// and the chip reboots into the new role.
//
// This command is the ONLY way to enter sniffer mode from the field: the
// control channel that also carries "mode" rides on the eppp/PPP link, and
// eppp does not exist in sniffer mode. The USB console (USB-Serial-JTAG) is
// therefore always available, in both roles.
//
// Order matters when switching to sniffer: switch the C6 FIRST, then the deck
// (its "mode" command lives on the deck's own USB console). See
// docs/superpowers/plans/2026-12-12-decker-c6-dual-role-sniffer-gateway.md.
static int cmd_mode(int argc, char **argv)
{
    if (argc != 2) {
        printf("usage: mode gateway|sniffer\n");
        printf("current: %s\n", c6_mode_get() == C6_MODE_SNIFFER ? "sniffer" : "gateway");
        return 1;
    }
    c6_mode_t target;
    if (strcmp(argv[1], "gateway") == 0)      target = C6_MODE_GATEWAY;
    else if (strcmp(argv[1], "sniffer") == 0) target = C6_MODE_SNIFFER;
    else {
        printf("unknown role '%s' (use gateway|sniffer)\n", argv[1]);
        return 1;
    }
    if (c6_mode_set(target) != ESP_OK) {
        printf("failed to persist mode\n");
        return 1;
    }
    printf("mode -> %s; rebooting in 1s\n", argv[1]);
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    return 0;
}

// "ch" — the 802.15.4 channel, and how to change it. The BOOT button hops
// one channel at a time; this command does the same thing from the console
// (and can jump straight to a channel). Only meaningful in sniffer mode —
// in gateway mode the C6's radio is WiFi.
static int cmd_ch_c(int argc, char **argv)
{
    return c6_sniffer_channel_cmd(argc, argv);
}

static void console_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t rc = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    rc.prompt = "c6-gw>";
    const esp_console_cmd_t cmd = {
        .command = "wifi", .help = "wifi add/forget/list/show", .func = &cmd_wifi,
    };
    const esp_console_cmd_t cmd_mode_c = {
        .command = "mode", .help = "mode gateway|sniffer", .func = &cmd_mode,
    };
    const esp_console_cmd_t cmd_ch = {
        .command = "ch", .help = "ch | ch <11..26> | ch + | ch -", .func = &cmd_ch_c,
    };
    esp_console_dev_usb_serial_jtag_config_t dev = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    if (esp_console_new_repl_usb_serial_jtag(&dev, &rc, &repl) != ESP_OK) {
        ESP_LOGW(TAG, "console init failed (non-fatal)");
        return;
    }
    esp_console_cmd_register(&cmd);
    esp_console_cmd_register(&cmd_mode_c);
    esp_console_cmd_register(&cmd_ch);
    esp_console_start_repl(repl);
}

// The gateway role: WiFi autoconnect (background) -> eppp PPP server over SPI
// -> NAPT. Non-blocking WiFi means the gateway comes up even with no/wrong
// creds; egress begins once WiFi associates.
static void gateway_run(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    c6_wifi_start();   // NVS-backed autoconnect, non-blocking
    c6_led_start();    // WS2812 status LED; reflects WiFi/VPN even before PPP is up
    // The USB console is started in app_main (both roles need it).

    // Bring the Tailscale tunnel up over WiFi. Started BEFORE eppp_listen
    // (which blocks until the S3 PPP client connects) because the tunnel runs
    // over WiFi and must not wait on the deck link. Non-blocking; stays "idle"
    // if no NVS auth-key (c6cfg/tskey) — NAPT egress is unaffected either way.
    c6_vpn_start(NULL);

    eppp_config_t cfg = EPPP_DEFAULT_SERVER_CONFIG();
    cfg.transport     = EPPP_TRANSPORT_SPI;
    cfg.spi.host      = LINK_SPI_HOST;
    cfg.spi.is_master = false;          // C6 = SPI slave (S3 is master)
    cfg.spi.sclk      = C6_SCLK;
    cfg.spi.mosi      = C6_MOSI;
    cfg.spi.miso      = C6_MISO;
    cfg.spi.cs        = C6_CS;
    cfg.spi.intr      = C6_INTR;
    cfg.spi.freq      = 5 * 1000 * 1000;   // 5MHz: 10MHz was marginal on the
                                           // provisional wiring; match S3 master.

    ESP_LOGI(TAG, "eppp_listen: waiting for S3 PPP client over SPI...");
    esp_netif_t *eppp_netif = eppp_listen(&cfg);
    if (eppp_netif == NULL) {
        ESP_LOGE(TAG, "eppp_listen failed");
        return;
    }
    ESP_LOGI(TAG, "PPP client connected; enabling NAPT");
    ESP_ERROR_CHECK(esp_netif_napt_enable(eppp_netif));
    c6_control_start(eppp_netif);   // deck control channel over the PPP link
    ESP_LOGI(TAG, "gateway up: S3 PPP <-> NAPT <-> WiFi");

    while (1) {
        ESP_LOGI(TAG, "gw alive (wifi=%d)", c6_wifi_connected());
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());

    c6_mode_t mode = c6_mode_get();
    // The USB console is started in BOTH roles: "mode gateway|sniffer" is the
    // only way back from sniffer mode (the control channel rides on eppp, and
    // eppp does not exist in sniffer mode).
    console_start();
    switch (mode) {
    case C6_MODE_GATEWAY:
        ESP_LOGI(TAG, "mode=gateway");
        gateway_run();   // never returns in normal operation
        break;
    case C6_MODE_SNIFFER:
        ESP_LOGI(TAG, "mode=sniffer");
        c6_sniffer_run();   // never returns in normal operation
        break;
    }

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}
