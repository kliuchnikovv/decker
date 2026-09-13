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

namespace deck {
  bool wifi_connected() { return WiFi.status() == WL_CONNECTED; }
  int  wifi_rssi()      { return WiFi.RSSI(); }
  String wifi_ssid()    { return WiFi.SSID(); }

  Preferences nvs_open(const char *ns, bool readonly)
  {
    Preferences p;
    p.begin(ns, readonly);
    return p;
  }
}
