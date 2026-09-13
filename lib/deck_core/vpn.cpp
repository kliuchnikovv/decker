// WireGuard VPN (single-peer tunnel to a public hub — see CLAUDE.md).
// (Relocated from src/main.cpp ~193-349.)
#include "deck_core_internal.h"
#include <WireGuard-ESP32.h>
#include <time.h>

// Compile-time fallbacks (optional, via build_flags -DWG_DEF_*). Empty by default
// so NVS values always win once provisioned.
#ifndef WG_DEF_PRIV
#define WG_DEF_PRIV ""
#endif
#ifndef WG_DEF_PUB
#define WG_DEF_PUB ""
#endif
#ifndef WG_DEF_EP
#define WG_DEF_EP ""
#endif
#ifndef WG_DEF_PORT
#define WG_DEF_PORT 51820
#endif
#ifndef WG_DEF_IP
#define WG_DEF_IP "10.13.13.3"
#endif

WgConf     wg_conf;
static WireGuard  wg;
bool       wg_up = false;

bool wg_configured()
{
  return wg_conf.priv.length() && wg_conf.pub.length() && wg_conf.endpoint.length();
}

void wg_load()
{
  Preferences prefs;
  prefs.begin("wg", true);
  wg_conf.enabled  = prefs.getBool("en", false);
  wg_conf.priv     = prefs.getString("priv", WG_DEF_PRIV);
  wg_conf.pub      = prefs.getString("pub",  WG_DEF_PUB);
  wg_conf.endpoint = prefs.getString("ep",   WG_DEF_EP);
  wg_conf.port     = prefs.getUShort("port", WG_DEF_PORT);
  wg_conf.local_ip = prefs.getString("ip",   WG_DEF_IP);
  prefs.end();
  if (wg_conf.local_ip.length() == 0) wg_conf.local_ip = WG_DEF_IP;
}

void wg_save()
{
  Preferences prefs;
  prefs.begin("wg", false);
  prefs.putBool("en", wg_conf.enabled);
  prefs.putString("priv", wg_conf.priv);
  prefs.putString("pub",  wg_conf.pub);
  prefs.putString("ep",   wg_conf.endpoint);
  prefs.putUShort("port", wg_conf.port);
  prefs.putString("ip",   wg_conf.local_ip);
  prefs.end();
}

void wg_teardown()
{
  if (wg_up || wg.is_initialized()) {
    wg.end();
    wg_up = false;
    Serial.println("[wg] down");
  }
}

// Idempotent: bring the tunnel up once WiFi and wall-clock are ready.
// Order matters — WG's handshake carries a tai64n timestamp, so we wait for NTP.
void wg_ensure()
{
  if (!wg_conf.enabled || !wg_configured())    { wg_teardown(); return; }
  if (WiFi.status() != WL_CONNECTED)           { wg_teardown(); return; }  // roaming → drop
  if (wg_up) return;
  if (time(nullptr) < 1577836800L) return;     // < 2020-01-01 → NTP not synced yet

  IPAddress local;
  if (!local.fromString(wg_conf.local_ip)) local.fromString(WG_DEF_IP);

  Serial.printf("[wg] begin -> %s:%u as %s\r\n",
                wg_conf.endpoint.c_str(), wg_conf.port, wg_conf.local_ip.c_str());
  wg_up = wg.begin(local,
                   wg_conf.priv.c_str(),
                   wg_conf.endpoint.c_str(),
                   wg_conf.pub.c_str(),
                   wg_conf.port);
  Serial.printf("[wg] begin %s\r\n", wg_up ? "ok" : "FAILED");
}

// --- USB-serial provisioning: "wg set priv=.. pub=.. ep=.. port=.. ip=.." etc ---
static void wg_apply_kv(const String &key, const String &val)
{
  if      (key == "priv") wg_conf.priv     = val;
  else if (key == "pub")  wg_conf.pub      = val;
  else if (key == "ep")   wg_conf.endpoint = val;
  else if (key == "port") wg_conf.port     = (uint16_t)val.toInt();
  else if (key == "ip")   wg_conf.local_ip = val;
}

static void wg_serial_exec(const String &line)
{
  if (!line.startsWith("wg")) return;
  String rest = line.substring(2); rest.trim();

  if (rest == "show") {
    Serial.printf("[wg] enabled=%d up=%d ep=%s:%u ip=%s priv=%s pub=%s\r\n",
      wg_conf.enabled, wg_up, wg_conf.endpoint.c_str(), wg_conf.port,
      wg_conf.local_ip.c_str(),
      wg_conf.priv.length() ? "(set)" : "(empty)",
      wg_conf.pub.length()  ? "(set)" : "(empty)");
    return;
  }
  if (rest == "on")    { wg_conf.enabled = true;  wg_save(); wg_ensure();   Serial.println("[wg] enabled"); return; }
  if (rest == "off")   { wg_conf.enabled = false; wg_save(); wg_teardown(); Serial.println("[wg] disabled"); return; }
  if (rest == "clear") { wg_conf = WgConf(); wg_save(); wg_teardown();      Serial.println("[wg] cleared"); return; }
  if (rest.startsWith("set")) {
    String kv = rest.substring(3); kv.trim();
    int start = 0;
    while (start < (int)kv.length()) {
      int sp = kv.indexOf(' ', start);
      String tok = (sp < 0) ? kv.substring(start) : kv.substring(start, sp);
      tok.trim();
      if (tok.length()) {
        int eq = tok.indexOf('=');       // split on FIRST '=' so base64 padding survives
        if (eq > 0) wg_apply_kv(tok.substring(0, eq), tok.substring(eq + 1));
      }
      if (sp < 0) break;
      start = sp + 1;
    }
    wg_save();
    Serial.println("[wg] saved (use 'wg on' to enable)");
    return;
  }
  Serial.println("[wg] cmds: set priv= pub= ep= port= ip= | on | off | show | clear");
}

void wg_serial_poll()
{
  static String line;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') { if (line.length()) { wg_serial_exec(line); line = ""; } continue; }
    line += c;
    if (line.length() > 400) line = "";   // overflow guard
  }
}
