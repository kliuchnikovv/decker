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

// Scroll wheel (carotoe M5-Scroll clone) on a SECOND I2C bus. The wheel's
// I2C address (0x40) collides with the on-board ES7210 mic ADC on the primary
// bus, so it must be wired to free GPIOs on the pin-header. Pins 1/2 chosen
// as the lowest free ADC-capable pair (avoid GPIO3 — strapping/JTAG source).
// Solder wheel: VCC->3V3, GND->GND, SDA->GPIO1, SCL->GPIO2.
#define WHEEL_SDA_PIN 1
#define WHEEL_SCL_PIN 2
#define WHEEL_ADDR    0x40

// Battery sense on GPIO4 (ADC1_CH3): VBAT-[R21 200k]-GPIO4-[R23 100k]-GND => /3.
#define PIN_BAT_ADC 4
// Board buttons (active-low, hw pull-up). BOOT=GPIO0 drives light sleep +
// wake; KEY=GPIO18 is the in-session dictation trigger. (PWR is a hardware
// power latch, not a firmware GPIO.)
#define PIN_SLEEP_BTN   0    // BOOT button
#define PIN_DICTATE_BTN 18   // KEY button

// Audio (Waveshare RLCD-4.2): ES8311 DAC on shared I2C, I2S TX to speaker via PA.
#define I2S_MCLK_PIN 16
#define I2S_BCLK_PIN 9
#define I2S_WS_PIN   45
#define I2S_DOUT_PIN 8    // -> ES8311 DAC (speaker)
#define I2S_DIN_PIN  10   // <- ES7210 (mics); unused in this phase
#define PA_EN_PIN    46   // amplifier enable, high = on
#define ES8311_ADDR  0x18
#define ES7210_ADDR  0x40   // 4-ch mic ADC (fallback 0x42)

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
// Synthesised by wheel.cpp; core dispatches these instead of KEY_UP/KEY_DOWN
// so apps can tell rotation from arrow keypresses (see deck::K_WHEEL_UP).
static constexpr uint8_t KEY_WHEEL_UP   = 0xB8;
static constexpr uint8_t KEY_WHEEL_DOWN = 0xB9;
static constexpr uint32_t KEY_DBL_MS = 350;

// ---------------------------------------------------------------------------
// lifecycle
// ---------------------------------------------------------------------------
void deck_setup();
void deck_loop();

// screen.cpp
void deck_screen_begin();   // lcd.begin() + deck::u8g2 = lcd.getU8g2()
void deck_screen_set_theme(bool dark);   // panel-wide inversion: dark = default look
void deck_screen_ghost_bust();           // periodic full-panel pixel refresh (ST7305 ghosts)
// Sleep support: hold the ST7305's pins and switch it to LPM before the MCU
// sleeps (otherwise the panel resets itself and blanks); restore HPM + display
// on afterwards. Called from core_main around esp_light_sleep_start().
void deck_screen_sleep_prepare();
void deck_screen_sleep_resume();

// status_bar.cpp — shared drawing helpers
namespace deck {
  // VPN mark: a drawn shield (12x14 from top-left x,top). filled = tunnel up,
  // outline = idle. Honours the current draw colour. Replaces the fa-lock glyph.
  void draw_vpn_shield(int x, int top, bool filled);
}
// Sentinel icon code for menu rows that should render the shield primitive
// instead of a font glyph (draw_menu_row special-cases it).
static constexpr uint16_t ICON_VPN_SHIELD = 0xFFFE;

// mascot.cpp — animated Claude-style cat (sitting, tail up). Draws into the
// current buffer at top-left (x,top); picks its animation frame from millis().
namespace deck {
  void draw_mascot(int x, int top);
  constexpr int MASCOT_W = 48, MASCOT_H = 48;
  // catsleep.cpp — the lying "sleep" cat shown around light sleep. enter() plays
  // the falling-asleep transition and leaves the rest frame on the panel; wake()
  // plays the startle on resume. Both are blocking (they own sendBuffer + delay).
  void sleep_anim_enter();
  void sleep_anim_wake();
}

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
// Fires the callback app-ssh registers via deck::set_term_font_cb(), so core
// never calls into an app symbol directly when the font selection changes.
void deck_fire_term_font_cb();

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
void wifi_serial_exec(const String &line);   // USB-serial provisioning
int  wifi_known_index(const String &ssid);
void wifi_rebuild_multi();

// net_link.cpp — eppp (PPP-over-SPI) uplink to the C6 gateway (Task 4). Replaces
// the S3 native WiFi driver on the boot path; net_link_start()/net_link_up().
#include "net_link.h"

// c6_client.cpp — control-channel client to the C6 (Task 5): WiFi scan/connect/
// known + Tailscale status/toggle + cached status for the status bar / deck::wifi_*.
#include "c6_client.h"

// tailscale.cpp — Tailscale client (Task 4: MicroLink moved to the C6; the S3-side
// data path is stubbed until Task 6 wires SSH->tailnet over the eppp link)
struct microlink_s;               // opaque MicroLink handle (see microlink.h)
extern bool     ts_up;            // connected to the tailnet
extern uint32_t ts_vpn_ip;        // our 100.x address, host byte order
void ts_cfg_load();
void ts_cfg_save();
void ts_ensure();                 // bring MicroLink up when WiFi + clock are ready
void ts_teardown();
void ts_serial_exec_line(const String &line);  // "ts set authkey=.. | on | off | show"
struct microlink_s *ts_handle();  // for app-ssh: reach the MicroLink instance
uint32_t ts_resolve(const char *host);  // MagicDNS/name -> VPN IP (0 if unknown)
bool ts_is_enabled();
bool ts_is_configured();
extern bool ts_key_sync_pending;
int  ts_peer_count();
void ts_set_enabled(bool on);     // Settings toggle
bool ts_set_authkey(const char *k); // saves locally; true iff C6 acknowledged
void ts_sync_c6();                 // retries local auth-key provisioning in background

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

// battery.cpp — gauge state (read by status_bar.cpp and settings.cpp)
extern int   bat_mv;          // smoothed battery voltage, millivolts
extern int   bat_pct;         // 0..100, -1 = not sampled yet
extern bool  bat_charging;    // best-effort (no charge-status GPIO on the board)
extern int   bat_raw_pin_mv;  // last raw ADC reading at the pin (diagnostics)
extern float bat_cal;         // per-unit calibration scale (NVS)
void battery_begin();
void battery_sample();
void bat_cfg_load();
void bat_cfg_save();

// sysmon.cpp — CPU load estimate + status-bar toggle (RAM/flash read inline
// from the ESP API where displayed).
extern uint8_t cpu_load_pct;   // 0..100, averaged over both cores
extern bool    sysmon_sb;      // show CPU%+RAM% in the status bar (NVS)
void sysmon_begin();           // register idle hooks + load the toggle (boot)
void sysmon_sample();          // recompute cpu_load_pct (call often; self-gated)
void sysmon_sb_save();

// audio.cpp
void audio_begin();
void audio_cfg_load();
void audio_cfg_save();
extern bool audio_ok;

// core_main.cpp — power/sleep config + idle tracking (Settings edits these)
extern uint16_t pwr_light_s;      // idle secs -> light sleep (0 = disabled)
extern uint32_t last_activity_ms; // reset on any key / button press
void pwr_cfg_load();
void pwr_cfg_save();

// settings.cpp
extern App settings_app;
bool deck_settings_busy();
void tz_load();
void tz_apply(int idx);
void theme_load();   // reads saved theme from NVS and applies it (called at boot)
void dim_load();     // reads saved dim/grey dither level from NVS (called at boot)

// launcher.cpp
std::vector<App*> &deck_app_list();
void launcher_sort();
extern int launcher_sel;
extern int current_app;
void launcher_render();
void launcher_key(uint8_t k);

// wheel.cpp — I2C scroll wheel on a secondary bus (Wire1). wheel_begin()
// probes the chip and silently no-ops if absent (fine before hardware is
// wired). wheel_poll() returns true when a rotation step or click happened;
// core_main dispatches steps as synthetic K_UP/K_DOWN and clicks as K_ENTER
// so every existing app inherits wheel support without touching handle_key.
void wheel_begin();
bool wheel_poll(int8_t *out_delta, bool *out_click);

// core_main.cpp — sleep & direct app switch (for Command Palette / App Switcher)
void deck_request_sleep();
void deck_switch_app(int app_idx, bool suspend_current = true);   // -1 = launcher
void deck_close_app(int app_idx);
bool deck_app_is_suspended(int app_idx);

// toast.cpp — thread-safe Toast overlay
bool toast_tick();
bool toast_active();
void toast_draw();

// palette.cpp — global Command Palette overlay (toggled via KEY / Space)
bool palette_is_open();
void palette_toggle();
void palette_close();
bool palette_key(uint8_t k);         // returns true while handled
void palette_render();

