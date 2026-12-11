// Tailscale glue — Task 4 (Phase 3): the MicroLink tailnet client now runs on the
// C6 gateway, not the S3. The S3 keeps only the on-device config (auth key/device
// name in NVS "ts") + its USB-serial provisioning, so a key can still be entered
// here and handed to the C6 over the control channel (Task 5). The SSH->tailnet
// TCP sessions are opened through the C6 control-channel proxy; tailnet Mosh
// UDP uses the C6 MicroLink UDP API through the link-local UDP endpoint. The
// deck retains only the UI/configuration and PPP link.
#include "deck_core_internal.h"
#include <time.h>
#include <errno.h>
#include <esp_heap_caps.h>
#include <lwip/sockets.h>
#include <stdio.h>
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

bool     ts_up = false;
uint32_t ts_vpn_ip = 0;

static bool   ts_enabled = false;
static String ts_authkey;
static String ts_devname;
static uint32_t ts_c6_key_crc;
static bool ts_c6_key_synced;
static SemaphoreHandle_t ts_key_sync_mtx;
bool ts_key_sync_pending;

static uint32_t ts_authkey_crc()
{
  return ts_authkey.length()
      ? esp_rom_crc32_le(0, (const uint8_t *)ts_authkey.c_str(), ts_authkey.length())
      : 0;
}

static void ts_mark_c6_key_synced()
{
  ts_c6_key_crc = ts_authkey_crc();
  ts_c6_key_synced = true;
  ts_key_sync_pending = false;
  ts_cfg_save();
}

void ts_cfg_load()
{
  if (!ts_key_sync_mtx) ts_key_sync_mtx = xSemaphoreCreateMutex();
  Preferences prefs;
  prefs.begin("ts", true);
  ts_enabled = prefs.getBool("en", false);
  ts_authkey = prefs.getString("authkey", "");
  ts_devname = prefs.getString("name", "");
  ts_c6_key_crc = prefs.getUInt("c6crc", 0);
  ts_c6_key_synced = prefs.getBool("c6sync", false);
  prefs.end();
  ts_key_sync_pending = ts_authkey.length() &&
      (!ts_c6_key_synced || ts_c6_key_crc != ts_authkey_crc());
}
void ts_cfg_save()
{
  Preferences prefs;
  prefs.begin("ts", false);
  prefs.putBool("en", ts_enabled);
  prefs.putString("authkey", ts_authkey);
  prefs.putString("name", ts_devname);
  prefs.putUInt("c6crc", ts_c6_key_crc);
  prefs.putBool("c6sync", ts_c6_key_synced);
  prefs.end();
}

static bool ts_configured() { return ts_authkey.length() > 0; }

// Task 4: no local MicroLink to bring up/tear down anymore (it's on the C6).
// Kept as no-ops so the call sites (core_main boot, settings toggle) stay simple;
// Task 5 replaces them with control-channel calls to the C6.
void ts_ensure()   {}
void ts_teardown() { ts_up = false; ts_vpn_ip = 0; }

// app-ssh legacy handle/resolve: no local tailnet instance on the S3.
struct microlink_s *ts_handle()           { return nullptr; }
uint32_t            ts_resolve(const char *) { return 0; }

namespace deck {
  bool vpn_is_up() {
    const c6_status_t *st = c6_status_cached();
    return net_link_up() && strcmp(st->vpn_state, "connected") == 0;
  }
  bool vpn_is_tailnet_ip(uint32_t ip) { return (ip & 0xFFC00000u) == 0x64400000u; } // 100.64.0.0/10
  bool vpn_resolve_tailnet(const char *hostname, uint32_t *ip_host_order) {
    return vpn_is_up() && c6_resolve_tailnet(hostname, ip_host_order) &&
           vpn_is_tailnet_ip(*ip_host_order);
  }
  int vpn_tcp_connect(uint32_t ip, uint16_t port, uint32_t timeout_ms) {
    if (!vpn_is_up() || !vpn_is_tailnet_ip(ip) || port == 0) return -1;

    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return -1;
    uint32_t wait_ms = timeout_ms ? timeout_ms : 20000;
    struct timeval tv = { (long)(wait_ms / 1000), (long)((wait_ms % 1000) * 1000) };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in gateway = {};
    gateway.sin_family = AF_INET;
    gateway.sin_port = htons(7777);
    gateway.sin_addr.s_addr = inet_addr("192.168.11.1");
    if (connect(fd, (struct sockaddr *)&gateway, sizeof(gateway)) != 0) {
      close(fd);
      return -1;
    }

    char request[96];
    int len = snprintf(request, sizeof(request), "{\"cmd\":\"proxy\",\"ip\":%u,\"port\":%u}\n",
                       (unsigned)ip, (unsigned)port);
    int sent = 0;
    while (sent < len) {
      int n = send(fd, request + sent, len - sent, 0);
      if (n <= 0) { close(fd); return -1; }
      sent += n;
    }

    char response[96];
    size_t got = 0;
    while (got < sizeof(response) - 1) {
      char ch;
      int n = recv(fd, &ch, 1, 0);
      if (n <= 0) { close(fd); return -1; }
      if (ch == '\n') break;
      if (ch != '\r') response[got++] = ch;
    }
    response[got] = '\0';
    if (strcmp(response, "{\"ok\":true}") != 0) {
      close(fd);
      return -1;
    }
    struct timeval no_timeout = {};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &no_timeout, sizeof(no_timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &no_timeout, sizeof(no_timeout));
    // The fd now carries a raw proxied TCP stream and is handed to libssh or the
    // mosh SSH bootstrap, which owns and closes it.
    return fd;
  }
  // No local DERP TLS handshake to serialize against anymore -> no-op. app-ssh
  // still passes these to the session; they must remain callable.
  void crypto_handshake_lock()   {}
  void crypto_handshake_unlock() {}
}

// For the Settings screen (values are S3-local config; live status arrives via
// the C6 control channel in Task 5).
bool ts_is_enabled()    { return net_link_up() ? c6_status_cached()->vpn_enabled : ts_enabled; }
bool ts_is_configured() {
  return net_link_up() ? c6_status_cached()->vpn_has_key : ts_configured();
}
int  ts_peer_count()    { return 0; }
void ts_set_enabled(bool on)
{
  ts_enabled = on;
  ts_cfg_save();
  c6_vpn_enable(on);
}
bool ts_set_authkey(const char *k)   // from the on-device Settings entry
{
  if (!ts_key_sync_mtx || xSemaphoreTake(ts_key_sync_mtx, pdMS_TO_TICKS(10000)) != pdTRUE)
    return false;
  ts_authkey = k ? k : "";
  ts_key_sync_pending = ts_authkey.length() &&
      (!ts_c6_key_synced || ts_c6_key_crc != ts_authkey_crc());
  ts_cfg_save();
  bool sent = ts_authkey.length() && c6_vpn_set_auth_key(ts_authkey.c_str());
  if (sent) ts_mark_c6_key_synced();
  else ts_key_sync_pending = ts_authkey.length() > 0;
  xSemaphoreGive(ts_key_sync_mtx);
  return sent;
}

void ts_sync_c6()
{
  if (!ts_key_sync_mtx || xSemaphoreTake(ts_key_sync_mtx, 0) != pdTRUE) return;
  if (!ts_authkey.length() || (!ts_key_sync_pending && c6_status_cached()->vpn_has_key)) {
    xSemaphoreGive(ts_key_sync_mtx);
    return;
  }
  if (c6_vpn_set_auth_key(ts_authkey.c_str())) ts_mark_c6_key_synced();
  xSemaphoreGive(ts_key_sync_mtx);
}

// --- USB-serial provisioning: "ts set authkey=.. name=.." | on | off | show | clear ---
static void ts_apply_kv(const String &k, const String &v)
{
  if      (k == "authkey") ts_authkey = v;
  else if (k == "name")    ts_devname = v;
}
static void ts_serial_exec(const String &line)
{
  if (!line.startsWith("ts")) return;
  String rest = line.substring(2); rest.trim();

  if (rest == "show") {
    // The tunnel lives on the C6, so report the live state from the C6's cached
    // status instead of the legacy S3-side ts_up flag (always false).
    const c6_status_t *cs = c6_status_cached();
    Serial.printf("[ts] enabled=%d up=%d state=%s authkey=%s name=%s (tailnet client runs on C6)\r\n",
      ts_is_enabled(), (int)deck::vpn_is_up(),
      cs->vpn_state[0] ? cs->vpn_state : "unknown",
      ts_authkey.length() ? "(set)" : "(empty)",
      ts_devname.length() ? ts_devname.c_str() : "(auto)");
    Serial.printf("[ts] heap free=%u internal=%u largest_internal=%u\r\n",
      (unsigned)esp_get_free_heap_size(),
      (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    return;
  }
  if (rest == "on")    { ts_set_enabled(true);  Serial.println("[ts] enabled");  return; }
  if (rest == "off")   { ts_set_enabled(false); Serial.println("[ts] disabled"); return; }
  // Diagnostic: resolve a tailnet name through the C6's peer table. This is
  // the exact path app-ssh uses, so a failure here reproduces "resolve:" there.
  if (rest.startsWith("resolve")) {
    String host = rest.substring(8); host.trim();
    if (!host.length()) { Serial.println("[ts] usage: ts resolve <host>"); return; }
    Serial.printf("[ts] link_up=%d vpn_up=%d\r\n",
                  (int)net_link_up(), (int)deck::vpn_is_up());
    uint32_t ip = 0;
    bool ok = deck::vpn_resolve_tailnet(host.c_str(), &ip);
    if (ok) {
      char ipbuf[16];
      snprintf(ipbuf, sizeof(ipbuf), "%u.%u.%u.%u",
               (unsigned)(ip >> 24) & 0xff, (unsigned)(ip >> 16) & 0xff,
               (unsigned)(ip >> 8) & 0xff, (unsigned)ip & 0xff);
      Serial.printf("[ts] resolve %s -> %s\r\n", host.c_str(), ipbuf);
    } else {
      Serial.printf("[ts] resolve %s -> FAIL\r\n", host.c_str());
    }
    return;
  }
  if (rest.startsWith("proxy")) {
    // Diagnostic: open the tailnet TCP tunnel to <host>:<port> through the C6
    // and report whether the proxy handshake completed. Prints the first bytes
    // the peer sent, so an SSH banner proves the whole path works.
    String args = rest.substring(5); args.trim();
    int sp = args.indexOf(' ');
    String host = (sp < 0) ? args : args.substring(0, sp);
    String portStr = (sp < 0) ? "" : args.substring(sp + 1);
    portStr.trim();
    uint16_t port = portStr.length() ? (uint16_t)portStr.toInt() : 22;
    host.trim();
    if (!host.length()) { Serial.println("[ts] usage: ts proxy <host> [port]"); return; }
    uint32_t ip = 0;
    if (!deck::vpn_resolve_tailnet(host.c_str(), &ip)) {
      Serial.printf("[ts] proxy: resolve %s FAILED\r\n", host.c_str());
      return;
    }
    uint32_t t0 = millis();
    int fd = deck::vpn_tcp_connect(ip, port, 15000);
    Serial.printf("[ts] proxy: connect %s:%u fd=%d (%lums)\r\n",
                  host.c_str(), (unsigned)port, fd, (unsigned long)(millis() - t0));
    if (fd < 0) return;
    // Read a little: an SSH server greets with "SSH-2.0-...".
    uint8_t buf[64];
    int n = recv(fd, buf, sizeof(buf) - 1, 0);
    if (n > 0) {
      buf[n] = 0;
      Serial.printf("[ts] proxy: peer said: %s\r\n", (const char *)buf);
    } else {
      Serial.printf("[ts] proxy: no banner (n=%d errno=%d)\r\n", n, errno);
    }
    close(fd);
    return;
  }
  if (rest == "clear") { ts_authkey = ""; ts_devname = ""; ts_enabled = false; ts_cfg_save();
                         Serial.println("[ts] cleared"); return; }
  if (rest.startsWith("set")) {
    String kv = rest.substring(3); kv.trim();
    int start = 0;
    while (start < (int)kv.length()) {
      int sp = kv.indexOf(' ', start);
      String tok = (sp < 0) ? kv.substring(start) : kv.substring(start, sp);
      tok.trim();
      if (tok.length()) {
        int eq = tok.indexOf('=');            // split on FIRST '=' so base64 survives
        if (eq > 0) ts_apply_kv(tok.substring(0, eq), tok.substring(eq + 1));
      }
      if (sp < 0) break;
      start = sp + 1;
    }
    ts_cfg_save();
    if (ts_authkey.length()) ts_set_authkey(ts_authkey.c_str());
    Serial.println("[ts] saved (use 'ts on' to enable)");
    return;
  }
  Serial.println("[ts] cmds: set authkey= name= | on | off | show | clear");
}

// The USB-serial line reader lives in core_main.cpp (serial_poll): it owns the
// single Serial reader and dispatches each complete line to every consumer, so
// two REPLs can't race for the same bytes. `ts_serial_exec` is exported for it.
void ts_serial_exec_line(const String &line) { ts_serial_exec(line); }

