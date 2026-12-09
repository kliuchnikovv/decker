// Settings app: WiFi setup state machine, VPN, Bluetooth, sensors, time zone,
// SSH font picker. (Relocated from src/main.cpp ~451-1189.)
#include "deck_core_internal.h"
#include <Wire.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

using namespace deck;   // u8g2, SCREEN_W/H, COL_W, ROW_H, LEFT_PAD, STATUS_H, draw_status_bar, TermFont

enum SettState { SS_MAIN, SS_WIFI, SS_VPN, SS_SENSORS, SS_BATTERY, SS_SCREEN, SS_SLEEP, SS_TZ, SS_FONT, SS_THEME, SS_SCAN, SS_PICK, SS_PASS, SS_CONNECT, SS_RESULT, SS_KNOWN, SS_BT, SS_BT_NAME, SS_TS_KEY, SS_NETWORK, SS_SYSTEM, SS_SOUND, SS_DIM, SS_ABOUT };

// --- time zone catalogue ---
struct TzEntry { const char *name; int offset_s; };
static const TzEntry TZ_ENTRIES[] = {
  { "UTC",              0 },
  { "UTC+1  CET",       1 * 3600 },
  { "UTC+2  EET",       2 * 3600 },
  { "UTC+3  MSK",       3 * 3600 },
  { "UTC+4  Baku",      4 * 3600 },
  { "UTC+5  Ekaterinb", 5 * 3600 },
  { "UTC+7  Novosib",   7 * 3600 },
  { "UTC+8  Beijing",   8 * 3600 },
  { "UTC+9  Tokyo",     9 * 3600 },
  { "UTC-3  Buenos",   -3 * 3600 },
  { "UTC-5  EST",      -5 * 3600 },
  { "UTC-6  CST",      -6 * 3600 },
  { "UTC-7  MST",      -7 * 3600 },
  { "UTC-8  PST",      -8 * 3600 },
};
static constexpr int TZ_N = sizeof(TZ_ENTRIES) / sizeof(TZ_ENTRIES[0]);
static int tz_sel = 3;   // default = MSK

void tz_apply(int idx)
{
  if (idx < 0 || idx >= TZ_N) idx = 0;
  configTime(TZ_ENTRIES[idx].offset_s, 0, "pool.ntp.org", "time.google.com");
}
void tz_load()
{
  Preferences prefs;
  prefs.begin("settings", true);
  tz_sel = prefs.getUChar("tz", 3);
  prefs.end();
  if (tz_sel < 0 || tz_sel >= TZ_N) tz_sel = 3;
  // tz_sel is private to this file; deck_setup() used to do tz_load(); tz_apply(tz_sel)
  // back to back, so apply here to keep that one-time boot behavior identical.
  tz_apply(tz_sel);
}
void tz_save()
{
  Preferences prefs;
  prefs.begin("settings", false);
  prefs.putUChar("tz", (uint8_t)tz_sel);
  prefs.end();
}

// --- theme (light / dark panel inversion) ---
// dark = the deck's original look (ST7305 inversion on); light = inverted.
static bool theme_dark = true;
static bool theme_saved = true;   // value on entering SS_THEME, restored on Esc

static void theme_apply() { deck_screen_set_theme(theme_dark); }

void theme_load()
{
  Preferences prefs;
  prefs.begin("settings", true);
  theme_dark = prefs.getBool("theme", true);
  prefs.end();
  theme_apply();   // mirror tz_load(): apply at boot right after loading
}
static void theme_save()
{
  Preferences prefs;
  prefs.begin("settings", false);
  prefs.putBool("theme", theme_dark);
  prefs.end();
}

// --- dim/grey dither density (Screen -> Dim level) ---
// Terminal renderers thin a "dim" cell by erasing 1 pixel in N. 0 = off (solid).
// Valid N range is 2 (heaviest, ~50%) .. 8 (lightest, ~12%); 0 is the extra
// "off" step below 2. Default 5 (~20%).
static int dim_n = 5;
static int dim_saved = 5;   // value on entering SS_DIM, restored on Esc

void dim_load()
{
  Preferences prefs;
  prefs.begin("settings", true);
  dim_n = prefs.getInt("dim", 5);
  prefs.end();
  if (dim_n != 0 && (dim_n < 2 || dim_n > 8)) dim_n = 5;
}
static void dim_save()
{
  Preferences prefs;
  prefs.begin("settings", false);
  prefs.putInt("dim", dim_n);
  prefs.end();
}
namespace deck { int term_dim_shade() { return dim_n; } }

static SettState ss = SS_MAIN;

// sensor cache
static float sett_temp_c = NAN, sett_hum = NAN;
static uint32_t sett_last_sensor_ms = 0;

// scan state. Task 5: scan/known data come from the C6 over the control channel
// (c6_client), cached locally here — the old async WiFi.scanComplete() poll is
// replaced by a single blocking c6_scan() run on the first SS_SCAN tick (so the
// "Scanning..." frame paints before the ~1-2s call).
static int  scan_start_ms = 0;
static int  scan_pick = 0;
static int  scan_top  = 0;  // top visible index
static c6_net_t scan_nets[32];
static int  scan_n = 0;
static bool scan_pending = false;        // run c6_scan on the next SS_SCAN tick
static volatile bool scan_running = false;
static volatile bool scan_done = false;
static volatile bool scan_failed = false;
static char c6_known_ssids[8][33];       // SSIDs saved on the C6 (list cmd)
static int  c6_known_n = 0;

static void c6_refresh_known() { int r = c6_known(c6_known_ssids, 8); c6_known_n = (r < 0) ? 0 : r; }

// password entry
static String pass_input;
static String pending_ssid;
static bool   pass_show = false;

// connect / result
static uint32_t connect_start_ms = 0;
static bool     connect_use_stored = false;   // known net: let the C6 keep its stored pass
static String result_line1, result_line2;

static void shtc3_read()
{
  Wire.beginTransmission(SHTC3_ADDR);
  Wire.write(0x35); Wire.write(0x17); Wire.endTransmission();
  delay(1);
  Wire.beginTransmission(SHTC3_ADDR);
  Wire.write(0x78); Wire.write(0x66); Wire.endTransmission();
  delay(15);   // normal-mode measurement is up to 12.1ms; 5ms was too short (NACK -> no data)
  Wire.requestFrom((uint8_t)SHTC3_ADDR, (uint8_t)6);
  if (Wire.available() >= 6) {
    uint16_t rawT = (Wire.read() << 8); rawT |= Wire.read(); Wire.read();
    uint16_t rawH = (Wire.read() << 8); rawH |= Wire.read(); Wire.read();
    sett_temp_c = -45.0f + 175.0f * (rawT / 65535.0f);
    sett_hum    = 100.0f * (rawH / 65535.0f);
  }
  Wire.beginTransmission(SHTC3_ADDR);
  Wire.write(0xB0); Wire.write(0x98); Wire.endTransmission();
}

// --- public device-control wrappers (deck_core.h) for the Terminal console ---
namespace deck {
  bool theme_is_dark() { return theme_dark; }
  void set_theme_dark(bool dark) { theme_dark = dark; theme_apply(); theme_save(); }

  int  term_font_count() { return TERM_FONT_N; }
  int  term_font_index() { return term_font_sel; }
  void set_term_font(int idx) {
    if (idx < 0) idx = 0; else if (idx >= TERM_FONT_N) idx = TERM_FONT_N - 1;
    term_font_sel = idx; term_font_save(); deck_fire_term_font_cb();
  }

  void vpn_set_enabled(bool on) { ts_set_enabled(on); }

  bool env_read(float *tempC, float *rh) {
    sett_temp_c = NAN; sett_hum = NAN;
    shtc3_read();
    if (isnan(sett_temp_c)) return false;
    if (tempC) *tempC = sett_temp_c;
    if (rh)    *rh    = sett_hum;
    return true;
  }
}

void settings_enter() { ss = SS_MAIN; sett_last_sensor_ms = 0; }

// --- Settings top-level menu (SS_MAIN) ---
// Grouped: Network (WiFi/Tailscale/Bluetooth), Screen, Sound, System
// (Sensors/Battery/Time zone), About.
static const char *SS_MAIN_ITEMS[]    = { "Network", "Screen", "Sound", "System", "About" };
static const uint16_t SS_MAIN_ICONS[] = { 0xF0AC,    0xF108,   0xF028,  0xF085,   0xF05A };
static constexpr int SS_MAIN_N = 5;
static int main_sel = 0;
static int about_scroll = 0;   // SS_ABOUT vertical scroll (rows)

// Draw a menu row: optional icon + label; invert-selected background.
static void draw_menu_row(int y, int row_h, bool sel, uint16_t icon, const char *label)
{
  if (sel) {
    u8g2->setDrawColor(1);
    u8g2->drawBox(0, y - (row_h - 6), SCREEN_W, row_h);
    u8g2->setDrawColor(0);
  }
  if (icon == ICON_VPN_SHIELD) {
    draw_vpn_shield(LEFT_PAD + 2, y - 16, false);   // outline shield in the icon slot
  } else if (icon) {
    u8g2->setFont(u8g2_font_nerd15_tf);
    u8g2->drawGlyph(LEFT_PAD, y - 2, icon);
  }
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD + 24, y, label);
  if (sel) u8g2->setDrawColor(1);
}

static void ss_render_main()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "Settings");
  u8g2->drawHLine(0, 54, SCREEN_W);
  // 5 grouped items — roomier spacing (matches the submenu screens).
  int y = 82;
  for (int i = 0; i < SS_MAIN_N; i++) {
    draw_menu_row(y, 24, i == main_sel, SS_MAIN_ICONS[i], SS_MAIN_ITEMS[i]);
    y += 30;
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[up/dn] nav  [Enter] ok  [Esc] back");
  u8g2->sendBuffer();
}

// --- Time zone list (SS_TZ) ---
static int tz_top = 0;

static void ss_render_tz()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "Time zone");
  u8g2->drawHLine(0, 54, SCREEN_W);

  u8g2->setFont(u8g2_font_7x14_tf);
  int y = 76;
  int row_h = 18;
  int max_vis = (SCREEN_H - 20 - y) / row_h;
  if (tz_sel < tz_top) tz_top = tz_sel;
  if (tz_sel >= tz_top + max_vis) tz_top = tz_sel - max_vis + 1;

  for (int i = tz_top; i < tz_top + max_vis && i < TZ_N; i++) {
    bool sel = (i == tz_sel);
    if (sel) {
      u8g2->setDrawColor(1);
      u8g2->drawBox(0, y - 12, SCREEN_W, row_h);
      u8g2->setDrawColor(0);
    }
    char line[48];
    snprintf(line, sizeof(line), "%s %s",
             (i == tz_sel && sel) ? "" : " ", TZ_ENTRIES[i].name);
    u8g2->drawStr(LEFT_PAD + 4, y, line);
    if (sel) u8g2->setDrawColor(1);
    y += row_h;
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[up/dn] pick  [Enter] apply  [Esc] back");
  u8g2->sendBuffer();
}

// --- Font picker (SS_FONT) ---
static void ss_render_font()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "SSH font");
  u8g2->drawHLine(0, 54, SCREEN_W);

  u8g2->setFont(u8g2_font_7x14_tf);
  int y = 78;
  int row_h = 22;
  for (int i = 0; i < TERM_FONT_N; i++) {
    bool sel = (i == term_font_sel);
    if (sel) {
      u8g2->setDrawColor(1);
      u8g2->drawBox(0, y - 14, SCREEN_W, row_h);
      u8g2->setDrawColor(0);
    }
    u8g2->setFont(TERM_FONTS[i].font);
    // Small preview: font's own name in itself.
    char preview[24];
    snprintf(preview, sizeof(preview), " %s", TERM_FONTS[i].name);
    u8g2->drawStr(LEFT_PAD + 4, y, preview);
    if (sel) u8g2->setDrawColor(1);
    y += row_h;
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[up/dn] pick  [Enter] apply  [Esc] back");
  u8g2->sendBuffer();
}

// --- Generic two-level submenu renderer (Screen / Network / System) ---
static void ss_render_submenu(const char *title, const char *const *items,
                              const uint16_t *icons, int n, int sel)
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, title);
  u8g2->drawHLine(0, 54, SCREEN_W);
  int y = 82;
  for (int i = 0; i < n; i++) {
    draw_menu_row(y, 24, i == sel, icons[i], items[i]);
    y += 30;
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[up/dn] nav  [Enter] ok  [Esc] back");
  u8g2->sendBuffer();
}

// --- Screen submenu (SS_SCREEN): display-surface settings ---
static const char *SS_SCREEN_ITEMS[]    = { "Theme",  "Font",   "Sleep",  "Dim level" };
static const uint16_t SS_SCREEN_ICONS[] = { 0xF042,   0xF031,   0xF186,   0xF042      };
static constexpr int SS_SCREEN_N = 4;
static int screen_sel = 0;
static int sound_sel = 0;   // SS_SOUND field cursor: 0 = enabled, 1 = volume

static void ss_render_screen()
{
  ss_render_submenu("Screen", SS_SCREEN_ITEMS, SS_SCREEN_ICONS, SS_SCREEN_N, screen_sel);
}

// --- Dim level (SS_DIM): dither density for grey/dim terminal text ---
// Left/Right slide dim_n; a sample line previews the effect live.
static void ss_render_dim()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "Dim level");
  u8g2->drawHLine(0, 54, SCREEN_W);

  u8g2->setFont(u8g2_font_7x14_tf);
  char buf[40];
  if (dim_n == 0) snprintf(buf, sizeof(buf), "Off (grey shown solid)");
  else            snprintf(buf, sizeof(buf), "1 / %d   (~%d%%)", dim_n, 100 / dim_n);
  u8g2->drawStr(LEFT_PAD, 82, buf);

  // Live sample: solid line, then the same text dithered at the current level.
  u8g2->setFont(u8g2_font_profont15_tf);
  u8g2->drawStr(LEFT_PAD, 116, "normal  abcxyz git checkout");
  int sy = 140;
  u8g2->drawStr(LEFT_PAD, sy, "dim     abcxyz git checkout");
  if (dim_n >= 2) {                       // punch the dither over the sample's dim row
    int top = sy - 12, w = SCREEN_W - LEFT_PAD;
    u8g2->setDrawColor(0);
    for (int yy = top; yy < sy + 2; yy++)
      for (int xx = LEFT_PAD; xx < LEFT_PAD + w; xx++)
        if ((xx + yy) % dim_n == 0) u8g2->drawPixel(xx, yy);
    u8g2->setDrawColor(1);
  }

  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[<>] level  [Enter] save  [Esc] cancel");
  u8g2->sendBuffer();
}

// --- Network submenu (SS_NETWORK): WiFi / Tailscale / Bluetooth ---
static const char *SS_NETWORK_ITEMS[]    = { "WiFi",  "Tailscale", "Bluetooth" };
static const uint16_t SS_NETWORK_ICONS[] = { 0xF1EB,  ICON_VPN_SHIELD, 0xF293   };
static constexpr int SS_NETWORK_N = 3;
static int network_sel = 0;

static void ss_render_network()
{
  ss_render_submenu("Network", SS_NETWORK_ITEMS, SS_NETWORK_ICONS, SS_NETWORK_N, network_sel);
}

// --- System submenu (SS_SYSTEM): Sensors / Battery / Time zone ---
static const char *SS_SYSTEM_ITEMS[]    = { "Sensors", "Battery", "Time zone" };
static const uint16_t SS_SYSTEM_ICONS[] = { 0xF2C9,    0xF244,    0xF017      };
static constexpr int SS_SYSTEM_N = 3;
static int system_sel = 0;

static void ss_render_system()
{
  ss_render_submenu("System", SS_SYSTEM_ITEMS, SS_SYSTEM_ICONS, SS_SYSTEM_N, system_sel);
}

// --- Theme picker (SS_THEME): live-previews as you move, saves on Enter ---
static void ss_render_theme()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "Theme");
  u8g2->drawHLine(0, 54, SCREEN_W);

  static const char *THEME_NAMES[2] = { "Dark", "Light" };  // [0]=dark, [1]=light
  int sel = theme_dark ? 0 : 1;
  int y = 90;
  int row_h = 26;
  for (int i = 0; i < 2; i++) {
    bool s = (i == sel);
    if (s) {
      u8g2->setDrawColor(1);
      u8g2->drawBox(0, y - 18, SCREEN_W, row_h);
      u8g2->setDrawColor(0);
    }
    u8g2->setFont(u8g2_font_10x20_tf);
    u8g2->drawStr(LEFT_PAD + 6, y, THEME_NAMES[i]);
    if (s) u8g2->setDrawColor(1);
    y += row_h + 6;
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[up/dn] preview  [Enter] save  [Esc] cancel");
  u8g2->sendBuffer();
}

// --- Sensors screen (used to be inline in Settings main) ---
static void ss_render_sensors()
{
  if (millis() - sett_last_sensor_ms > 3000) {
    sett_last_sensor_ms = millis();
    shtc3_read();
  }
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "Sensors");
  u8g2->drawHLine(0, 54, SCREEN_W);
  int y = 82; char buf[80];
  auto row = [&](uint16_t icon, const char *text) {
    if (icon) {
      u8g2->setFont(u8g2_font_nerd15_tf);
      u8g2->drawGlyph(LEFT_PAD, y, icon);
    }
    u8g2->setFont(u8g2_font_7x14_tf);
    u8g2->drawStr(LEFT_PAD + (icon ? 24 : 0), y, text);
    y += ROW_H + 4;
  };
  if (!isnan(sett_temp_c)) {
    snprintf(buf, sizeof(buf), "%.1f C", sett_temp_c);
    row(0xF2C9, buf);                 // thermometer 3/4
    snprintf(buf, sizeof(buf), "%.0f %%", sett_hum);
    row(0xF043, buf);                 // tint (drop)
  } else {
    row(0xF2C9, "-");
  }
  uint32_t up_s = millis() / 1000;
  snprintf(buf, sizeof(buf), "%02lu:%02lu:%02lu",
           (unsigned long)(up_s/3600), (unsigned long)((up_s/60)%60),
           (unsigned long)(up_s%60));
  row(0xF017, buf);                   // clock

  // --- system (icon-less text rows: CPU load, RAM heap, flash/sketch) ---
  y += 4;
  snprintf(buf, sizeof(buf), "CPU   %d%%", cpu_load_pct);
  row(0, buf);
  uint32_t heap = ESP.getHeapSize(), hfree = ESP.getFreeHeap();
  int heap_pct = heap ? (int)(100ULL * (heap - hfree) / heap) : 0;
  snprintf(buf, sizeof(buf), "RAM   %d%%  %u/%u KB",
           heap_pct, (unsigned)((heap - hfree) / 1024), (unsigned)(heap / 1024));
  row(0, buf);
  uint32_t sk = ESP.getSketchSize(), skmax = sk + ESP.getFreeSketchSpace();
  int sk_pct = skmax ? (int)(100ULL * sk / skmax) : 0;
  snprintf(buf, sizeof(buf), "Flash %d%%  %u/%u KB",
           sk_pct, (unsigned)(sk / 1024), (unsigned)(skmax / 1024));
  row(0, buf);

  // --- status-bar toggle (Enter flips it; framed to show it's actionable) ---
  y += 6;
  u8g2->setFont(u8g2_font_7x14_tf);
  snprintf(buf, sizeof(buf), "Status bar CPU+RAM: %s", sysmon_sb ? "ON" : "OFF");
  int tw = u8g2->getStrWidth(buf);
  u8g2->drawFrame(LEFT_PAD - 3, y - ROW_H + 1, tw + 6, ROW_H + 6);
  u8g2->drawStr(LEFT_PAD, y, buf);

  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[Enter] toggle status bar   [Esc] back");
  u8g2->sendBuffer();
}

// --- Battery diagnostics / calibration (SS_BATTERY) ---
static void ss_render_battery()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "Battery");
  u8g2->drawHLine(0, 54, SCREEN_W);
  int y = 82; char buf[80];
  auto row = [&](uint16_t icon, const char *text) {
    u8g2->setFont(u8g2_font_nerd15_tf);
    u8g2->drawGlyph(LEFT_PAD, y, icon);
    u8g2->setFont(u8g2_font_7x14_tf);
    u8g2->drawStr(LEFT_PAD + 24, y, text);
    y += ROW_H + 4;
  };
  snprintf(buf, sizeof(buf), "%d %%%s", bat_pct < 0 ? 0 : bat_pct,
           bat_charging ? "  (charging)" : "");
  row(0xF244, buf);                                    // battery
  snprintf(buf, sizeof(buf), "%d.%03d V", bat_mv / 1000, bat_mv % 1000);
  row(0xF0E7, buf);                                    // bolt
  snprintf(buf, sizeof(buf), "pin %d mV  x%.3f", bat_raw_pin_mv, bat_cal);
  row(0xF085, buf);                                    // cogs (raw / cal)
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8,
                "[<]/[>] calib  [Enter] save  [Esc] cancel");
  u8g2->sendBuffer();
}

// --- Sound (SS_SOUND) ---
static void ss_render_sound()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "Sound");
  u8g2->drawHLine(0, 54, SCREEN_W);

  auto row = [&](int ry, bool sel, const char *label, const char *val) {
    if (sel) { u8g2->drawBox(0, ry - 16, SCREEN_W, 22); u8g2->setDrawColor(0); }
    u8g2->setFont(u8g2_font_7x14_tf);
    u8g2->drawStr(LEFT_PAD + 6, ry, label);
    u8g2->drawStr(SCREEN_W - 6 - u8g2->getStrWidth(val), ry, val);
    if (sel) u8g2->setDrawColor(1);
  };
  char vb[16];
  row(90, sound_sel == 0, "Enabled", audio_enabled() ? "on" : "off");
  snprintf(vb, sizeof(vb), "%d%%", audio_volume());
  row(120, sound_sel == 1, "Volume", vb);

  u8g2->setFont(u8g2_font_6x13_tf);
  if (!audio_available())
    u8g2->drawStr(LEFT_PAD, 160, "codec: not detected");
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8,
                "[up/dn] field [<]/[>] change [Enter] test [Esc] back");
  u8g2->sendBuffer();
}

// --- Sleep timeouts (SS_SLEEP) ---
static void ss_render_sleep()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "Sleep");
  u8g2->drawHLine(0, 54, SCREEN_W);
  char buf[32];
  auto fmt = [](uint16_t s, char *out, size_t n) {
    if (s == 0)            snprintf(out, n, "off");
    else if (s % 60 == 0)  snprintf(out, n, "%d min", s / 60);
    else                   snprintf(out, n, "%d:%02d", s / 60, s % 60);
  };
  auto row = [&](int ry, bool sel, const char *label, uint16_t val) {
    if (sel) { u8g2->drawBox(0, ry - 16, SCREEN_W, 22); u8g2->setDrawColor(0); }
    char vb[24]; fmt(val, vb, sizeof(vb));
    u8g2->setFont(u8g2_font_7x14_tf);
    u8g2->drawStr(LEFT_PAD + 6, ry, label);
    u8g2->drawStr(SCREEN_W - 6 - u8g2->getStrWidth(vb), ry, vb);
    if (sel) u8g2->setDrawColor(1);
  };
  row(90, true, "Light sleep after", pwr_light_s);
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, 160, "KEY: tap to sleep, tap again to wake.");
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8,
                "[<]/[>] +-30s   [Enter] save   [Esc] back");
  u8g2->sendBuffer();
}

// --- WiFi status + sub-actions (SS_WIFI) ---
static const char *SS_WIFI_ACTIONS[]   = { "Scan & connect", "Known networks" };
static const uint16_t SS_WIFI_ICONS[]   = { 0xF002,           0xF0C0           };
static constexpr int SS_WIFI_N = 2;
static int wifi_sel = 0;

static void ss_render_wifi()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "WiFi");
  u8g2->drawHLine(0, 54, SCREEN_W);

  u8g2->setFont(u8g2_font_7x14_tf);
  int y = 76; char buf[80];
  const c6_status_t *cs = c6_status_cached();
  bool link = net_link_up();
  bool ok = link && cs->wifi_up;
  snprintf(buf, sizeof(buf), "Status: %s",
           !link ? "no C6 link" : (ok ? "connected" : "not connected"));
  u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 2;
  if (ok) {
    snprintf(buf, sizeof(buf), "SSID:   %s", cs->ssid);
    u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 2;
    snprintf(buf, sizeof(buf), "IP:     %s", cs->ip);
    u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 2;
    snprintf(buf, sizeof(buf), "RSSI:   %d dBm", cs->rssi);
    u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 2;
  } else {
    snprintf(buf, sizeof(buf), "Known:  %d saved", c6_known_n);
    u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 2;
    y += (ROW_H + 2) * 2;
  }

  u8g2->drawHLine(0, y + 2, SCREEN_W); y += 26;
  for (int i = 0; i < SS_WIFI_N; i++) {
    draw_menu_row(y, 24, i == wifi_sel, SS_WIFI_ICONS[i], SS_WIFI_ACTIONS[i]);
    y += 28;
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[up/dn] nav  [Enter] ok  [Esc] back");
  u8g2->sendBuffer();
}

// --- known networks list ---
static int known_sel = 0;

static void ss_render_known()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "Known networks");
  u8g2->drawHLine(0, 54, SCREEN_W);
  u8g2->setFont(u8g2_font_7x14_tf);
  const c6_status_t *cs = c6_status_cached();
  if (c6_known_n == 0) {
    u8g2->drawStr(LEFT_PAD, 82, net_link_up() ? "(no saved networks)" : "(no C6 link)");
  } else {
    if (known_sel >= c6_known_n) known_sel = c6_known_n - 1;
    int y = 76;
    for (int i = 0; i < c6_known_n; i++) {
      char line[80];
      const char *cur = (cs->wifi_up && strcmp(cs->ssid, c6_known_ssids[i]) == 0) ? "*" : " ";
      snprintf(line, sizeof(line), "%s%s %s",
               (i == known_sel) ? ">" : " ", cur, c6_known_ssids[i]);
      u8g2->drawStr(LEFT_PAD, y, line);
      y += ROW_H + 2;
    }
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8,
                "up/down   [Del/Backspace] forget   [Esc] back");
  u8g2->sendBuffer();
}

static void start_scan()
{
  if (scan_running) return;
  scan_start_ms = millis();
  scan_n = 0;
  scan_done = false;
  scan_failed = false;
  scan_pending = true;      // ss_tick_scan runs the (blocking) C6 scan next frame
  scan_pick = 0; scan_top = 0;
  ss = SS_SCAN;
}

static void ss_render_scanning()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 62, "Scanning WiFi...");
  u8g2->setFont(u8g2_font_6x13_tf);
  char buf[32];
  snprintf(buf, sizeof(buf), "%lus", (unsigned long)((millis() - scan_start_ms) / 1000));
  u8g2->drawStr(LEFT_PAD, 82, buf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[Esc] cancel");
  u8g2->sendBuffer();
}

static void ss_tick_scan()
{
  if (scan_pending) {
    scan_pending = false;
    scan_running = true;
    scan_done = false;
    if (xTaskCreate([](void *) {
          int n = 0;
          bool ok = c6_scan(scan_nets, 32, &n);
          scan_n = n;
          scan_failed = !ok;
          scan_running = false;
          scan_done = true;
          vTaskDelete(nullptr);
        }, "wifi_scan", 6144, nullptr, 2, nullptr) != pdPASS) {
      scan_running = false;
      scan_failed = true;
      scan_done = true;
    }
    return;                            // let the scanning frame paint
  }
  if (!scan_done) return;
  scan_done = false;
  if (scan_failed) {
    result_line1 = "Scan failed";
    result_line2 = net_link_up() ? "C6 not responding" : "no C6 link";
    ss = SS_RESULT; return;
  }
  if (scan_n == 0) {
    result_line1 = "No networks found";
    result_line2 = "";
    ss = SS_RESULT; return;
  }
  ss = SS_PICK;
}

static void ss_render_pick()
{
  int n = scan_n;
  if (n <= 0) { ss = SS_SCAN; return; }

  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 44, "Pick network");
  u8g2->drawHLine(0, 52, SCREEN_W);

  u8g2->setFont(u8g2_font_7x14_tf);
  int max_visible = (SCREEN_H - 60) / (ROW_H + 2);
  if (scan_pick < scan_top) scan_top = scan_pick;
  if (scan_pick >= scan_top + max_visible) scan_top = scan_pick - max_visible + 1;

  int y = 70;
  for (int i = scan_top; i < min(n, scan_top + max_visible); i++) {
    const char *cur    = (i == scan_pick) ? ">" : " ";
    const char *saved  = scan_nets[i].known ? "*" : " ";   // C6-side known flag
    char line[80];
    snprintf(line, sizeof(line), "%s%s %-26s %3d",
             cur, saved, scan_nets[i].ssid, scan_nets[i].rssi);
    u8g2->drawStr(LEFT_PAD, y, line);
    y += ROW_H + 2;
  }

  u8g2->setFont(u8g2_font_6x13_tf);
  char ftr[80];
  snprintf(ftr, sizeof(ftr), "%d nets   [Enter] pick   [r] rescan   [Esc] back", n);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, ftr);
  u8g2->sendBuffer();
}

static void ss_render_pass()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "Password");
  u8g2->drawHLine(0, 54, SCREEN_W);

  u8g2->setFont(u8g2_font_7x14_tf);
  char buf[80];
  snprintf(buf, sizeof(buf), "SSID: %s", pending_ssid.c_str());
  u8g2->drawStr(LEFT_PAD, 76, buf);

  u8g2->drawStr(LEFT_PAD, 112, "pass:");
  String vis;
  if (pass_show) vis = pass_input;
  else           for (int i = 0; i < (int)pass_input.length(); i++) vis += '*';
  int max_input = (SCREEN_W - 2 * LEFT_PAD - 6 * COL_W) / COL_W;
  if ((int)vis.length() > max_input) vis = vis.substring(vis.length() - max_input);
  u8g2->drawStr(LEFT_PAD + 6 * COL_W, 112, vis.c_str());
  if ((millis() / 500) % 2) {
    int cx = LEFT_PAD + (6 + (int)vis.length()) * COL_W;
    u8g2->drawStr(cx, 112, "_");
  }

  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8,
                pass_show ? "[Left] hide   [Enter] connect   [Esc] back"
                          : "[Left] show   [Enter] connect   [Esc] back");
  u8g2->sendBuffer();
}

static void start_connect()
{
  // Tell the C6 to join (upsert + reconnect). For a known network we omit the
  // password (connect_use_stored) so the C6 keeps its stored credential rather
  // than overwriting it with blank. c6_connect blocks until the C6 acks the
  // upsert; the actual association shows up in c6_status within a few seconds.
  bool acked = c6_connect(pending_ssid.c_str(),
                          connect_use_stored ? nullptr : pass_input.c_str());
  if (!acked) {
    result_line1 = "Connect failed";
    result_line2 = net_link_up() ? "C6 rejected" : "no C6 link";
    ss = SS_RESULT;
    return;
  }
  connect_start_ms = millis();
  ss = SS_CONNECT;
}

static void ss_render_connect()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 62, "Connecting...");
  u8g2->setFont(u8g2_font_7x14_tf);
  char buf[80];
  snprintf(buf, sizeof(buf), "%s  (%lus)", pending_ssid.c_str(),
           (unsigned long)((millis() - connect_start_ms) / 1000));
  u8g2->drawStr(LEFT_PAD, 92, buf);
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[Esc] cancel");
  u8g2->sendBuffer();
}

static void ss_tick_connect()
{
  // The C6 has the join request; watch the cached status (refreshed ~every 3s by
  // c6_status_poll) for the C6 to associate with our SSID. The C6 stored the
  // network on connect, so no S3-side save is needed.
  const c6_status_t *cs = c6_status_cached();
  if (net_link_up() && cs->wifi_up && strcmp(cs->ssid, pending_ssid.c_str()) == 0) {
    result_line1 = "Connected!";
    result_line2 = String("IP: ") + cs->ip;
    ss = SS_RESULT;
    return;
  }
  if (millis() - connect_start_ms > 25000) {
    result_line1 = "Connect failed";
    result_line2 = "C6 did not associate";
    ss = SS_RESULT;
  }
}

static void ss_render_result()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 62, result_line1.c_str());
  u8g2->setFont(u8g2_font_7x14_tf);
  u8g2->drawStr(LEFT_PAD, 92, result_line2.c_str());
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[Enter] / [Esc] back");
  u8g2->sendBuffer();
}

// --- Bluetooth settings (SS_BT) ---
static const char *SS_BT_ITEMS[] = { "Device name", "BLE", "Forget pairings" };
static constexpr int SS_BT_N = 3;
static const uint16_t SS_BT_ICONS[] = { 0xF02B, 0xF293, 0xF1F8 };   // tag, bluetooth, trash
static int    bt_menu_sel = 0;
static String bt_name_input;                 // scratch for name editing
static String bt_msg;                        // transient status ("Pairings cleared")
static String ts_key_input;                  // scratch for Tailscale auth-key entry
static uint32_t bt_msg_ms = 0;

static void ss_render_bt()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "Bluetooth");
  u8g2->drawHLine(0, 54, SCREEN_W);

  u8g2->setFont(u8g2_font_7x14_tf);
  int y = 76; char buf[80];
  bool conn = ble_kbd.isConnected();
  const char *st = !bt_enabled ? "off" : (conn ? "connected" : "advertising");
  snprintf(buf, sizeof(buf), "Status: %s", st);
  u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 2;
  snprintf(buf, sizeof(buf), "Name:   %s", bt_devname.c_str());
  u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 2;
  if (bt_msg.length() && millis() - bt_msg_ms < 3000) {
    u8g2->drawStr(LEFT_PAD, y, bt_msg.c_str());
  }
  y += ROW_H + 2;

  u8g2->drawHLine(0, y + 2, SCREEN_W); y += 26;
  for (int i = 0; i < SS_BT_N; i++) {
    char label[40];
    if (i == 1) snprintf(label, sizeof(label), "BLE: %s", bt_enabled ? "on" : "off");
    else        snprintf(label, sizeof(label), "%s", SS_BT_ITEMS[i]);
    draw_menu_row(y, 24, i == bt_menu_sel, SS_BT_ICONS[i], label);
    y += 28;
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[up/dn] nav  [Enter] ok  [Esc] back");
  u8g2->sendBuffer();
}

static void ss_render_bt_name()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "Device name");
  u8g2->drawHLine(0, 54, SCREEN_W);

  u8g2->setFont(u8g2_font_7x14_tf);
  u8g2->drawStr(LEFT_PAD, 90, "name:");
  String vis = bt_name_input;
  int max_input = (SCREEN_W - 2 * LEFT_PAD - 6 * COL_W) / COL_W;
  if ((int)vis.length() > max_input) vis = vis.substring(vis.length() - max_input);
  u8g2->drawStr(LEFT_PAD + 6 * COL_W, 90, vis.c_str());
  if ((millis() / 500) % 2) {
    int cx = LEFT_PAD + (6 + (int)vis.length()) * COL_W;
    u8g2->drawStr(cx, 90, "_");
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[Enter] save   [Esc] cancel");
  u8g2->sendBuffer();
}

bool settings_key(uint8_t k)
{
  switch (ss) {
    case SS_MAIN:
      if ((k == KEY_UP || k == KEY_WHEEL_UP))   { main_sel = (main_sel - 1 + SS_MAIN_N) % SS_MAIN_N; return true; }
      if ((k == KEY_DOWN || k == KEY_WHEEL_DOWN)) { main_sel = (main_sel + 1) % SS_MAIN_N; return true; }
      if (k == KEY_ENTER) {
        switch (main_sel) {
          case 0: network_sel = 0; ss = SS_NETWORK; return true;
          case 1: screen_sel = 0;  ss = SS_SCREEN;  return true;
          case 2: sound_sel = 0;   ss = SS_SOUND;   return true;
          case 3: system_sel = 0;  ss = SS_SYSTEM;  return true;
          case 4: about_scroll = 0; ss = SS_ABOUT;  return true;

        }
      }
      return false;                              // Esc → launcher
    case SS_NETWORK:
      if ((k == KEY_UP || k == KEY_WHEEL_UP))   { network_sel = (network_sel - 1 + SS_NETWORK_N) % SS_NETWORK_N; return true; }
      if ((k == KEY_DOWN || k == KEY_WHEEL_DOWN)) { network_sel = (network_sel + 1) % SS_NETWORK_N; return true; }
      if (k == KEY_ENTER) {
        switch (network_sel) {
          case 0: wifi_sel = 0; c6_refresh_known(); ss = SS_WIFI; return true;
          case 1:                  ss = SS_VPN;  return true;
          case 2: bt_menu_sel = 0; ss = SS_BT;   return true;
        }
      }
      if (k == CK_ESC) { ss = SS_MAIN; }
      return true;
    case SS_ABOUT:
      if ((k == KEY_UP || k == KEY_WHEEL_UP))   { if (about_scroll > 0) about_scroll--; return true; }
      if ((k == KEY_DOWN || k == KEY_WHEEL_DOWN)) { about_scroll++; return true; }   // clamped in the renderer
      if (k == CK_ESC)   { ss = SS_MAIN; }
      return true;
    case SS_SYSTEM:
      if ((k == KEY_UP || k == KEY_WHEEL_UP))   { system_sel = (system_sel - 1 + SS_SYSTEM_N) % SS_SYSTEM_N; return true; }
      if ((k == KEY_DOWN || k == KEY_WHEEL_DOWN)) { system_sel = (system_sel + 1) % SS_SYSTEM_N; return true; }
      if (k == KEY_ENTER) {
        switch (system_sel) {
          case 0: ss = SS_SENSORS; return true;
          case 1: ss = SS_BATTERY; return true;
          case 2: ss = SS_TZ;      return true;
        }
      }
      if (k == CK_ESC) { ss = SS_MAIN; }
      return true;
    case SS_SCREEN:
      if ((k == KEY_UP || k == KEY_WHEEL_UP))   { screen_sel = (screen_sel - 1 + SS_SCREEN_N) % SS_SCREEN_N; return true; }
      if ((k == KEY_DOWN || k == KEY_WHEEL_DOWN)) { screen_sel = (screen_sel + 1) % SS_SCREEN_N; return true; }
      if (k == KEY_ENTER) {
        switch (screen_sel) {
          case 0: theme_saved = theme_dark; ss = SS_THEME; return true;
          case 1:                           ss = SS_FONT;  return true;
          case 2:                           ss = SS_SLEEP; return true;
          case 3: dim_saved = dim_n;        ss = SS_DIM;   return true;
        }
      }
      if (k == CK_ESC) { ss = SS_MAIN; }
      return true;
    case SS_DIM:
      // Left = denser (down to 2 = ~50%), Right = lighter (up to 8), one more Left
      // past 2 turns it Off. Enter saves, Esc reverts. Live preview in ss_render_dim.
      if (k == KEY_LEFT)  { if (dim_n == 0) dim_n = 2; else if (dim_n > 2) dim_n--; else dim_n = 0; }
      if (k == KEY_RIGHT) { if (dim_n == 0) dim_n = 2; else if (dim_n < 8) dim_n++; }
      if (k == KEY_ENTER) { dim_save(); ss = SS_SCREEN; }
      if (k == CK_ESC)    { dim_n = dim_saved; ss = SS_SCREEN; }
      return true;
    case SS_THEME:
      // Up = Dark (top row), Down = Light — apply live so it previews instantly.
      if ((k == KEY_UP || k == KEY_WHEEL_UP)   && !theme_dark) { theme_dark = true;  theme_apply(); }
      if ((k == KEY_DOWN || k == KEY_WHEEL_DOWN) &&  theme_dark) { theme_dark = false; theme_apply(); }
      if (k == KEY_ENTER) { theme_save(); ss = SS_SCREEN; }
      if (k == CK_ESC)    { theme_dark = theme_saved; theme_apply(); ss = SS_SCREEN; }
      return true;
    case SS_SENSORS:
      if (k == KEY_ENTER) { sysmon_sb = !sysmon_sb; sysmon_sb_save(); }
      if (k == CK_ESC)    { ss = SS_SYSTEM; }
      return true;
    case SS_BATTERY:
      // Left/Right nudge the calibration scale; Enter saves, Esc reverts.
      if (k == KEY_LEFT  && bat_cal > 0.80f) { bat_cal -= 0.005f; battery_sample(); }
      if (k == KEY_RIGHT && bat_cal < 1.20f) { bat_cal += 0.005f; battery_sample(); }
      if (k == KEY_ENTER) { bat_cfg_save(); ss = SS_SYSTEM; }
      if (k == CK_ESC)    { bat_cfg_load(); battery_sample(); ss = SS_SYSTEM; }
      return true;
    case SS_SLEEP: {
      // Left/Right change the light-sleep timeout in 30s steps; Enter saves.
      if (k == KEY_LEFT)  { pwr_light_s = (pwr_light_s >= 30) ? pwr_light_s - 30 : 0; }
      if (k == KEY_RIGHT) { pwr_light_s = (pwr_light_s + 30 <= 900) ? pwr_light_s + 30 : 900; }
      if (k == KEY_ENTER) { pwr_cfg_save(); ss = SS_SCREEN; }
      if (k == CK_ESC)    { pwr_cfg_load(); ss = SS_SCREEN; }
      return true;
    }
    case SS_SOUND:
      if ((k == KEY_UP || k == KEY_WHEEL_UP) || (k == KEY_DOWN || k == KEY_WHEEL_DOWN)) { sound_sel ^= 1; return true; }
      if (sound_sel == 0) {                       // Enabled toggle
        if (k == KEY_LEFT || k == KEY_RIGHT) { audio_set_enabled(!audio_enabled()); return true; }
      } else {                                    // Volume +/- 10
        if (k == KEY_LEFT)  { audio_set_volume(audio_volume() - 10); return true; }
        if (k == KEY_RIGHT) { audio_set_volume(audio_volume() + 10); return true; }
      }
      if (k == KEY_ENTER || k == 0x09) { audio_notify(NOTIFY_BELL); return true; }  // Enter/Tab = test beep
      if (k == CK_ESC) { ss = SS_MAIN; return true; }
      return true;
    case SS_TZ:
      if ((k == KEY_UP || k == KEY_WHEEL_UP)   && tz_sel > 0)        tz_sel--;
      if ((k == KEY_DOWN || k == KEY_WHEEL_DOWN) && tz_sel < TZ_N - 1) tz_sel++;
      if (k == KEY_ENTER) { tz_apply(tz_sel); tz_save(); ss = SS_SYSTEM; }
      if (k == CK_ESC)   { ss = SS_SYSTEM; }
      return true;
    case SS_FONT:
      if ((k == KEY_UP || k == KEY_WHEEL_UP)   && term_font_sel > 0)               term_font_sel--;
      if ((k == KEY_DOWN || k == KEY_WHEEL_DOWN) && term_font_sel < TERM_FONT_N - 1) term_font_sel++;
      if (k == KEY_ENTER) { term_font_save(); deck_fire_term_font_cb(); ss = SS_SCREEN; }
      if (k == CK_ESC)   { ss = SS_SCREEN; }
      return true;
    case SS_WIFI:
      if ((k == KEY_UP || k == KEY_WHEEL_UP))   { wifi_sel = (wifi_sel - 1 + SS_WIFI_N) % SS_WIFI_N; }
      if ((k == KEY_DOWN || k == KEY_WHEEL_DOWN)) { wifi_sel = (wifi_sel + 1) % SS_WIFI_N; }
      if (k == KEY_ENTER) {
        if (wifi_sel == 0) start_scan();
        else if (wifi_sel == 1) { known_sel = 0; c6_refresh_known(); ss = SS_KNOWN; }
        else                    { ss = SS_NETWORK; }
      }
      if (k == CK_ESC) { ss = SS_NETWORK; }
      return true;
    case SS_VPN:   // Tailscale status + toggle (toggle goes to the C6)
      if (k == KEY_ENTER)        { bool on = !ts_is_enabled(); ts_set_enabled(on); }
      if (k == 'e' || k == 'E')  { ts_key_input = ""; ss = SS_TS_KEY; }
      if (k == CK_ESC)           { ss = SS_NETWORK; }
      return true;
    case SS_TS_KEY:   // auth-key text entry
      if (k == KEY_BKSP || k == 0x7F) {
        if (ts_key_input.length() > 0) ts_key_input.remove(ts_key_input.length() - 1);
      } else if (k == KEY_ENTER) {
        if (ts_key_input.length() > 0) {
          bool sent = ts_set_authkey(ts_key_input.c_str());
          ts_key_sync_pending = !sent;
        }
        ss = SS_VPN;
      } else if (k == CK_ESC) {
        ss = SS_VPN;
      } else if (k >= 32 && k < 127 && ts_key_input.length() < 160) {
        ts_key_input += (char)k;
      }
      return true;
    case SS_KNOWN:
      if ((k == KEY_UP || k == KEY_WHEEL_UP) && known_sel > 0) { known_sel--; }
      if ((k == KEY_DOWN || k == KEY_WHEEL_DOWN) && known_sel < c6_known_n - 1) { known_sel++; }
      if (k == KEY_ENTER && c6_known_n > 0) {
        // Reconnect a saved network from the Known screen: the C6 keeps its
        // stored credential (c6_connect with pass omitted), so no password entry.
        pending_ssid = c6_known_ssids[known_sel];
        connect_use_stored = true;
        pass_input = ""; pass_show = false;
        start_connect();
        return true;
      }
      if ((k == KEY_BKSP || k == 0x7F) && c6_known_n > 0) {
        c6_forget(c6_known_ssids[known_sel]);   // the C6 drops it + disconnects if active
        c6_refresh_known();
        if (known_sel >= c6_known_n) known_sel = max(0, c6_known_n - 1);
      }
      if (k == CK_ESC) { ss = SS_WIFI; }
      return true;
    case SS_SCAN:
      if (k == CK_ESC) { ss = SS_WIFI; return true; }
      return true;
    case SS_PICK: {
      int n = scan_n;
      if ((k == KEY_UP || k == KEY_WHEEL_UP) && scan_pick > 0) { scan_pick--; }
      if ((k == KEY_DOWN || k == KEY_WHEEL_DOWN) && n > 0 && scan_pick < n - 1) { scan_pick++; }
      if (k == KEY_ENTER && n > 0) {
        pending_ssid = scan_nets[scan_pick].ssid;
        if (scan_nets[scan_pick].known) {
          // Known on the C6 — reconnect without re-entering the password; the C6
          // keeps its stored credential (c6_connect with pass omitted).
          connect_use_stored = true;
          pass_input = ""; pass_show = false;
          start_connect();
        } else {
          connect_use_stored = false;
          pass_input = ""; pass_show = false;
          ss = SS_PASS;
        }
      }
      if (k == 'r' || k == 'R') { start_scan(); }
      if (k == CK_ESC) { ss = SS_WIFI; }
      return true;
    }
    case SS_PASS:
      if (k == KEY_BKSP || k == 0x7F) {
        if (pass_input.length() > 0) pass_input.remove(pass_input.length() - 1);
      } else if (k == KEY_ENTER) {
        connect_use_stored = false;   // new/typed password
        start_connect();
      } else if (k == KEY_LEFT) {
        pass_show = !pass_show;
      } else if (k == CK_ESC) {
        ss = SS_PICK;
      } else if (k >= 32 && k < 127) {
        pass_input += (char)k;
      }
      return true;
    case SS_CONNECT:
      // The join is running on the C6; cancelling just leaves the screen (the C6
      // keeps its own connect/reconnect policy).
      if (k == CK_ESC) { ss = SS_WIFI; }
      return true;
    case SS_RESULT:
      if (k == KEY_ENTER || k == CK_ESC) { ss = SS_WIFI; }
      return true;
    case SS_BT:
      if ((k == KEY_UP || k == KEY_WHEEL_UP))   { bt_menu_sel = (bt_menu_sel - 1 + SS_BT_N) % SS_BT_N; }
      if ((k == KEY_DOWN || k == KEY_WHEEL_DOWN)) { bt_menu_sel = (bt_menu_sel + 1) % SS_BT_N; }
      if (k == KEY_ENTER) {
        if (bt_menu_sel == 0) {                 // edit device name
          bt_name_input = bt_devname; ss = SS_BT_NAME;
        } else if (bt_menu_sel == 1) {          // toggle BLE on/off
          bt_enabled = !bt_enabled; bt_cfg_save();
          if (bt_enabled) bt_ble_start(); else bt_ble_stop();
        } else {                                // forget pairings
          bt_forget_bonds();
          bt_msg = "Pairings cleared"; bt_msg_ms = millis();
        }
      }
      if (k == CK_ESC) { ss = SS_NETWORK; }
      return true;
    case SS_BT_NAME:
      if (k == KEY_BKSP || k == 0x7F) {
        if (bt_name_input.length() > 0) bt_name_input.remove(bt_name_input.length() - 1);
      } else if (k == KEY_ENTER) {
        bt_devname = bt_name_input.length() ? bt_name_input : String("Decker");
        bt_cfg_save();
        bt_ble_stop();                          // re-advertise with the new name on next use
        bt_ble_start();
        ss = SS_BT;
      } else if (k == CK_ESC) {
        ss = SS_BT;
      } else if (k >= 32 && k < 127 && bt_name_input.length() < 24) {
        bt_name_input += (char)k;
      }
      return true;
  }
  return false;
}

// --- Tailscale status + toggle (SS_VPN). Auth key is provisioned over USB serial. ---
static void ss_render_vpn()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "Tailscale");
  u8g2->drawHLine(0, 54, SCREEN_W);

  u8g2->setFont(u8g2_font_7x14_tf);
  int y = 78; char buf[80];

  // Task 5: live state comes from the C6 (it runs the tailnet client); the deck's
  // enabled flag is the local intent. vpn.state ∈ idle|wifi_wait|connecting|
  // registering|connected|reconnecting|error.
  const c6_status_t *cs = c6_status_cached();
  const char *st;
  if      (!net_link_up())         st = "no C6 link";
  else if (!ts_is_enabled())       st = "disabled";
  else if (cs->vpn_state[0])       st = cs->vpn_state;
  else                             st = "connecting...";
  snprintf(buf, sizeof(buf), "Status: %s", st);
  u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 4;

  snprintf(buf, sizeof(buf), "IP:    %s", cs->vpn_ip[0] ? cs->vpn_ip : "-");
  u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 2;
  const char *key_status = ts_key_sync_pending ? "sync pending" :
                           (ts_is_configured() ? "on C6" : "enter with [e]");
  snprintf(buf, sizeof(buf), "Key:   %s", key_status);
  u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 10;

  u8g2->drawHLine(0, y - 8, SCREEN_W);
  draw_menu_row(y + 14, 24, true, ICON_VPN_SHIELD,
                ts_is_enabled() ? "Turn Tailscale off" : "Turn Tailscale on");

  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[Enter] toggle  [e] auth key  [Esc] back");
  u8g2->sendBuffer();
}

// --- About (SS_ABOUT): device identity, build, live stats + a small mascot ---
static void ss_render_about()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "About");
  u8g2->drawHLine(0, 54, SCREEN_W);

  // Mascot in the free bottom-right area (text lines are short + left-aligned).
  deck::draw_mascot(SCREEN_W - deck::MASCOT_W - 10, SCREEN_H - deck::MASCOT_H - 18);

  // Build the info lines once per frame (cheap; live values want the refresh).
  char lines[16][40];
  int n = 0;
  snprintf(lines[n++], 40, "Decker pocket SSH deck");
  snprintf(lines[n++], 40, "Build: %s", __DATE__);
  snprintf(lines[n++], 40, "       %s", __TIME__);
  snprintf(lines[n++], 40, "MCU:   %s", ESP.getChipModel());
  snprintf(lines[n++], 40, "Cores: %d @ %d MHz", ESP.getChipCores(), (int)ESP.getCpuFreqMHz());
  snprintf(lines[n++], 40, "Flash: %d MB", (int)(ESP.getFlashChipSize() / (1024 * 1024)));
  snprintf(lines[n++], 40, "PSRAM: %d MB", (int)(ESP.getPsramSize() / (1024 * 1024)));
  snprintf(lines[n++], 40, "Heap:  %d KB free", (int)(ESP.getFreeHeap() / 1024));
  snprintf(lines[n++], 40, "MAC:   %s", WiFi.macAddress().c_str());   // efuse base MAC
  { const c6_status_t *cs = c6_status_cached();                        // C6's WiFi IP
    if (net_link_up() && cs->wifi_up && cs->ip[0])
      snprintf(lines[n++], 40, "IP:    %s", cs->ip); }
  { uint32_t s = millis() / 1000;
    snprintf(lines[n++], 40, "Uptime:%02u:%02u:%02u", s / 3600, (s / 60) % 60, s % 60); }
  snprintf(lines[n++], 40, "Screen: ST7305 400x300");
  snprintf(lines[n++], 40, "Made with Claude + coffee");

  u8g2->setFont(u8g2_font_7x14_tf);
  int top = 72, row = ROW_H + 2;
  int vis = (SCREEN_H - 12 - top) / row;
  if (about_scroll > n - vis) about_scroll = (n > vis) ? n - vis : 0;  // clamp
  int y = top + ROW_H;
  for (int i = about_scroll; i < n && i < about_scroll + vis; i++) {
    u8g2->drawStr(LEFT_PAD, y, lines[i]);
    y += row;
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 4,
                (n > vis) ? "[up/dn] scroll   [Esc] back" : "[Esc] back");
  u8g2->sendBuffer();
}

// --- Tailscale auth-key entry (SS_TS_KEY) ---
static void ss_render_ts_key()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "Auth key");
  u8g2->drawHLine(0, 54, SCREEN_W);

  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, 78, "tskey-auth-...");
  // Show the tail of the key (it's long); scroll as it grows.
  u8g2->setFont(u8g2_font_7x14_tf);
  String vis = ts_key_input;
  int max_input = (SCREEN_W - 2 * LEFT_PAD) / COL_W;
  if ((int)vis.length() > max_input) vis = vis.substring(vis.length() - max_input);
  u8g2->drawStr(LEFT_PAD, 104, vis.c_str());
  if ((millis() / 500) % 2) {
    int cx = LEFT_PAD + (int)vis.length() * COL_W;
    u8g2->drawStr(cx, 104, "_");
  }
  char cnt[24]; snprintf(cnt, sizeof(cnt), "%d chars", (int)ts_key_input.length());
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, 128, cnt);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[Enter] save   [Esc] cancel");
  u8g2->sendBuffer();
}

void settings_render()
{
  // async scan/connect state ticks each render
  if (ss == SS_SCAN)    ss_tick_scan();
  if (ss == SS_CONNECT) ss_tick_connect();

  switch (ss) {
    case SS_MAIN:    ss_render_main();    break;
    case SS_NETWORK: ss_render_network(); break;
    case SS_SYSTEM:  ss_render_system();  break;
    case SS_SOUND:   ss_render_sound();   break;
    case SS_SCREEN:  ss_render_screen();  break;
    case SS_THEME:   ss_render_theme();   break;
    case SS_SENSORS: ss_render_sensors(); break;
    case SS_BATTERY: ss_render_battery(); break;
    case SS_SLEEP:   ss_render_sleep();   break;
    case SS_DIM:     ss_render_dim();     break;
    case SS_TZ:      ss_render_tz();      break;
    case SS_FONT:    ss_render_font();    break;
    case SS_WIFI:    ss_render_wifi();    break;
    case SS_VPN:     ss_render_vpn();     break;
    case SS_ABOUT:   ss_render_about();   break;
    case SS_SCAN:    ss_render_scanning();break;
    case SS_PICK:    ss_render_pick();    break;
    case SS_KNOWN:   ss_render_known();   break;
    case SS_PASS:    ss_render_pass();    break;
    case SS_CONNECT: ss_render_connect(); break;
    case SS_RESULT:  ss_render_result();  break;
    case SS_BT:      ss_render_bt();      break;
    case SS_BT_NAME: ss_render_bt_name(); break;
    case SS_TS_KEY:  ss_render_ts_key();  break;
  }
}

bool deck_settings_busy()
{
  return ss == SS_SCAN || ss == SS_PICK || ss == SS_PASS || ss == SS_CONNECT || ss == SS_RESULT;
}

App settings_app = { "Settings", "wifi + sensors + uptime", 0xF013, 100,
                      settings_enter, settings_key, settings_render };
REGISTER_APP(settings_app);
