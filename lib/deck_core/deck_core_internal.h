#pragma once
// Private declarations shared between deck_core .cpp files (and, for Task 1
// only, src/main.cpp — which still hosts the Terminal/SSH/BT app code that
// gets extracted into sibling repos in later tasks). Apps must NOT include
// this header; it exposes core internals that deck_core.h deliberately hides.

#include "deck_core.h"
#include <WiFi.h>
#include <WiFiMulti.h>
#include <BleKeyboard.h>
#include <vector>

// ---------------------------------------------------------------------------
// pins / I2C addresses
// ---------------------------------------------------------------------------
#define RLCD_SCK_PIN 11
#define RLCD_MOSI_PIN 12
#define RLCD_DC_PIN 5
#define RLCD_CS_PIN 40
#define RLCD_RST_PIN 41

#define I2C_SDA 13
#define I2C_SCL 14
#define CARDKB_ADDR 0x5F
#define SHTC3_ADDR 0x70

// ---------------------------------------------------------------------------
// key bindings (verbatim names from the pre-split main.cpp; distinct from the
// deck::Key enum in the public header, which apps use instead)
// ---------------------------------------------------------------------------
static constexpr uint8_t CK_ESC    = 0x1B;
static constexpr uint8_t KEY_ENTER = 0x0D;
static constexpr uint8_t KEY_BKSP  = 0x08;
static constexpr uint8_t KEY_LEFT  = 0xB4;
static constexpr uint8_t KEY_UP    = 0xB5;
static constexpr uint8_t KEY_DOWN  = 0xB6;
static constexpr uint8_t KEY_RIGHT = 0xB7;
static constexpr uint32_t KEY_DBL_MS = 350;

// ---------------------------------------------------------------------------
// lifecycle
// ---------------------------------------------------------------------------
void deck_setup();
void deck_loop();

// screen.cpp
void deck_screen_begin();   // lcd.begin() + deck::u8g2 = lcd.getU8g2()

// input.cpp — sticky modifier state (read-write; deck::ctrl_armed()/shift_armed()
// in the public header are the read-only accessors apps get).
extern bool ctrl_sticky;
extern bool shift_sticky;

// fonts.cpp
extern const deck::TermFont TERM_FONTS[];
extern const int TERM_FONT_N;
extern int term_font_sel;
void term_font_load();
void term_font_save();
// term_apply_font's body still reaches into the SSH/VT-emulator globals that
// live in src/main.cpp for this task (TERM_COLS, TERM_CELL_W, ssh_pty_resize_current,
// ...), so its definition stays there too; only the declaration is shared here.
void term_apply_font(int idx);

// wifi.cpp
struct WifiEntry { String ssid; String pass; };
constexpr int WIFI_MAX_KNOWN = 8;
extern WifiEntry known[WIFI_MAX_KNOWN];
extern int known_count;
extern WiFiMulti wifi_multi;
extern bool wifi_multi_dirty;
void wifi_persist();
void wifi_load_all();
void wifi_add_or_update(const String &ssid, const String &pass);
void wifi_remove(int index);
int  wifi_known_index(const String &ssid);
void wifi_rebuild_multi();

// vpn.cpp
struct WgConf {
  bool     enabled  = false;
  String   priv;
  String   pub;
  String   endpoint;
  uint16_t port     = 51820;
  String   local_ip = "10.13.13.3";
};
extern WgConf wg_conf;
extern bool   wg_up;
bool wg_configured();
void wg_load();
void wg_save();
void wg_teardown();
void wg_ensure();
void wg_serial_poll();

// ble.cpp
extern BleKeyboard ble_kbd;
extern bool   ble_inited;
extern String bt_devname;
extern bool   bt_enabled;
void bt_cfg_load();
void bt_cfg_save();
void bt_ble_stop();
void bt_ble_start();
void bt_forget_bonds();

// settings.cpp
extern App settings_app;
bool deck_settings_busy();
void tz_load();
void tz_apply(int idx);

// main.cpp — still hosts the SSH-side NVS loader for now (App defs there
// self-register via REGISTER_APP; no longer named here).
void sha_load_all();

// launcher.cpp
std::vector<App*> &deck_app_list();
void launcher_sort();
extern int launcher_sel;
extern int current_app;
void launcher_render();
void launcher_key(uint8_t k);
