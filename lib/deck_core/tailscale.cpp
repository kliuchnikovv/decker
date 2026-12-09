// Tailscale glue — Task 4 (Phase 3): the MicroLink tailnet client now runs on the
// C6 gateway, not the S3. The S3 keeps only the on-device config (auth key/device
// name in NVS "ts") + its USB-serial provisioning, so a key can still be entered
// here and handed to the C6 over the control channel (Task 5). The SSH->tailnet
// data path (vpn_tcp_connect) is DEFERRED to Task 6, where it is re-wired to run
// over the eppp link to the C6's tunnel; until then it reports "down" and the
// crypto-handshake lock is a no-op (there is no local DERP TLS to serialize
// against anymore). app-ssh falls back to a direct connect() for non-tailnet
// hosts, which reach the LAN/internet through the eppp default route.
#include "deck_core_internal.h"
#include <time.h>
#include <esp_heap_caps.h>

bool     ts_up = false;     // tailnet connectivity (S3-local view; always false now)
uint32_t ts_vpn_ip = 0;     // our 100.x address — unknown to the S3 until Task 5

static bool   ts_enabled = false;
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

// Task 4: no local MicroLink to bring up/tear down anymore (it's on the C6).
// Kept as no-ops so the call sites (core_main boot, settings toggle) stay simple;
// Task 5 replaces them with control-channel calls to the C6.
void ts_ensure()   {}
void ts_teardown() { ts_up = false; ts_vpn_ip = 0; }

// app-ssh handle/resolve: no local tailnet instance on the S3 now.
struct microlink_s *ts_handle()           { return nullptr; }
uint32_t            ts_resolve(const char *) { return 0; }

namespace deck {
  // Data path: DEFERRED to Task 6 (SSH->tailnet over the eppp link to the C6).
  bool vpn_is_up() { return ts_up; }   // false until Task 6 + C6 status wire-up
  bool vpn_is_tailnet_ip(uint32_t ip) { return (ip & 0xFFC00000u) == 0x64400000u; } // 100.64.0.0/10
  int  vpn_tcp_connect(uint32_t /*ip*/, uint16_t /*port*/, uint32_t /*timeout_ms*/) {
    return -1;   // Task 6: open via the C6 tunnel over eppp
  }
  // No local DERP TLS handshake to serialize against anymore -> no-op. app-ssh
  // still passes these to the session; they must remain callable.
  void crypto_handshake_lock()   {}
  void crypto_handshake_unlock() {}
}

// For the Settings screen (values are S3-local config; live status arrives via
// the C6 control channel in Task 5).
bool ts_is_enabled()    { return ts_enabled; }
bool ts_is_configured() { return ts_configured(); }
int  ts_peer_count()    { return 0; }
void ts_set_enabled(bool on)
{
  ts_enabled = on;
  ts_cfg_save();   // Task 5: also push the toggle to the C6 over the control channel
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
    Serial.printf("[ts] enabled=%d up=%d authkey=%s name=%s (tailnet client runs on C6)\r\n",
      ts_enabled, ts_up,
      ts_authkey.length() ? "(set)" : "(empty)",
      ts_devname.length() ? ts_devname.c_str() : "(auto)");
    Serial.printf("[ts] heap free=%u internal=%u largest_internal=%u\r\n",
      (unsigned)esp_get_free_heap_size(),
      (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    return;
  }
  if (rest == "on")    { ts_enabled = true;  ts_cfg_save(); Serial.println("[ts] enabled");  return; }
  if (rest == "off")   { ts_enabled = false; ts_cfg_save(); Serial.println("[ts] disabled"); return; }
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
