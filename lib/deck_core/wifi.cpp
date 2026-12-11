// Known-WiFi-network NVS list + WiFiMulti glue. (Relocated from src/main.cpp ~75-191.)
#include "deck_core_internal.h"

WifiEntry known[WIFI_MAX_KNOWN];
int known_count = 0;
WiFiMulti wifi_multi;
bool wifi_multi_dirty = true;

void wifi_persist()
{
  Preferences prefs;
  prefs.begin("wifi", false);
  prefs.putUChar("n", (uint8_t)known_count);
  for (int i = 0; i < known_count; i++) {
    char sk[4], pk[4];
    snprintf(sk, sizeof(sk), "s%d", i);
    snprintf(pk, sizeof(pk), "p%d", i);
    prefs.putString(sk, known[i].ssid);
    prefs.putString(pk, known[i].pass);
  }
  // erase leftovers past the new count so we don't inherit ghosts on shrink
  for (int i = known_count; i < WIFI_MAX_KNOWN; i++) {
    char sk[4], pk[4];
    snprintf(sk, sizeof(sk), "s%d", i);
    snprintf(pk, sizeof(pk), "p%d", i);
    prefs.remove(sk); prefs.remove(pk);
  }
  prefs.end();
  wifi_multi_dirty = true;
}
void wifi_load_all()
{
  Preferences prefs;
  prefs.begin("wifi", true);
  known_count = prefs.getUChar("n", 0);
  if (known_count > WIFI_MAX_KNOWN) known_count = WIFI_MAX_KNOWN;
  for (int i = 0; i < known_count; i++) {
    char sk[4], pk[4];
    snprintf(sk, sizeof(sk), "s%d", i);
    snprintf(pk, sizeof(pk), "p%d", i);
    known[i].ssid = prefs.getString(sk, "");
    known[i].pass = prefs.getString(pk, "");
  }
  prefs.end();
  wifi_multi_dirty = true;
}
void wifi_add_or_update(const String &ssid, const String &pass)
{
  // update existing
  for (int i = 0; i < known_count; i++) {
    if (known[i].ssid == ssid) { known[i].pass = pass; wifi_persist(); return; }
  }
  // add — evict oldest (index 0) if full, move newest to end (recency = end)
  if (known_count == WIFI_MAX_KNOWN) {
    for (int i = 1; i < WIFI_MAX_KNOWN; i++) known[i - 1] = known[i];
    known_count = WIFI_MAX_KNOWN - 1;
  }
  known[known_count++] = { ssid, pass };
  wifi_persist();
}
void wifi_remove(int index)
{
  if (index < 0 || index >= known_count) return;
  for (int i = index + 1; i < known_count; i++) known[i - 1] = known[i];
  known_count--;
  wifi_persist();
}
int wifi_known_index(const String &ssid)
{
  for (int i = 0; i < known_count; i++) if (known[i].ssid == ssid) return i;
  return -1;
}

void wifi_rebuild_multi()
{
  // WiFiMulti has no clear() — reconstruct in place.
  wifi_multi = WiFiMulti();
  for (int i = 0; i < known_count; i++) {
    wifi_multi.addAP(known[i].ssid.c_str(), known[i].pass.c_str());
  }
  wifi_multi_dirty = false;
}

// --- USB-serial provisioning: "wifi set ssid=.. pass=.." | list | show | clear
// Mirrors ts_serial_exec so a freshly-erased deck can be reconfigured from the
// Mac instead of typing on the CardKB. pass= runs to end-of-line (passwords may
// contain spaces/'='), so it MUST come last; ssid= ends at " pass=" when present.
void wifi_serial_exec(const String &line)
{
  if (!line.startsWith("wifi")) return;
  String rest = line.substring(4); rest.trim();

  if (rest == "list") {
    Serial.printf("[wifi] %d known:\r\n", known_count);
    for (int i = 0; i < known_count; i++)
      Serial.printf("[wifi]  %d: %s\r\n", i, known[i].ssid.c_str());
    return;
  }
  if (rest == "show") {
    Serial.printf("[wifi] connected=%d ssid=%s rssi=%d ip=%s\r\n",
      WiFi.status() == WL_CONNECTED, WiFi.SSID().c_str(), (int)WiFi.RSSI(),
      WiFi.localIP().toString().c_str());
    return;
  }
  if (rest == "clear") {
    known_count = 0; wifi_persist(); wifi_rebuild_multi();
    Serial.println("[wifi] cleared"); return;
  }
  if (rest.startsWith("set")) {
    String kv = rest.substring(3); kv.trim();
    int si = kv.indexOf("ssid=");
    int pi = kv.indexOf("pass=");
    if (si < 0 || pi < 0) { Serial.println("[wifi] need ssid= and pass="); return; }
    // ssid runs from after "ssid=" up to " pass=" (pass is last, to end-of-line).
    String ssid, pass;
    if (si < pi) {
      ssid = kv.substring(si + 5, pi); ssid.trim();
      pass = kv.substring(pi + 5);
    } else {                                   // pass= appeared first — ssid is last
      pass = kv.substring(pi + 5, si); pass.trim();
      ssid = kv.substring(si + 5);
    }
    if (!ssid.length()) { Serial.println("[wifi] empty ssid"); return; }
    wifi_add_or_update(ssid, pass);
    wifi_persist();
    wifi_rebuild_multi();
    wifi_multi.run();                          // try to associate right away
    Serial.printf("[wifi] saved '%s' (%d known); connecting...\r\n",
                  ssid.c_str(), known_count);
    return;
  }
  Serial.println("[wifi] cmds: set ssid= pass= | list | show | clear");
}

// The USB-serial line reader lives in core_main.cpp (serial_poll): it owns the
// single Serial reader and dispatches each complete line to every consumer.
void wifi_serial_exec_line(const String &line) { wifi_serial_exec(line); }

namespace deck {
  // Task 5: the WiFi radio lives on the C6; these reflect the C6's association as
  // reported over the control channel and cached by c6_status_poll() (refreshed in
  // the core loop). "Connected" means the C6 is on WiFi AND our link to it is up.
  bool wifi_connected() { return net_link_up() && c6_status_cached()->wifi_up; }
  int  wifi_rssi()      { return c6_status_cached()->rssi; }
  String wifi_ssid()    { return String(c6_status_cached()->ssid); }

  Preferences nvs_open(const char *ns, bool readonly)
  {
    Preferences p;
    p.begin(ns, readonly);
    return p;
  }
}
