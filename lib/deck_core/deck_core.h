#pragma once
// deck_core — public API. This is the ONLY header apps should include.
// Everything except App/REGISTER_APP lives in namespace `deck`.
//
// NOTE (Task 1 of the firmware/apps split): the App struct here intentionally
// keeps its ORIGINAL 6 fields (no `order`). Auto-registration (REGISTER_APP)
// and launcher sorting are introduced in Task 2, once every App initializer
// in the tree is updated in lockstep. Adding `order` here now would break the
// existing 4 App initializers, which must keep compiling unchanged in Task 1.

#include <Arduino.h>
#include <U8g2lib.h>
#include <Preferences.h>

// ---- app interface ----
struct App {
  const char *name;
  const char *tagline;
  uint16_t    icon;      // nerd-font codepoint, 0 = none
  void (*enter)();
  bool (*handle_key)(uint8_t k);   // return false from an Esc handler to exit the app
  void (*render)();
};

void deck_register_app(App *a);   // wired up for real in Task 2; declared now so
                                   // the public header shape matches the end state.

namespace deck {
  // ---- screen ----
  extern U8G2 *u8g2;
  constexpr int SCREEN_W = 400, SCREEN_H = 300, STATUS_H = 18;
  constexpr int COL_W = 7, ROW_H = 14, LEFT_PAD = 6;
  void draw_status_bar();

  // ---- fonts ----
  struct TermFont { const uint8_t *font; int w; int h; const char *name; };
  const TermFont &term_font();                 // current Settings-selected mono font

  // ---- keyboard ----
  enum Key : uint8_t { K_ENTER=0x0D, K_BKSP=0x08, K_ESC=0x1B,
                       K_LEFT=0xB4, K_UP=0xB5, K_DOWN=0xB6, K_RIGHT=0xB7, K_TAB=0x09 };
  bool ctrl_armed();
  bool shift_armed();

  // ---- network (SSH) ----
  bool   wifi_connected();
  int    wifi_rssi();
  String wifi_ssid();

  // ---- NVS — each app opens its own namespace ----
  Preferences nvs_open(const char *ns, bool readonly);

  // ---- BLE (core owns the device) ----
  bool   ble_begin();
  void   ble_end();
  size_t ble_write(uint8_t c);
  bool   ble_connected();
}

extern "C" const uint8_t u8g2_font_nerd15_tf[];
