#include "c6_control.h"
#include "c6_wifi.h"
#include "c6_mode.h"
#include "c6_vpn.h"
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "lwip/sockets.h"
#include "cJSON.h"

static const char *TAG = "c6-ctrl";
#define CTRL_PORT   7777
#define FRAME_MAX   512

static esp_netif_t *s_eppp_netif;   // the PPP link we bind the channel to

// ---- send helpers ----------------------------------------------------------

static void send_all(int fd, const char *buf, int len)
{
    int off = 0;
    while (off < len) {
        int w = send(fd, buf + off, len - off, 0);
        if (w <= 0) return;
        off += w;
    }
}

// Serialize `root`, append '\n', send, and free both the string and `root`.
static void send_json(int fd, cJSON *root)
{
    char *s = cJSON_PrintUnformatted(root);
    if (s) {
        send_all(fd, s, strlen(s));
        send_all(fd, "\n", 1);
        cJSON_free(s);
    }
    cJSON_Delete(root);
}

static void send_err(int fd, const char *msg)
{
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", false);
    cJSON_AddStringToObject(r, "err", msg);
    send_json(fd, r);
}

static void send_ok(int fd)
{
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    send_json(fd, r);
}

// ---- command handlers ------------------------------------------------------

static void cmd_scan(int fd)
{
    c6_wifi_entry_t known[C6_WIFI_MAX];
    int kn = c6_wifi_list(known, C6_WIFI_MAX);
    char ssids[20][33];
    int8_t rssi[20];
    int n = c6_wifi_scan(ssids, rssi, 20);

    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    cJSON *nets = cJSON_AddArrayToObject(r, "nets");
    for (int i = 0; i < n; i++) {
        bool is_known = false;
        for (int j = 0; j < kn; j++)
            if (strcmp(known[j].ssid, ssids[i]) == 0) { is_known = true; break; }
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "ssid", ssids[i]);
        cJSON_AddNumberToObject(o, "rssi", rssi[i]);
        cJSON_AddBoolToObject(o, "known", is_known);
        cJSON_AddItemToArray(nets, o);
    }
    send_json(fd, r);
}

static void cmd_connect(int fd, cJSON *req)
{
    cJSON *ssid = cJSON_GetObjectItem(req, "ssid");
    cJSON *pass = cJSON_GetObjectItem(req, "pass");
    if (!cJSON_IsString(ssid) || ssid->valuestring[0] == '\0') {
        send_err(fd, "ssid required");
        return;
    }
    const char *p = cJSON_IsString(pass) ? pass->valuestring : "";
    if (c6_wifi_add(ssid->valuestring, p) != ESP_OK) {
        send_err(fd, "add failed");
        return;
    }
    c6_wifi_reconnect();   // join the new network now, not on the next poll
    send_ok(fd);
}

static void cmd_forget(int fd, cJSON *req)
{
    cJSON *ssid = cJSON_GetObjectItem(req, "ssid");
    if (!cJSON_IsString(ssid)) { send_err(fd, "ssid required"); return; }
    if (c6_wifi_forget(ssid->valuestring) == ESP_OK) send_ok(fd);
    else send_err(fd, "not found");
}

static void cmd_list(int fd)
{
    c6_wifi_entry_t known[C6_WIFI_MAX];
    int kn = c6_wifi_list(known, C6_WIFI_MAX);
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    cJSON *arr = cJSON_AddArrayToObject(r, "known");
    for (int i = 0; i < kn; i++)
        cJSON_AddItemToArray(arr, cJSON_CreateString(known[i].ssid));  // no passwords
    send_json(fd, r);
}

static void cmd_status(int fd)
{
    char ssid[33], ip[16];
    c6_wifi_ssid(ssid, sizeof(ssid));
    c6_wifi_ip(ip, sizeof(ip));

    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    cJSON *wifi = cJSON_AddObjectToObject(r, "wifi");
    cJSON_AddBoolToObject(wifi, "up", c6_wifi_connected());
    cJSON_AddStringToObject(wifi, "ssid", ssid);
    cJSON_AddNumberToObject(wifi, "rssi", c6_wifi_rssi());
    cJSON_AddStringToObject(wifi, "ip", ip);
    cJSON *vpn = cJSON_AddObjectToObject(r, "vpn");
    cJSON_AddStringToObject(vpn, "state", c6_vpn_state_str());
    uint32_t vip = c6_vpn_ip();   // host byte order, 0 until connected
    char vip_str[16];
    snprintf(vip_str, sizeof(vip_str), "%u.%u.%u.%u",
             (unsigned)(vip >> 24) & 0xff, (unsigned)(vip >> 16) & 0xff,
             (unsigned)(vip >> 8) & 0xff, (unsigned)vip & 0xff);
    cJSON_AddStringToObject(vpn, "vpn_ip", vip_str);
    send_json(fd, r);
}

static void cmd_vpn(int fd, cJSON *req)
{
    cJSON *en = cJSON_GetObjectItem(req, "enable");
    if (!cJSON_IsBool(en)) { send_err(fd, "enable required"); return; }
    c6_vpn_set_enabled(cJSON_IsTrue(en));
    send_ok(fd);
}

static void cmd_mode(int fd, cJSON *req)
{
    cJSON *m = cJSON_GetObjectItem(req, "mode");
    if (!cJSON_IsString(m)) { send_err(fd, "mode required"); return; }
    c6_mode_t target;
    if (strcmp(m->valuestring, "gateway") == 0)      target = C6_MODE_GATEWAY;
    else if (strcmp(m->valuestring, "sniffer") == 0) target = C6_MODE_SNIFFER;
    else { send_err(fd, "bad mode"); return; }
    send_ok(fd);                 // ack BEFORE reboot so the client sees it
    vTaskDelay(pdMS_TO_TICKS(200));
    c6_mode_set(target);
    ESP_LOGW(TAG, "mode -> %s; rebooting", m->valuestring);
    esp_restart();
}

static void handle_line(int fd, char *line)
{
    cJSON *req = cJSON_Parse(line);
    if (!req) { send_err(fd, "bad json"); return; }
    cJSON *cmd = cJSON_GetObjectItem(req, "cmd");
    if (!cJSON_IsString(cmd)) { send_err(fd, "no cmd"); cJSON_Delete(req); return; }

    const char *c = cmd->valuestring;
    if      (strcmp(c, "scan") == 0)    cmd_scan(fd);
    else if (strcmp(c, "connect") == 0) cmd_connect(fd, req);
    else if (strcmp(c, "forget") == 0)  cmd_forget(fd, req);
    else if (strcmp(c, "list") == 0)    cmd_list(fd);
    else if (strcmp(c, "status") == 0)  cmd_status(fd);
    else if (strcmp(c, "vpn") == 0)     cmd_vpn(fd, req);
    else if (strcmp(c, "mode") == 0)    cmd_mode(fd, req);
    else                                send_err(fd, "unknown cmd");

    cJSON_Delete(req);
}

// Read one client connection, dispatching each '\n'-terminated frame. A frame
// longer than FRAME_MAX is drained to the next '\n' and rejected, keeping the
// connection alive (Review Focus: malformed/oversized frame must not crash).
static void client_loop(int fd)
{
    char buf[FRAME_MAX + 1];
    int len = 0;
    bool overflow = false;
    for (;;) {
        char ch;
        int r = recv(fd, &ch, 1, 0);
        if (r <= 0) return;            // client closed or error
        if (ch == '\r') continue;
        if (ch == '\n') {
            if (overflow) { send_err(fd, "frame too long"); }
            else { buf[len] = '\0'; handle_line(fd, buf); }
            len = 0;
            overflow = false;
            continue;
        }
        if (len >= FRAME_MAX) { overflow = true; continue; }   // keep draining
        buf[len++] = ch;
    }
}

// Wait until the eppp link has an IP. PPP assigns the server IP during IPCP
// negotiation with the S3 client, which may not be done when the task starts;
// poll until it is. We bind ONLY to this IP (never INADDR_ANY), so the channel
// — which carries the password-bearing `connect` and the reboot-triggering
// `mode` — stays link-local to the deck over the PPP link and is unreachable
// from the C6's WiFi subnet. No deck connected => no IP => we simply keep
// waiting (channel effectively off), which is the correct fail-closed state.
static uint32_t wait_for_eppp_ip(void)
{
    for (;;) {
        esp_netif_ip_info_t ip = {0};
        if (s_eppp_netif && esp_netif_get_ip_info(s_eppp_netif, &ip) == ESP_OK
            && ip.ip.addr)
            return ip.ip.addr;          // lwip ip4 addr is already network order
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

static void listener_task(void *arg)
{
    uint32_t bind_addr = wait_for_eppp_ip();
    // Only the PPP client (the deck) may connect. Binding to the eppp IP is NOT
    // enough isolation: NAPT needs CONFIG_LWIP_IP_FORWARD, and under lwIP's weak
    // host model a packet arriving on the WiFi netif addressed to the eppp IP
    // can be accepted. So we also check the peer address on every accept. The
    // eppp /30 allocates server = our IP and client = our IP + 1
    // (EPPP_DEFAULT_SERVER_CONFIG: 192.168.11.1 / .2); endianness-safe via ntohl.
    uint32_t expected_peer = htonl(ntohl(bind_addr) + 1);

    int srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (srv < 0) { ESP_LOGE(TAG, "socket failed"); vTaskDelete(NULL); return; }
    int yes = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(CTRL_PORT);
    addr.sin_addr.s_addr = bind_addr;   // eppp IP only (never INADDR_ANY)
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        ESP_LOGE(TAG, "bind :%d failed (errno %d)", CTRL_PORT, errno);
        close(srv);
        vTaskDelete(NULL);
        return;
    }
    listen(srv, 1);
    ESP_LOGI(TAG, "control channel listening on :%d", CTRL_PORT);

    for (;;) {
        struct sockaddr_in cli;
        socklen_t cl = sizeof(cli);
        int fd = accept(srv, (struct sockaddr *)&cli, &cl);
        if (fd < 0) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        if (cli.sin_addr.s_addr != expected_peer) {
            // Not the PPP client — drop (defends the weak-host path above).
            ESP_LOGW(TAG, "rejecting connection from non-PPP peer");
            close(fd);
            continue;
        }
        // Idle timeout so a stuck client can't hold the single-client listener.
        struct timeval tv = { .tv_sec = 30, .tv_usec = 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ESP_LOGI(TAG, "client connected");
        client_loop(fd);
        close(fd);
        ESP_LOGI(TAG, "client disconnected");
    }
}

void c6_control_start(esp_netif_t *eppp_netif)
{
    s_eppp_netif = eppp_netif;
    xTaskCreate(listener_task, "c6_ctrl", 6144, NULL, 5, NULL);
}
