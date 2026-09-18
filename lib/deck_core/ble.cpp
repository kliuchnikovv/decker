// BLE HID keyboard: shared state (BT Keyboard app + Settings > Bluetooth both
// touch it). Core owns the device; app-btkbd (later task) is a thin consumer
// via the deck::ble_* wrappers below. (Relocated from src/main.cpp ~84-118.)
#include "deck_core_internal.h"
#include <NimBLEDevice.h>   // for deleteAllBonds() (clear pairings)

BleKeyboard ble_kbd("Decker", "DIY", 100);
bool   ble_inited = false;
String bt_devname = "Decker";   // advertised name (editable in Settings)
bool   bt_enabled = true;          // master on/off for BLE advertising

void bt_cfg_load()
{
  Preferences prefs;
  prefs.begin("settings", true);
  bt_devname = prefs.getString("btname", "Decker");
  bt_enabled = prefs.getUChar("bten", 1) != 0;
  prefs.end();
  if (bt_devname.length() == 0) bt_devname = "Decker";
}
void bt_cfg_save()
{
  Preferences prefs;
  prefs.begin("settings", false);
  prefs.putString("btname", bt_devname);
  prefs.putUChar("bten", bt_enabled ? 1 : 0);
  prefs.end();
}
void bt_ble_stop()                 // fully stop the stack (frees the radio)
{
  if (ble_inited) {
    ble_kbd.end();                 // library stub (no-op), kept for symmetry
    // BleKeyboard::end() doesn't tear NimBLE down, so the GAP device name set on
    // the first init() stays frozen (init() is guarded by an `initialized` flag).
    // Really deinit here so a later start() re-runs ble_svc_gap_device_name_set
    // and rebuilds the advertisement — otherwise a renamed deck keeps advertising
    // the old name until a reboot. Pass clearAll=false: initialized is reset
    // either way, and false preserves stored pairings (bonds).
    NimBLEDevice::deinit(false);
    ble_inited = false;
  }
}
void bt_ble_start()                // (re)start advertising with the current name
{
  if (!bt_enabled) return;
  if (!ble_inited) { ble_kbd.setName(bt_devname.c_str()); ble_kbd.begin(); ble_inited = true; }
}
void bt_ble_start_forced()         // start the radio regardless of the master toggle
{                                  // (app session use: BT Keyboard app turns BLE on while open)
  if (!ble_inited) { ble_kbd.setName(bt_devname.c_str()); ble_kbd.begin(); ble_inited = true; }
}
void bt_forget_bonds()             // clear stored pairings (bonds)
{
  bt_ble_start();                  // NimBLE must be up to touch the bond store
  if (ble_inited) NimBLEDevice::deleteAllBonds();
}

namespace deck {
  bool ble_begin() { bt_ble_start(); return ble_inited; }         // respects master toggle
  void ble_session_begin() { bt_ble_start_forced(); }             // ignores master (app session)
  void ble_end()   { bt_ble_stop(); }
  size_t ble_write(uint8_t c) { return ble_kbd.write(c); }
  bool ble_connected() { return ble_kbd.isConnected(); }
  void ble_press(uint8_t k)   { ble_kbd.press(k); }
  void ble_release(uint8_t k) { ble_kbd.release(k); }
  bool ble_enabled()          { return bt_enabled; }              // Settings master toggle
  bool ble_active()           { return ble_inited; }              // radio actually up right now
  const char *ble_name()      { return bt_devname.c_str(); }      // advertised name

  // HID key codes re-exported from BleKeyboard.h (authoritative values, no
  // drift) — ble.cpp is the only TU that includes BleKeyboard.h.
  const uint8_t BK_LCTRL     = KEY_LEFT_CTRL;
  const uint8_t BK_LSHIFT    = KEY_LEFT_SHIFT;
  const uint8_t BK_ESC       = KEY_ESC;
  const uint8_t BK_TAB       = KEY_TAB;
  const uint8_t BK_RETURN    = KEY_RETURN;
  const uint8_t BK_BACKSPACE = KEY_BACKSPACE;
  const uint8_t BK_UP        = KEY_UP_ARROW;
  const uint8_t BK_DOWN      = KEY_DOWN_ARROW;
  const uint8_t BK_LEFT      = KEY_LEFT_ARROW;
  const uint8_t BK_RIGHT     = KEY_RIGHT_ARROW;
}
