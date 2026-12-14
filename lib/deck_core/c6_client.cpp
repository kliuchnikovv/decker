// Deck-side control-channel client. Connect-per-request TCP to the C6 eppp
// endpoint (friendly to the server's one-client-at-a-time model: each request
// opens, exchanges one \n-framed JSON line, and closes). cJSON (bundled with IDF)
// mirrors the C6 server's wire format.
#include "c6_client.h"
#include "net_link.h"

#include <string.h>
#include <fcntl.h>
#include <errno.h>
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "cJSON.h"
#include "esp_log.h"
#include "esp_timer.h"   // NOT Arduino.h: its IPAddress.h declares INADDR_NONE,
                         // which collides with lwip's INADDR_NONE macro in this TU.
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

void ts_sync_c6(void);

// Serializes every control RPC. The C6 control channel serves ONE client at a
// time (listen backlog 1); the background status task and the UI task both call
// c6_rpc, so without this lock two concurrent connects race the single-client
// server and wedge the deck's control client. Created in c6_status_poll() before
// the status task is spawned, so by the time a concurrent caller exists the lock
// does too; a NULL lock (pre-init, UI-only, no contention) simply skips locking.
static SemaphoreHandle_t s_rpc_lock = nullptr;

#define C6_CTRL_IP    "192.168.11.1"
#define C6_CTRL_PORT  7777
#define C6_FRAME_MAX  2048
#define C6_IO_TIMEOUT 3   // seconds for quick control requests

static const char *TAG = "c6_client";

// One request/response round trip. `req` is a JSON object string (no newline);
// `resp`/`resp_cap` receive the response line (NUL-terminated, newline stripped).
// Returns true if a full response line was read.
static bool c6_rpc(const char *req, char *resp, int resp_cap, int timeout_s)
{
  if (!net_link_up()) return false;

  if (s_rpc_lock) xSemaphoreTake(s_rpc_lock, portMAX_DELAY);

  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) { if (s_rpc_lock) xSemaphoreGive(s_rpc_lock); return false; }

  struct timeval tv = { timeout_s, 0 };
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  struct sockaddr_in a = {};
  a.sin_family      = AF_INET;
  a.sin_port        = htons(C6_CTRL_PORT);
  a.sin_addr.s_addr = inet_addr(C6_CTRL_IP);

  bool ok = false;
  int flags = fcntl(fd, F_GETFL, 0);
  bool nonblock = (flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0);
  int cr = connect(fd, (struct sockaddr *)&a, sizeof(a));
  bool connected = (cr == 0);
  if (!connected && nonblock && cr < 0 && errno == EINPROGRESS) {
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(fd, &wfds);
    struct timeval ctv = { 1, 500000 };   // 1.5 s over 5 MHz SPI
    if (select(fd + 1, nullptr, &wfds, nullptr, &ctv) > 0) {
      int so_err = 0;
      socklen_t slen = sizeof(so_err);
      if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) == 0 && so_err == 0) {
        connected = true;
      }
    }
  }
  if (nonblock) fcntl(fd, F_SETFL, flags);
  if (!connected) {
    ESP_LOGW("c6_client", "connect to %s:%d failed (cr=%d errno=%d)",
             C6_CTRL_IP, C6_CTRL_PORT, cr, errno);
  }
  if (connected) {
    // send request + newline framing
    size_t len = strlen(req);
    size_t off = 0;
    while (off < len) {
      int n = send(fd, req + off, len - off, 0);
      if (n <= 0) break;
      off += (size_t)n;
    }
    if (off == len && send(fd, "\n", 1, 0) == 1) {
      // Read the response in CHUNKS, not byte-by-byte: a 1-byte recv() loop
      // ACK-stalls over PPP-over-SPI (each byte can wait on a delayed ACK), so
      // a small ~150 B status reply could take >1 s and miss its timeout. One
      // \n-framed line per request; the server closes after it.
      int got = 0;
      while (got < resp_cap - 1) {
        int r = recv(fd, resp + got, resp_cap - 1 - got, 0);
        if (r <= 0) break;                 // timeout / closed
        int end = got + r;
        for (int i = got; i < end; i++) {
          if (resp[i] == '\n') { resp[i] = '\0'; ok = true; break; }
        }
        got = end;
        if (ok) break;
      }
      if (!ok) resp[got < resp_cap ? got : resp_cap - 1] = '\0';
      char *cr = strchr(resp, '\r');       // tolerate \r\n per protocol
      if (cr) *cr = '\0';
      // Reaching the cap without newline is a truncated/invalid frame.
    }
  }
  close(fd);
  if (s_rpc_lock) xSemaphoreGive(s_rpc_lock);
  return ok;
}

// Parse a response and return its top-level "ok" boolean (false if missing/parse
// error). On success, *root_out holds the parsed object (caller cJSON_Delete's);
// on false it is NULL.
static bool c6_parse_ok(const char *resp, cJSON **root_out)
{
  *root_out = nullptr;
  cJSON *root = cJSON_Parse(resp);
  if (!root) return false;
  cJSON *ok = cJSON_GetObjectItem(root, "ok");
  if (!cJSON_IsTrue(ok)) { cJSON_Delete(root); return false; }
  *root_out = root;
  return true;
}

// A command whose only meaningful result is the ok flag.
static bool c6_simple(const char *req, int timeout_s)
{
  char resp[C6_FRAME_MAX + 2];
  if (!c6_rpc(req, resp, sizeof(resp), timeout_s)) return false;
  cJSON *root = nullptr;
  if (!c6_parse_ok(resp, &root)) return false;
  cJSON_Delete(root);
  return true;
}

bool c6_scan(c6_net_t *out, int max, int *n)
{
  *n = 0;
  char resp[C6_FRAME_MAX + 2];
  if (!c6_rpc("{\"cmd\":\"scan\"}", resp, sizeof(resp), 25)) return false;
  cJSON *root = nullptr;
  if (!c6_parse_ok(resp, &root)) return false;

  cJSON *nets = cJSON_GetObjectItem(root, "nets");
  int count = 0;
  if (cJSON_IsArray(nets)) {
    cJSON *it = nullptr;
    cJSON_ArrayForEach(it, nets) {
      if (count >= max) break;
      cJSON *ssid = cJSON_GetObjectItem(it, "ssid");
      cJSON *rssi = cJSON_GetObjectItem(it, "rssi");
      cJSON *kn   = cJSON_GetObjectItem(it, "known");
      out[count].ssid[0] = '\0';
      if (cJSON_IsString(ssid)) strlcpy(out[count].ssid, ssid->valuestring, sizeof(out[count].ssid));
      out[count].rssi  = cJSON_IsNumber(rssi) ? (int)rssi->valuedouble : 0;
      out[count].known = cJSON_IsTrue(kn);
      count++;
    }
  }
  *n = count;
  cJSON_Delete(root);
  return true;
}

bool c6_connect(const char *ssid, const char *pass)
{
  if (!ssid || !ssid[0]) return false;
  cJSON *req = cJSON_CreateObject();
  cJSON_AddStringToObject(req, "cmd", "connect");
  cJSON_AddStringToObject(req, "ssid", ssid);
  if (pass) cJSON_AddStringToObject(req, "pass", pass);   // omitted => C6 keeps stored pass
  char *s = cJSON_PrintUnformatted(req);
  bool ok = s && c6_simple(s, C6_IO_TIMEOUT);
  if (s) cJSON_free(s);
  cJSON_Delete(req);
  return ok;
}

bool c6_forget(const char *ssid)
{
  if (!ssid || !ssid[0]) return false;
  cJSON *req = cJSON_CreateObject();
  cJSON_AddStringToObject(req, "cmd", "forget");
  cJSON_AddStringToObject(req, "ssid", ssid);
  char *s = cJSON_PrintUnformatted(req);
  bool ok = s && c6_simple(s, C6_IO_TIMEOUT);
  if (s) cJSON_free(s);
  cJSON_Delete(req);
  return ok;
}

int c6_known(char ssids[][33], int max)
{
  char resp[C6_FRAME_MAX + 2];
  if (!c6_rpc("{\"cmd\":\"list\"}", resp, sizeof(resp), C6_IO_TIMEOUT)) return -1;
  cJSON *root = nullptr;
  if (!c6_parse_ok(resp, &root)) return -1;

  cJSON *arr = cJSON_GetObjectItem(root, "known");
  int count = 0;
  if (cJSON_IsArray(arr)) {
    cJSON *it = nullptr;
    cJSON_ArrayForEach(it, arr) {
      if (count >= max) break;
      if (cJSON_IsString(it)) { strlcpy(ssids[count], it->valuestring, 33); count++; }
    }
  }
  cJSON_Delete(root);
  return count;
}

// Ask the C6 to switch role. The C6 persists the flag to its NVS and
// reboots into the new role ("mode=sniffer" -> it stops being an eppp
// server and starts streaming 802.15.4 frames as text over UART).
//
// Only reachable while the C6 is in GATEWAY role: the control channel rides
// on the PPP link, and there is no PPP link once the C6 is in sniffer role.
// So this is the one-way door — switching TO sniffer.
//
// The C6 acks BEFORE rebooting, so a true return means "the switch was
// accepted", not "the switch has happened": the C6 comes back a second
// later. The deck then waits for the C6's "# role=sniffer" line on the UART.
bool c6_set_mode(const char *mode)
{
  if (!mode) return false;
  char req[64];
  snprintf(req, sizeof(req), "{\"cmd\":\"mode\",\"mode\":\"%s\"}", mode);
  // The C6 reboots right after acking, so give it a moment to answer.
  return c6_simple(req, 4);
}

bool c6_status(c6_status_t *out)
{
  memset(out, 0, sizeof(*out));
  char resp[C6_FRAME_MAX + 2];
  // 3 s (not 1 s): over PPP-over-SPI a status reply can take >1 s to arrive;
  // a 1 s timeout dropped ~half the polls, freezing the cached WiFi/VPN state.
  if (!c6_rpc("{\"cmd\":\"status\"}", resp, sizeof(resp), C6_IO_TIMEOUT)) return false;
  cJSON *root = nullptr;
  if (!c6_parse_ok(resp, &root)) return false;

  cJSON *wifi = cJSON_GetObjectItem(root, "wifi");
  if (cJSON_IsObject(wifi)) {
    cJSON *up   = cJSON_GetObjectItem(wifi, "up");
    cJSON *ssid = cJSON_GetObjectItem(wifi, "ssid");
    cJSON *rssi = cJSON_GetObjectItem(wifi, "rssi");
    cJSON *ip   = cJSON_GetObjectItem(wifi, "ip");
    out->wifi_up = cJSON_IsTrue(up);
    if (cJSON_IsString(ssid)) strlcpy(out->ssid, ssid->valuestring, sizeof(out->ssid));
    out->rssi = cJSON_IsNumber(rssi) ? (int)rssi->valuedouble : 0;
    if (cJSON_IsString(ip)) strlcpy(out->ip, ip->valuestring, sizeof(out->ip));
  }
  cJSON *vpn = cJSON_GetObjectItem(root, "vpn");
  if (cJSON_IsObject(vpn)) {
    out->vpn_enabled = cJSON_IsTrue(cJSON_GetObjectItem(vpn, "enabled"));
    out->vpn_has_key = cJSON_IsTrue(cJSON_GetObjectItem(vpn, "has_key"));
    cJSON *st = cJSON_GetObjectItem(vpn, "state");
    cJSON *vi = cJSON_GetObjectItem(vpn, "vpn_ip");
    if (cJSON_IsString(st)) strlcpy(out->vpn_state, st->valuestring, sizeof(out->vpn_state));
    if (cJSON_IsString(vi)) strlcpy(out->vpn_ip, vi->valuestring, sizeof(out->vpn_ip));
  }
  cJSON_Delete(root);
  return true;
}

bool c6_vpn_enable(bool on)
{
  return c6_simple(on ? "{\"cmd\":\"vpn\",\"enable\":true}"
                      : "{\"cmd\":\"vpn\",\"enable\":false}", C6_IO_TIMEOUT);
}

bool c6_vpn_set_auth_key(const char *auth_key)
{
  if (!auth_key || !auth_key[0]) return false;
  cJSON *req = cJSON_CreateObject();
  cJSON_AddStringToObject(req, "cmd", "vpn_key");
  cJSON_AddStringToObject(req, "auth_key", auth_key);
  char *s = cJSON_PrintUnformatted(req);
  bool ok = s && c6_simple(s, C6_IO_TIMEOUT);
  if (s) cJSON_free(s);
  cJSON_Delete(req);
  return ok;
}

bool c6_resolve_tailnet(const char *hostname, uint32_t *ip_host_order)
{
  if (!hostname || !hostname[0] || !ip_host_order || strlen(hostname) >= 256) return false;
  cJSON *req = cJSON_CreateObject();
  cJSON_AddStringToObject(req, "cmd", "resolve");
  cJSON_AddStringToObject(req, "host", hostname);
  char *s = cJSON_PrintUnformatted(req);
  char resp[C6_FRAME_MAX + 2];
  bool received = s && c6_rpc(s, resp, sizeof(resp), C6_IO_TIMEOUT);
  if (s) cJSON_free(s);
  cJSON_Delete(req);
  if (!received) return false;
  cJSON *root = nullptr;
  if (!c6_parse_ok(resp, &root)) return false;
  cJSON *ip = cJSON_GetObjectItem(root, "ip");
  bool ok = cJSON_IsNumber(ip) && ip->valuedouble >= 1 &&
            ip->valuedouble <= UINT32_MAX && ip->valuedouble == (double)(uint32_t)ip->valuedouble;
  if (ok) *ip_host_order = (uint32_t)ip->valuedouble;
  cJSON_Delete(root);
  return ok;
}

// ---- cached status ----
static c6_status_t s_cache;              // starts all-zero: wifi_up=false
static volatile bool s_poll_started;

static void c6_status_task(void *)
{
  for (;;) {
    if (net_link_up()) {
      c6_status_t tmp;
      if (c6_status(&tmp)) {
        s_cache = tmp;                     // leave last good state on transient errors
        ts_sync_c6();                      // retry key provisioning when PPP comes back
      }
    }
    vTaskDelay(pdMS_TO_TICKS(3000));
  }
}

void c6_status_poll(void)
{
  if (s_poll_started) return;
  // Create the RPC lock BEFORE spawning the status task, so the lock always
  // exists by the time a second (task) caller can contend with the UI.
  if (!s_rpc_lock) s_rpc_lock = xSemaphoreCreateMutex();
  s_poll_started = true;
  if (xTaskCreate(c6_status_task, "c6_status", 6144, nullptr, 2, nullptr) != pdPASS)
    s_poll_started = false;
}

const c6_status_t *c6_status_cached(void) { return &s_cache; }
