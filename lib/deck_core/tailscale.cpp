// Tailscale client via MicroLink — replaces the raw-WireGuard vpn.cpp.
// Joins the user's tailnet (ts2021 + DERP + STUN/DISCO); no VPS needed, punches
// through double-CGNAT (home LTE + phone hotspot). Auth key + device name live in
// NVS namespace "ts"; provision over USB-serial with "ts set authkey=..".
#include "deck_core_internal.h"
#include "microlink.h"
#include <time.h>
#include <esp_heap_caps.h>

bool     ts_up = false;     // connected to the tailnet
uint32_t ts_vpn_ip = 0;     // our 100.x address, host byte order

static microlink_t *ts_ml = nullptr;
static bool   ts_enabled = false;
static bool   ts_started = false;
static String ts_authkey;
static String ts_devname;

void ts_cfg_load()
{
  Preferences prefs;
  prefs.begin("ts", true);
  ts_enabled = prefs.getBool("en", false);
  ts_authkey = prefs.getString("authkey", "");
  ts_devname = prefs.getString("name", "");
  prefs.end();
}
void ts_cfg_save()
{
  Preferences prefs;
  prefs.begin("ts", false);
  prefs.putBool("en", ts_enabled);
  prefs.putString("authkey", ts_authkey);
  prefs.putString("name", ts_devname);
  prefs.end();
}

static bool ts_configured() { return ts_authkey.length() > 0; }

static void ts_state_cb(microlink_t *ml, microlink_state_t st, void *)
{
  ts_up = (st == ML_STATE_CONNECTED);
  ts_vpn_ip = ts_up ? microlink_get_vpn_ip(ml) : 0;
}

void ts_teardown()
{
  if (ts_ml) { microlink_stop(ts_ml); microlink_destroy(ts_ml); ts_ml = nullptr; }
  ts_started = false; ts_up = false; ts_vpn_ip = 0;
}

// Idempotent: bring MicroLink up once WiFi + wall clock are ready (TLS to the
// control plane / DERP needs a valid time).
void ts_ensure()
{
  if (!ts_enabled || !ts_configured())  return;
  if (WiFi.status() != WL_CONNECTED)    return;
  if (time(nullptr) < 1577836800L)      return;   // NTP not synced yet
  if (ts_started)                       return;

  microlink_config_t cfg = {};
  cfg.auth_key     = ts_authkey.c_str();
  cfg.device_name  = ts_devname.length() ? ts_devname.c_str()
                                         : microlink_default_device_name();
  // DERP off: its mbedTLS/TLS handshake allocates from internal DRAM (mbedTLS is
  // config-locked to internal in this Arduino SDK), and with BLE up at boot that
  // allocation fails ("esp-sha: Failed to allocate buf memory"), starving the
  // whole VPN control plane. LAN/direct peers don't need DERP; cross-region DERP
  // relay isn't implemented yet anyway, so this drops nothing that works today.
  // TODO: bring DERP up lazily (on-demand, when a peer has no direct path).
  // DERP on: relays the WG handshake to peers with no direct path. Its TLS
  // handshake is serialized against the mosh SSH handshake (deck::crypto_*),
  // and it connects to the target peer's home region (region-aware), so it
  // coexists with BLE and mosh without the earlier esp-sha OOM.
  cfg.enable_derp  = true;
  cfg.enable_stun  = true;
  cfg.enable_disco = true;
  cfg.max_peers    = 16;

  ts_ml = microlink_init(&cfg);          // config is copied internally
  if (!ts_ml) { Serial.println("[ts] init failed"); return; }
  microlink_set_state_callback(ts_ml, ts_state_cb, nullptr);
  if (microlink_start(ts_ml) == ESP_OK) { ts_started = true; Serial.println("[ts] started"); }
  else                                  { ts_teardown(); }
}

// For app-ssh (Etap 3): resolve a tailnet name/IP and reach the handle.
microlink_t *ts_handle()                  { return ts_ml; }
uint32_t     ts_resolve(const char *host) { return ts_ml ? microlink_resolve(ts_ml, host) : 0; }

// Public deck API: open a tunnel-routed TCP socket to a tailnet peer. This is
// the piece that makes SSH-over-Tailscale actually work: microlink_tcp_connect
// triggers the WG handshake + DISCO/DERP path to the peer and waits for the
// tunnel before connecting, which a cold libssh ssh_connect() never does (its
// SYN would leave before any WG session to the Mac exists → 12s timeout). We
// hand the connected fd to libssh via SSH_OPTIONS_FD; libssh owns/closes it.
namespace deck {
  bool vpn_is_up() { return ts_up; }
  bool vpn_is_tailnet_ip(uint32_t ip) { return (ip & 0xFFC00000u) == 0x64400000u; } // 100.64.0.0/10
  int  vpn_tcp_connect(uint32_t ip, uint16_t port, uint32_t timeout_ms) {
    if (!ts_ml || !ts_up) return -1;
    microlink_tcp_socket_t *s = microlink_tcp_connect(ts_ml, ip, port, timeout_ms);
    if (!s) return -1;
    return microlink_tcp_detach_fd(s);   // frees wrapper, keeps fd open
  }
  void crypto_handshake_lock()   { microlink_crypto_handshake_lock(); }
  void crypto_handshake_unlock() { microlink_crypto_handshake_unlock(); }
}

// For the Settings screen.
bool ts_is_enabled()    { return ts_enabled; }
bool ts_is_configured() { return ts_configured(); }
int  ts_peer_count()    { return ts_ml ? microlink_get_peer_count(ts_ml) : 0; }
void ts_set_enabled(bool on)
{
  ts_enabled = on;
  ts_cfg_save();
  if (on) ts_ensure();
  else    ts_teardown();
}
void ts_set_authkey(const char *k)   // from the on-device Settings entry
{
  ts_authkey = k ? k : "";
  ts_cfg_save();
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
    char ip[16] = "-"; if (ts_vpn_ip) microlink_ip_to_str(ts_vpn_ip, ip);
    Serial.printf("[ts] enabled=%d up=%d ip=%s authkey=%s name=%s\r\n",
      ts_enabled, ts_up, ip,
      ts_authkey.length() ? "(set)" : "(empty)",
      ts_devname.length() ? ts_devname.c_str() : "(auto)");
    Serial.printf("[ts] heap free=%u internal=%u largest_internal=%u (ssh task needs ~52k)\r\n",
      (unsigned)esp_get_free_heap_size(),
      (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    return;
  }
  if (rest == "on")    { ts_enabled = true;  ts_cfg_save(); ts_ensure();   Serial.println("[ts] enabled");  return; }
  if (rest == "off")   { ts_enabled = false; ts_cfg_save(); ts_teardown(); Serial.println("[ts] disabled"); return; }
  if (rest == "clear") { ts_authkey = ""; ts_devname = ""; ts_enabled = false; ts_cfg_save(); ts_teardown();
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
    Serial.println("[ts] saved (use 'ts on' to enable)");
    return;
  }
  Serial.println("[ts] cmds: set authkey= name= | on | off | show | clear");
}

void ts_serial_poll()
{
  static String line;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') { if (line.length()) { ts_serial_exec(line); wifi_serial_exec(line); line = ""; } continue; }
    line += c;
    if (line.length() > 400) line = "";
  }
}
