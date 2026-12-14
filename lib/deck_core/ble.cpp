// BLE HID keyboard: shared state (BT Keyboard app + Settings > Bluetooth both
// touch it). Core owns the device; app-btkbd (later task) is a thin consumer
// via the deck::ble_* wrappers below. (Relocated from src/main.cpp ~84-118.)
#include "deck_core_internal.h"
#include <NimBLEDevice.h>   // for deleteAllBonds() (clear pairings)
#include <string.h>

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

  // ---- BLE passive scanner ----
  static constexpr int BLE_SCAN_CAP = 64;
  static BleScanDev    s_ble_devs[BLE_SCAN_CAP];
  static int           s_ble_cnt = 0;
  static bool          s_ble_scanning = false;
  static portMUX_TYPE  s_ble_mux = portMUX_INITIALIZER_UNLOCKED;

  class DeckScanCallbacks : public NimBLEAdvertisedDeviceCallbacks {
    void onResult(NimBLEAdvertisedDevice *dev) override {
      const uint8_t *nat = dev->getAddress().getNative();
      uint8_t mac[6] = { nat[5], nat[4], nat[3], nat[2], nat[1], nat[0] };
      uint32_t now = millis();

      uint16_t cid = 0xFFFF;
      bool has_cid = false;
      uint8_t msub[4] = {0};
      uint8_t msub_len = 0;
      if (dev->getManufacturerDataCount() > 0) {
        std::string md = dev->getManufacturerData(0);
        if (md.size() >= 2) {
          cid = (uint16_t)(uint8_t)md[0] | ((uint16_t)(uint8_t)md[1] << 8);
          has_cid = true;
          size_t rem = md.size() - 2;
          msub_len = (rem > 4) ? 4 : (uint8_t)rem;
          for (uint8_t k = 0; k < msub_len; ++k) {
            msub[k] = (uint8_t)md[2 + k];
          }
        }
      }

      uint16_t svc16 = 0;
      bool has_svc = false;
      if (dev->getServiceUUIDCount() > 0) {
        NimBLEUUID u = dev->getServiceUUID(0);
        if (u.bitSize() == 16) {
          svc16 = u.getNative()->u16.value;
          has_svc = true;
        }
      }

      portENTER_CRITICAL(&s_ble_mux);
      int idx = -1;
      int oldest = 0;
      for (int i = 0; i < s_ble_cnt; ++i) {
        if (memcmp(s_ble_devs[i].mac, mac, 6) == 0) { idx = i; break; }
        if (s_ble_devs[i].last_seen_ms < s_ble_devs[oldest].last_seen_ms) oldest = i;
      }
      if (idx < 0) {
        if (s_ble_cnt < BLE_SCAN_CAP) idx = s_ble_cnt++;
        else                          idx = oldest;
        memset(&s_ble_devs[idx], 0, sizeof(BleScanDev));
        memcpy(s_ble_devs[idx].mac, mac, 6);
        s_ble_devs[idx].company_id = 0xFFFF;
        s_ble_devs[idx].first_seen_ms = now;
      }
      BleScanDev &d = s_ble_devs[idx];
      d.addr_type = dev->getAddressType();
      d.rssi = (int8_t)dev->getRSSI();
      d.adv_count++;
      d.last_seen_ms = now;
      if (dev->haveName()) {
        std::string nm = dev->getName();
        if (!nm.empty()) {
          strncpy(d.name, nm.c_str(), sizeof(d.name) - 1);
          d.name[sizeof(d.name) - 1] = 0;
          d.has_name = true;
        }
      }
      if (has_cid) {
        d.company_id = cid;
        d.has_company = true;
        memcpy(d.mfg_sub, msub, 4);
        d.mfg_sub_len = msub_len;
      }
      if (has_svc) { d.svc_uuid16 = svc16; d.has_svc16 = true; }
      portEXIT_CRITICAL(&s_ble_mux);
    }
  };
  static DeckScanCallbacks s_scan_cb;

  bool ble_scan_start() {
    if (s_ble_scanning) return true;
    bt_ble_stop();  // free NimBLE if BleKeyboard was active
    if (!NimBLEDevice::getInitialized()) {
      NimBLEDevice::init("");
    }
    NimBLEScan *scan = NimBLEDevice::getScan();
    if (!scan) return false;
    scan->setAdvertisedDeviceCallbacks(&s_scan_cb, true);
    scan->setActiveScan(true);   // request Scan Response so device names appear
    scan->setInterval(97);
    scan->setWindow(49);
    scan->setMaxResults(0);      // callback-only, don't buffer duplicates in NimBLE
    if (!scan->start(0, nullptr, false)) return false;
    s_ble_scanning = true;
    return true;
  }

  void ble_scan_stop() {
    if (!s_ble_scanning) return;
    NimBLEScan *scan = NimBLEDevice::getScan();
    if (scan) scan->stop();
    NimBLEDevice::deinit(false);
    s_ble_scanning = false;
  }

  bool ble_scan_active() { return s_ble_scanning; }

  void ble_scan_clear() {
    portENTER_CRITICAL(&s_ble_mux);
    s_ble_cnt = 0;
    portEXIT_CRITICAL(&s_ble_mux);
  }

  int ble_scan_snapshot(BleScanDev *out, int max_out) {
    if (!out || max_out <= 0) return 0;
    portENTER_CRITICAL(&s_ble_mux);
    int n = (s_ble_cnt < max_out) ? s_ble_cnt : max_out;
    memcpy(out, s_ble_devs, n * sizeof(BleScanDev));
    portEXIT_CRITICAL(&s_ble_mux);
    return n;
  }

  const char *ble_company_name(uint16_t id) {
    switch (id) {
      case 0x004C: return "Apple";
      case 0x0006: return "Microsoft";
      case 0x00E0: return "Google";
      case 0x0075: return "Samsung";
      case 0x038F: return "Xiaomi";
      case 0x0157: return "Huami/Amaz";
      case 0x0969: return "SwitchBot";
      case 0x0499: return "Ruuvi";
      case 0x02E5: return "Espressif";
      case 0x0059: return "Nordic";
      case 0x000D: return "Texas Inst";
      case 0x000A: return "Qualcomm";
      case 0x0087: return "Garmin";
      case 0x012D: return "Sony";
      case 0x009E: return "Bose";
      case 0x067C: return "Tile";
      case 0x8801: return "Govee";
      default:     return nullptr;
    }
  }
}
