#include "c6_control.h"
#include "c6_wifi.h"
#include "c6_mode.h"
#include "c6_vpn.h"
#include "microlink.h"
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "lwip/sockets.h"
#include "cJSON.h"

static const char *TAG = "c6-ctrl";
#define CTRL_PORT   7777
#define MOSH_UDP_PORT 7778
#define FRAME_MAX   2048

static esp_netif_t *s_eppp_netif;   // the PPP link we bind the channel to
static volatile bool s_proxy_active;
static SemaphoreHandle_t s_mosh_lock;
static int s_mosh_fd = -1;
static struct sockaddr_in s_mosh_peer;
static bool s_mosh_peer_valid;
static uint32_t s_mosh_target_ip;
static uint16_t s_mosh_target_port;
static void send_err(int fd, const char *msg);

void c6_control_mosh_udp_rx(microlink_udp_socket_t *sock, uint32_t src_ip,
                            uint16_t src_port, const uint8_t *data,
                            size_t len, void *user_data)
{
    (void)sock; (void)user_data;
    if (!s_mosh_lock || !data || len == 0) return;
    xSemaphoreTake(s_mosh_lock, portMAX_DELAY);
    bool match = (s_mosh_fd >= 0 && s_mosh_peer_valid &&
                  src_ip == s_mosh_target_ip && src_port == s_mosh_target_port);
    if (match) {
        int sent = sendto(s_mosh_fd, data, len, 0,
                          (struct sockaddr *)&s_mosh_peer, sizeof(s_mosh_peer));
        if (sent < 0) {
            ESP_LOGW(TAG, "mosh udp tx back failed: %u bytes to deck (errno %d)",
                     (unsigned)len, errno);
        }
    } else {
        ESP_LOGW(TAG, "mosh udp rx DROPPED: %u bytes from %u.%u.%u.%u:%u (expect %u.%u.%u.%u:%u)",
                 (unsigned)len,
                 (unsigned)(src_ip >> 24) & 0xff, (unsigned)(src_ip >> 16) & 0xff,
                 (unsigned)(src_ip >> 8) & 0xff, (unsigned)src_ip & 0xff,
                 (unsigned)src_port,
                 (unsigned)(s_mosh_target_ip >> 24) & 0xff,
                 (unsigned)(s_mosh_target_ip >> 16) & 0xff,
                 (unsigned)(s_mosh_target_ip >> 8) & 0xff,
                 (unsigned)s_mosh_target_ip & 0xff, (unsigned)s_mosh_target_port);
    }
    xSemaphoreGive(s_mosh_lock);
}

static uint32_t wait_for_eppp_ip(void);

static void mosh_udp_task(void *arg)
{
    (void)arg;
    s_mosh_lock = xSemaphoreCreateMutex();
    if (!s_mosh_lock) { vTaskDelete(NULL); return; }
    uint32_t bind_addr = wait_for_eppp_ip();
    uint32_t expected_peer = htonl(ntohl(bind_addr) + 1);
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) { ESP_LOGE(TAG, "Mosh UDP socket failed"); vTaskDelete(NULL); return; }
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(MOSH_UDP_PORT);
    addr.sin_addr.s_addr = bind_addr;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        ESP_LOGE(TAG, "Mosh UDP bind failed (errno %d)", errno);
        close(fd); vTaskDelete(NULL); return;
    }
    xSemaphoreTake(s_mosh_lock, portMAX_DELAY);
    s_mosh_fd = fd;
    xSemaphoreGive(s_mosh_lock);
    ESP_LOGI(TAG, "Mosh UDP proxy listening on :%d", MOSH_UDP_PORT);

    /* Make sure the tailnet UDP socket exists as soon as the tunnel is up.
     * It is created lazily on the first send otherwise, so the deck's first
     * mosh packets were dropped with ESP_ERR_INVALID_STATE and the session
     * started several seconds late. Retry here — the tunnel may still be
     * coming up when this task starts. */
    for (;;) {
        c6_vpn_udp_ensure_socket();
        if (c6_vpn_udp_ready()) break;
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGI(TAG, "Mosh UDP: tailnet socket ready");

    uint8_t packet[1406];
    for (;;) {
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);
        int n = recvfrom(fd, packet, sizeof(packet), 0,
                         (struct sockaddr *)&peer, &plen);
        if (n < 7 || peer.sin_addr.s_addr != expected_peer) continue;
        uint32_t target = ((uint32_t)packet[0] << 24) |
                          ((uint32_t)packet[1] << 16) |
                          ((uint32_t)packet[2] << 8) | packet[3];
        uint16_t port = ((uint16_t)packet[4] << 8) | packet[5];
        size_t payload_len = (size_t)n - 6;
        if ((target & 0xFFC00000u) != 0x64400000u || port == 0 || payload_len > 1400)
            continue;
        xSemaphoreTake(s_mosh_lock, portMAX_DELAY);
        s_mosh_peer = peer;
        s_mosh_peer_valid = true;
        s_mosh_target_ip = target;
        s_mosh_target_port = port;
        xSemaphoreGive(s_mosh_lock);
        esp_err_t ue = c6_vpn_udp_send(target, port, packet + 6, payload_len);
        if (ue != ESP_OK) {
            ESP_LOGW(TAG, "mosh udp fwd to %u.%u.%u.%u:%u failed: %s",
                     (unsigned)(target >> 24) & 0xff, (unsigned)(target >> 16) & 0xff,
                     (unsigned)(target >> 8) & 0xff, (unsigned)target & 0xff,
                     (unsigned)port, esp_err_to_name(ue));
        }
    }
}

static bool send_all_fd(int fd, const void *data, size_t len)
{
    const char *p = data;
    while (len) {
        int n = send(fd, p, len, 0);
        if (n <= 0) return false;
        p += n;
        len -= (size_t)n;
    }
    return true;
}

// After the PPP client requests a tailnet TCP connection, MicroLink opens it
// through its WireGuard socket API. Bridge the byte stream to the deck's TCP
// socket so libssh on the S3 can use it as an ordinary connected fd.
typedef struct { int deck_fd; uint32_t ip; uint16_t port; } proxy_args_t;

static void proxy_tcp_task(void *arg)
{
    proxy_args_t *args = arg;
    int deck_fd = args->deck_fd;
    uint32_t ip = args->ip;
    uint16_t port = args->port;
    free(args);
    microlink_t *ml = c6_vpn_handle();
    if (!ml || !microlink_is_connected(ml)) {
        send_err(deck_fd, "vpn unavailable");
        goto done;
    }
    microlink_tcp_socket_t *tunnel = microlink_tcp_connect(ml, ip, port, 15000);
    if (!tunnel) {
        send_err(deck_fd, "tailnet connect failed");
        goto done;
    }
    int vpn_fd = microlink_tcp_detach_fd(tunnel);
    if (vpn_fd < 0) {
        send_err(deck_fd, "tailnet socket failed");
        goto done;
    }
    if (!send_all_fd(deck_fd, "{\"ok\":true}\n", 12)) {
        close(vpn_fd);
        goto done;
    }

    struct timeval no_timeout = {0};
    setsockopt(deck_fd, SOL_SOCKET, SO_RCVTIMEO, &no_timeout, sizeof(no_timeout));

    uint8_t buf[2048];
    for (;;) {
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(deck_fd, &readfds);
        FD_SET(vpn_fd, &readfds);
        int maxfd = deck_fd > vpn_fd ? deck_fd : vpn_fd;
        int ready = select(maxfd + 1, &readfds, NULL, NULL, NULL);
        if (ready <= 0) break;
        if (FD_ISSET(deck_fd, &readfds)) {
            int n = recv(deck_fd, buf, sizeof(buf), 0);
            if (n <= 0 || !send_all_fd(vpn_fd, buf, (size_t)n)) break;
        }
        if (FD_ISSET(vpn_fd, &readfds)) {
            int n = recv(vpn_fd, buf, sizeof(buf), 0);
            if (n <= 0 || !send_all_fd(deck_fd, buf, (size_t)n)) break;
        }
    }
    shutdown(vpn_fd, SHUT_RDWR);
    close(vpn_fd);
done:
    close(deck_fd);
    s_proxy_active = false;
    vTaskDelete(NULL);
}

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
    // Keep the response within the shared frame bound even with long UTF-8 or
    // escaped SSIDs. Drop weakest scan results from the tail until it fits.
    for (;;) {
        char *encoded = cJSON_PrintUnformatted(r);
        if (!encoded) break;
        size_t len = strlen(encoded);
        cJSON_free(encoded);
        if (len <= FRAME_MAX || cJSON_GetArraySize(nets) == 0) break;
        cJSON_DeleteItemFromArray(nets, cJSON_GetArraySize(nets) - 1);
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
    if (pass == NULL) {
        // No "pass" field: reconnect a network that is ALREADY saved, using its
        // stored credential (the deck reconnecting a known net it has no password
        // for). Never upsert here — that would overwrite the stored pass with "".
        c6_wifi_entry_t known[C6_WIFI_MAX];
        int kn = c6_wifi_list(known, C6_WIFI_MAX);
        bool is_known = false;
        for (int i = 0; i < kn; i++)
            if (strcmp(known[i].ssid, ssid->valuestring) == 0) { is_known = true; break; }
        if (!is_known) { send_err(fd, "unknown network"); return; }
        if (c6_wifi_connect(ssid->valuestring, NULL) != ESP_OK) {
            send_err(fd, "connect failed");
            return;
        }
        send_ok(fd);
        return;
    }
    const char *p = cJSON_IsString(pass) ? pass->valuestring : "";
    if (c6_wifi_connect(ssid->valuestring, p) != ESP_OK) {
        send_err(fd, "connect failed");
        return;
    }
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
    cJSON_AddBoolToObject(vpn, "enabled", c6_vpn_is_enabled());
    cJSON_AddBoolToObject(vpn, "has_key", c6_vpn_has_auth_key());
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

static void cmd_vpn_key(int fd, cJSON *req)
{
    cJSON *key = cJSON_GetObjectItem(req, "auth_key");
    if (!cJSON_IsString(key) || !key->valuestring[0]) {
        send_err(fd, "auth_key required");
    } else if (c6_vpn_set_auth_key(key->valuestring)) {
        send_ok(fd);
    } else {
        send_err(fd, "could not save auth_key");
    }
}

static void cmd_resolve(int fd, cJSON *req)
{
    cJSON *host = cJSON_GetObjectItem(req, "host");
    microlink_t *ml = c6_vpn_handle();
    if (!cJSON_IsString(host) || !host->valuestring[0] ||
        strlen(host->valuestring) >= 256 || !ml || !microlink_is_connected(ml)) {
        send_err(fd, "vpn unavailable or bad hostname");
        return;
    }
    uint32_t ip = microlink_resolve(ml, host->valuestring);
    if (!ip) {
        /* The peer table stores MagicDNS FQDNs ("pi5.tail4dbf63.ts.net"), but
         * users habitually store the mDNS name ("pi5.local") in the deck's SSH
         * form — the deck has no native WiFi stack (Task 4 moved the radio to
         * the C6), so mDNS is unresolvable there and the whole connection
         * fails. Retry with the ".local" suffix stripped: "pi5.local" ->
         * "pi5", which microlink_resolve's prefix match accepts. */
        char base[256];
        size_t hl = strlen(host->valuestring);
        if (hl > 6 && strcasecmp(host->valuestring + hl - 6, ".local") == 0) {
            memcpy(base, host->valuestring, hl - 6);
            base[hl - 6] = '\0';
            ip = microlink_resolve(ml, base);
            if (ip) ESP_LOGI(TAG, "resolve: %s -> %s (via .local fallback)",
                             host->valuestring, base);
        }
    }
    if (!ip) { send_err(fd, "tailnet name not found"); return; }
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    cJSON_AddNumberToObject(r, "ip", ip);
    send_json(fd, r);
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

static bool handle_line(int fd, char *line)
{
    cJSON *req = cJSON_Parse(line);
    if (!req) { send_err(fd, "bad json"); return false; }
    cJSON *cmd = cJSON_GetObjectItem(req, "cmd");
    if (!cJSON_IsString(cmd)) { send_err(fd, "no cmd"); cJSON_Delete(req); return false; }

    const char *c = cmd->valuestring;
    if      (strcmp(c, "scan") == 0)    cmd_scan(fd);
    else if (strcmp(c, "connect") == 0) cmd_connect(fd, req);
    else if (strcmp(c, "forget") == 0)  cmd_forget(fd, req);
    else if (strcmp(c, "list") == 0)    cmd_list(fd);
    else if (strcmp(c, "status") == 0)  cmd_status(fd);
    else if (strcmp(c, "vpn") == 0)     cmd_vpn(fd, req);
    else if (strcmp(c, "vpn_key") == 0) cmd_vpn_key(fd, req);
    else if (strcmp(c, "resolve") == 0) cmd_resolve(fd, req);
    else if (strcmp(c, "proxy") == 0) {
        cJSON *ip = cJSON_GetObjectItem(req, "ip");
        cJSON *port = cJSON_GetObjectItem(req, "port");
        uint32_t target_ip = cJSON_IsNumber(ip) && ip->valuedouble >= 0 &&
                             ip->valuedouble <= UINT32_MAX ? (uint32_t)ip->valuedouble : 0;
        if (!cJSON_IsNumber(ip) || !cJSON_IsNumber(port) || !target_ip ||
            (target_ip & 0xFFC00000u) != 0x64400000u ||
            ip->valuedouble != (double)target_ip ||
            ip->valuedouble < 0 || ip->valuedouble > UINT32_MAX ||
            port->valuedouble < 1 || port->valuedouble > UINT16_MAX) {
            send_err(fd, "bad proxy target");
            cJSON_Delete(req);
            return false;
        } else if (s_proxy_active) {
            send_err(fd, "proxy busy");
            cJSON_Delete(req);
            return false;
        } else {
            proxy_args_t *args = malloc(sizeof(*args));
            if (!args) {
                send_err(fd, "out of memory");
                cJSON_Delete(req);
                return false;
            }
            args->deck_fd = fd;
            args->ip = target_ip;
            args->port = (uint16_t)port->valuedouble;
            s_proxy_active = true;
            if (xTaskCreate(proxy_tcp_task, "c6_proxy", 6144, args, 5, NULL) != pdPASS) {
                s_proxy_active = false;
                free(args);
                send_err(fd, "proxy task failed");
                cJSON_Delete(req);
                return false;
            }
            cJSON_Delete(req);
            return true; // worker owns fd and bridges until either side closes
        }
    }
    else if (strcmp(c, "mode") == 0)    cmd_mode(fd, req);
    else                                send_err(fd, "unknown cmd");

    cJSON_Delete(req);
    return false;
}

// Read one client connection, dispatching each '\n'-terminated frame. A frame
// longer than FRAME_MAX is drained to the next '\n' and rejected, keeping the
// connection alive (Review Focus: malformed/oversized frame must not crash).
static bool client_loop(int fd)
{
    char buf[FRAME_MAX + 1];
    int len = 0;
    bool overflow = false;
    for (;;) {
        char ch;
        int r = recv(fd, &ch, 1, 0);
        if (r <= 0) return false;      // client closed or error
        if (ch == '\r') continue;
        if (ch == '\n') {
            if (overflow) { send_err(fd, "frame too long"); }
            else {
                buf[len] = '\0';
                if (handle_line(fd, buf)) return true;
            }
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
        bool transferred = client_loop(fd);
        if (!transferred) close(fd);
        if (transferred) ESP_LOGI(TAG, "proxy started");
        else ESP_LOGI(TAG, "client disconnected");
    }
}

void c6_control_start(esp_netif_t *eppp_netif)
{
    s_eppp_netif = eppp_netif;
    // Register the mosh UDP RX callback with the MicroLink UDP socket. Without
    // this the tailnet mosh-server's replies arrive in the UDP PCB but are
    // never handed to c6_control_mosh_udp_rx, so they never reach the deck:
    // the SSH bootstrap succeeds and the mosh session then stalls with
    // frames=0 connected=0.
    esp_err_t e = c6_vpn_udp_set_rx_callback(c6_control_mosh_udp_rx, NULL);
    if (e != ESP_OK) {
        // The tunnel may not be up yet; c6_vpn_udp_set_rx_callback stores the
        // callback and applies it when the socket is created, so a transient
        // failure here is retried by vpn_udp_get_locked() on the first send.
        ESP_LOGW(TAG, "mosh udp rx callback not attached yet: %s", esp_err_to_name(e));
    }
    xTaskCreate(listener_task, "c6_ctrl", 6144, NULL, 5, NULL);
    xTaskCreate(mosh_udp_task, "c6_mosh_udp", 4096, NULL, 5, NULL);
}
