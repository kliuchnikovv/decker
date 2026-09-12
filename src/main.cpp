// RLCD Deck — launcher + Terminal + Settings (with WiFi setup).
// Screen 400x300 (U8G2_R1). Keyboard CardKB @ 0x5F on I2C 13/14.
// Esc (0x1B) always steps back one level; Enter drills in.

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <WiFiMulti.h>
#include <time.h>
#include <Preferences.h>
#include <libssh_esp32.h>
#include <libssh/libssh.h>
#include <BleKeyboard.h>          // BLE HID keyboard mode (USE_NIMBLE from build_flags)
#include <NimBLEDevice.h>         // for deleteAllBonds() (clear pairings)
#include <WireGuard-ESP32.h>      // WireGuard VPN client (single-peer tunnel to the hub)
#include "ST7305_U8g2.h"

// ---------- pins ----------
#define RLCD_SCK_PIN 11
#define RLCD_MOSI_PIN 12
#define RLCD_DC_PIN 5
#define RLCD_CS_PIN 40
#define RLCD_RST_PIN 41

#define I2C_SDA 13
#define I2C_SCL 14
#define CARDKB_ADDR 0x5F
#define SHTC3_ADDR 0x70

// ---------- screen ----------
static constexpr int SCREEN_W = 400;
static constexpr int SCREEN_H = 300;
static constexpr int COL_W = 7;
static constexpr int ROW_H = 14;
static constexpr int LEFT_PAD = 6;

static ST7305_U8g2 lcd(RLCD_SCK_PIN, RLCD_MOSI_PIN, RLCD_DC_PIN, RLCD_CS_PIN, RLCD_RST_PIN);
static U8G2 *u8g2 = nullptr;

extern "C" const uint8_t u8g2_font_nerd15_tf[];

static constexpr int STATUS_H = 18;
static void draw_status_bar();
static bool ctrl_sticky = false;      // armed Ctrl for next key (shown in status bar)
static bool shift_sticky = false;     // armed Shift for next key (shown in status bar)

// Forward decls for the font picker (needed by Settings handlers before real defs).
static void term_apply_font(int idx);
static void term_font_save();
extern int  term_font_sel;
extern const int TERM_FONT_N;
struct TermFont { const uint8_t *font; int w; int h; const char *name; };
extern const TermFont TERM_FONTS[];

// ---------- key bindings ----------
static constexpr uint8_t CK_ESC    = 0x1B;   // CardKB Esc (ASCII). NB: BleKeyboard.h has its own KEY_ESC=0xB1.
static constexpr uint8_t KEY_ENTER = 0x0D;
static constexpr uint8_t KEY_BKSP  = 0x08;
static constexpr uint8_t KEY_LEFT  = 0xB4;
static constexpr uint8_t KEY_UP    = 0xB5;
static constexpr uint8_t KEY_DOWN  = 0xB6;
static constexpr uint8_t KEY_RIGHT = 0xB7;
static constexpr uint32_t KEY_DBL_MS = 350;   // double-tap window for Tab/Space modifiers

// ---------- app interface ----------
struct App {
  const char *name;
  const char *tagline;
  uint16_t icon;                   // nerd-font codepoint (0 = none)
  void (*enter)();
  bool (*handle_key)(uint8_t k);
  void (*render)();
};

// ---------- NVS: list of known wifi networks ----------
static constexpr int WIFI_MAX_KNOWN = 8;
struct WifiEntry { String ssid; String pass; };
static WifiEntry known[WIFI_MAX_KNOWN];
static int known_count = 0;
static Preferences prefs;
static WiFiMulti wifi_multi;
static bool wifi_multi_dirty = true;

// ---------- BLE HID keyboard: shared state (typing app + Settings both touch it) ----------
static BleKeyboard ble_kbd("RLCD Deck", "DIY", 100);
static bool   ble_inited = false;
static String bt_devname = "RLCD Deck";   // advertised name (editable in Settings)
static bool   bt_enabled = true;          // master on/off for BLE advertising

static void bt_cfg_load()
{
  prefs.begin("settings", true);
  bt_devname = prefs.getString("btname", "RLCD Deck");
  bt_enabled = prefs.getUChar("bten", 1) != 0;
  prefs.end();
  if (bt_devname.length() == 0) bt_devname = "RLCD Deck";
}
static void bt_cfg_save()
{
  prefs.begin("settings", false);
  prefs.putString("btname", bt_devname);
  prefs.putUChar("bten", bt_enabled ? 1 : 0);
  prefs.end();
}
static void bt_ble_stop()                 // fully stop the stack (frees the radio)
{
  if (ble_inited) { ble_kbd.end(); ble_inited = false; }
}
static void bt_ble_start()                // (re)start advertising with the current name
{
  if (!bt_enabled) return;
  if (!ble_inited) { ble_kbd.setName(bt_devname.c_str()); ble_kbd.begin(); ble_inited = true; }
}
static void bt_forget_bonds()             // clear stored pairings (bonds)
{
  bt_ble_start();                         // NimBLE must be up to touch the bond store
  if (ble_inited) NimBLEDevice::deleteAllBonds();
}

static void wifi_persist()
{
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
static void wifi_load_all()
{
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
static void wifi_add_or_update(const String &ssid, const String &pass)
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
static void wifi_remove(int index)
{
  if (index < 0 || index >= known_count) return;
  for (int i = index + 1; i < known_count; i++) known[i - 1] = known[i];
  known_count--;
  wifi_persist();
}
static int wifi_known_index(const String &ssid)
{
  for (int i = 0; i < known_count; i++) if (known[i].ssid == ssid) return i;
  return -1;
}

static void wifi_rebuild_multi()
{
  // WiFiMulti has no clear() — reconstruct in place.
  wifi_multi = WiFiMulti();
  for (int i = 0; i < known_count; i++) {
    wifi_multi.addAP(known[i].ssid.c_str(), known[i].pass.c_str());
  }
  wifi_multi_dirty = false;
}

// ============================================================================
//   WIREGUARD VPN  (single-peer tunnel to a public hub — see CLAUDE.md §4)
//   Home is behind CGNAT (GigaCube), so both ends only dial out; a public
//   WG hub (Oracle Free Tier) is the rendezvous. The deck dials the hub and
//   reaches the Mac at its WG address. Keys are provisioned over USB serial
//   ("wg set ..."), not the CardKB — 44-char base64 is unusable by hand.
// ============================================================================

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

struct WgConf {
  bool     enabled  = false;
  String   priv;                 // deck private key (base64)
  String   pub;                  // hub public key (base64)
  String   endpoint;             // hub host / public IP
  uint16_t port     = 51820;
  String   local_ip = WG_DEF_IP; // deck's address inside the WG net
};
static WgConf     wg_conf;
static WireGuard  wg;
static bool       wg_up = false;

static bool wg_configured()
{
  return wg_conf.priv.length() && wg_conf.pub.length() && wg_conf.endpoint.length();
}

static void wg_load()
{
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

static void wg_save()
{
  prefs.begin("wg", false);
  prefs.putBool("en", wg_conf.enabled);
  prefs.putString("priv", wg_conf.priv);
  prefs.putString("pub",  wg_conf.pub);
  prefs.putString("ep",   wg_conf.endpoint);
  prefs.putUShort("port", wg_conf.port);
  prefs.putString("ip",   wg_conf.local_ip);
  prefs.end();
}

static void wg_teardown()
{
  if (wg_up || wg.is_initialized()) {
    wg.end();
    wg_up = false;
    Serial.println("[wg] down");
  }
}

// Idempotent: bring the tunnel up once WiFi and wall-clock are ready.
// Order matters — WG's handshake carries a tai64n timestamp, so we wait for NTP.
static void wg_ensure()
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

static void wg_serial_poll()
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

// ============================================================================
//   TERMINAL APP
// ============================================================================

static constexpr int TERM_MAX_COLS = (SCREEN_W - 2 * LEFT_PAD) / COL_W;
static constexpr int TERM_TOP      = 22;
static constexpr int TERM_PROMPT_H = ROW_H + 6;
static constexpr int TERM_BOTTOM   = SCREEN_H - TERM_PROMPT_H - 4;
static constexpr int TERM_VIS_ROWS = (TERM_BOTTOM - TERM_TOP) / ROW_H;
static constexpr int TERM_HISTORY  = 200;

static String term_history[TERM_HISTORY];
static int    term_count = 0;
static int    term_scroll = 0;
static String term_input;

static void term_push(const String &line)
{
  int start = 0;
  while (start < (int)line.length()) {
    int len = min(TERM_MAX_COLS, (int)line.length() - start);
    term_history[term_count % TERM_HISTORY] = line.substring(start, start + len);
    term_count++;
    start += len;
  }
  if (line.length() == 0) {
    term_history[term_count % TERM_HISTORY] = "";
    term_count++;
  }
}
static void term_pushc(const char *s) { term_push(String(s)); }

static void terminal_enter()
{
  if (term_count == 0) {
    term_pushc("RLCD DECK - terminal");
    term_pushc("Esc = back to launcher");
    term_pushc("");
  }
  term_scroll = 0;
}
static bool terminal_key(uint8_t k)
{
  if (k == KEY_UP) {
    int max_off = max(0, term_count - TERM_VIS_ROWS);
    if (term_scroll < max_off) term_scroll++;
    return false;
  }
  if (k == KEY_DOWN) { if (term_scroll > 0) term_scroll--; return false; }
  if (k == KEY_BKSP || k == 0x7F) {
    if (term_input.length() > 0) term_input.remove(term_input.length() - 1);
    term_scroll = 0; return false;
  }
  if (k == KEY_ENTER || k == 0x0A) {
    term_push(String("> ") + term_input);
    term_input = ""; term_scroll = 0; return false;
  }
  if (k >= 32 && k < 127) { term_input += (char)k; term_scroll = 0; }
  return false;
}
static void terminal_render()
{
  u8g2->clearBuffer();
  u8g2->setDrawColor(1);
  draw_status_bar();
  u8g2->setFont(u8g2_font_7x14_tf);

  int bottom = term_count - 1 - term_scroll;
  int top = bottom - TERM_VIS_ROWS + 1;
  if (top < 0) top = 0;

  int y = TERM_TOP + ROW_H;
  for (int ln = top; ln <= bottom; ln++) {
    if (ln >= 0 && ln < term_count)
      u8g2->drawStr(LEFT_PAD, y, term_history[ln % TERM_HISTORY].c_str());
    y += ROW_H;
  }

  int div_y = SCREEN_H - TERM_PROMPT_H - 2;
  u8g2->drawHLine(0, div_y, SCREEN_W);
  if (term_scroll > 0) {
    char ind[24];
    snprintf(ind, sizeof(ind), "[-%d]", term_scroll);
    int w = u8g2->getStrWidth(ind);
    u8g2->drawStr(SCREEN_W - w - LEFT_PAD, div_y - 2, ind);
  }

  int py = SCREEN_H - 6;
  u8g2->drawStr(LEFT_PAD, py, "> ");
  String vis = term_input;
  int max_input = TERM_MAX_COLS - 2;
  if ((int)vis.length() > max_input) vis = vis.substring(vis.length() - max_input);
  u8g2->drawStr(LEFT_PAD + 2 * COL_W, py, vis.c_str());
  if ((millis() / 500) % 2) {
    int cx = LEFT_PAD + (2 + (int)vis.length()) * COL_W;
    u8g2->drawStr(cx, py, "_");
  }
  u8g2->sendBuffer();
}

// ============================================================================
//   SETTINGS APP with WiFi setup state machine
// ============================================================================

enum SettState { SS_MAIN, SS_WIFI, SS_VPN, SS_SENSORS, SS_TZ, SS_FONT, SS_SCAN, SS_PICK, SS_PASS, SS_CONNECT, SS_RESULT, SS_KNOWN, SS_BT, SS_BT_NAME };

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

static void tz_apply(int idx)
{
  if (idx < 0 || idx >= TZ_N) idx = 0;
  configTime(TZ_ENTRIES[idx].offset_s, 0, "pool.ntp.org", "time.google.com");
}
static void tz_load()
{
  prefs.begin("settings", true);
  tz_sel = prefs.getUChar("tz", 3);
  prefs.end();
  if (tz_sel < 0 || tz_sel >= TZ_N) tz_sel = 3;
}
static void tz_save()
{
  prefs.begin("settings", false);
  prefs.putUChar("tz", (uint8_t)tz_sel);
  prefs.end();
}

// term_apply_font / term_font_load / term_font_save are defined lower down,
// after the TERM_FONTS array declaration and ssh_pty_resize_current().
static void term_font_load();
static SettState ss = SS_MAIN;

// sensor cache
static float sett_temp_c = NAN, sett_hum = NAN;
static uint32_t sett_last_sensor_ms = 0;

// scan state
static int  scan_start_ms = 0;
static int  scan_pick = 0;
static int  scan_top  = 0;  // top visible index

// password entry
static String pass_input;
static String pending_ssid;
static bool   pass_show = false;

// connect / result
static uint32_t connect_start_ms = 0;
static String result_line1, result_line2;

static void shtc3_read()
{
  Wire.beginTransmission(SHTC3_ADDR);
  Wire.write(0x35); Wire.write(0x17); Wire.endTransmission();
  delay(1);
  Wire.beginTransmission(SHTC3_ADDR);
  Wire.write(0x78); Wire.write(0x66); Wire.endTransmission();
  delay(5);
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

static void settings_enter() { ss = SS_MAIN; sett_last_sensor_ms = 0; }

// --- Settings top-level menu (SS_MAIN) ---
static const char *SS_MAIN_ITEMS[]    = { "WiFi",   "VPN",   "Bluetooth", "Sensors", "Time zone", "Font",  "About" };
static const uint16_t SS_MAIN_ICONS[] = { 0xF1EB,   0xF023,  0xF293,      0xF2C9,    0xF017,      0xF031,  0xF05A };
static constexpr int SS_MAIN_N = 7;
static int main_sel = 0;

// Draw a menu row: optional icon + label; invert-selected background.
static void draw_menu_row(int y, int row_h, bool sel, uint16_t icon, const char *label)
{
  if (sel) {
    u8g2->setDrawColor(1);
    u8g2->drawBox(0, y - (row_h - 6), SCREEN_W, row_h);
    u8g2->setDrawColor(0);
  }
  if (icon) {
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
  int y = 90;
  int row_h = 26;
  for (int i = 0; i < SS_MAIN_N; i++) {
    draw_menu_row(y, row_h, i == main_sel, SS_MAIN_ICONS[i], SS_MAIN_ITEMS[i]);
    y += 32;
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
    u8g2->setFont(u8g2_font_nerd15_tf);
    u8g2->drawGlyph(LEFT_PAD, y, icon);
    u8g2->setFont(u8g2_font_7x14_tf);
    u8g2->drawStr(LEFT_PAD + 24, y, text);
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
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[Esc] back");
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
  bool ok = (WiFi.status() == WL_CONNECTED);
  snprintf(buf, sizeof(buf), "Status: %s", ok ? "connected" : "not connected");
  u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 2;
  if (ok) {
    snprintf(buf, sizeof(buf), "SSID:   %s", WiFi.SSID().c_str());
    u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 2;
    snprintf(buf, sizeof(buf), "IP:     %s", WiFi.localIP().toString().c_str());
    u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 2;
    snprintf(buf, sizeof(buf), "RSSI:   %ld dBm", (long)WiFi.RSSI());
    u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 2;
  } else {
    snprintf(buf, sizeof(buf), "Known:  %d saved", known_count);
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
  if (known_count == 0) {
    u8g2->drawStr(LEFT_PAD, 82, "(no saved networks)");
  } else {
    if (known_sel >= known_count) known_sel = known_count - 1;
    int y = 76;
    for (int i = 0; i < known_count; i++) {
      char line[80];
      const char *cur = (WiFi.status() == WL_CONNECTED &&
                         WiFi.SSID() == known[i].ssid) ? "*" : " ";
      snprintf(line, sizeof(line), "%s%s %s",
               (i == known_sel) ? ">" : " ", cur, known[i].ssid.c_str());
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
  WiFi.scanDelete();
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false, true);
  delay(50);
  scan_start_ms = millis();
  // async, show_hidden=false, passive=false, per-channel ms=500
  WiFi.scanNetworks(true, false, false, 500);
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
  int16_t n = WiFi.scanComplete();
  // guard: give the driver at least ~1.5s before believing a negative result.
  if (millis() - scan_start_ms < 1500 && n < 0) return;
  if (n == WIFI_SCAN_RUNNING) return;
  if (n == WIFI_SCAN_FAILED) {
    result_line1 = "Scan failed";
    result_line2 = "check WiFi radio";
    ss = SS_RESULT; return;
  }
  if (n == 0) {
    result_line1 = "No networks found";
    result_line2 = "";
    ss = SS_RESULT; return;
  }
  ss = SS_PICK;
}

static void ss_render_pick()
{
  int n = WiFi.scanComplete();
  if (n < 0) { ss = SS_SCAN; return; }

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
    bool is_known      = wifi_known_index(WiFi.SSID(i)) >= 0;
    const char *saved  = is_known ? "*" : " ";
    char line[80];
    snprintf(line, sizeof(line), "%s%s %-23s %3ld  %s",
             cur, saved, WiFi.SSID(i).c_str(),
             (long)WiFi.RSSI(i),
             (WiFi.encryptionType(i) == WIFI_AUTH_OPEN) ? "open" : "psk");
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
    u8g2->drawStr(cx, 90, "_");
  }

  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8,
                pass_show ? "[Left] hide   [Enter] connect   [Esc] back"
                          : "[Left] show   [Enter] connect   [Esc] back");
  u8g2->sendBuffer();
}

static void start_connect()
{
  WiFi.disconnect(false, true);
  WiFi.begin(pending_ssid.c_str(), pass_input.c_str());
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
  wl_status_t st = WiFi.status();
  if (st == WL_CONNECTED) {
    wifi_add_or_update(pending_ssid, pass_input);
    result_line1 = "Connected!";
    result_line2 = String("IP: ") + WiFi.localIP().toString();
    ss = SS_RESULT;
    return;
  }
  if (millis() - connect_start_ms > 25000) {
    WiFi.disconnect(false, true);
    result_line1 = "Connect failed";
    char buf[32]; snprintf(buf, sizeof(buf), "status=%d", (int)st);
    result_line2 = String(buf);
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

static bool settings_key(uint8_t k)
{
  switch (ss) {
    case SS_MAIN:
      if (k == KEY_UP)   { main_sel = (main_sel - 1 + SS_MAIN_N) % SS_MAIN_N; return true; }
      if (k == KEY_DOWN) { main_sel = (main_sel + 1) % SS_MAIN_N; return true; }
      if (k == KEY_ENTER) {
        switch (main_sel) {
          case 0: wifi_sel = 0;   ss = SS_WIFI;    return true;
          case 1:                 ss = SS_VPN;     return true;
          case 2: bt_menu_sel = 0; ss = SS_BT;     return true;
          case 3:                 ss = SS_SENSORS; return true;
          case 4:                 ss = SS_TZ;      return true;
          case 5:                 ss = SS_FONT;    return true;
          case 6:                 ss = SS_MAIN;    return true; // "About" placeholder
        }
      }
      return false;                              // Esc → launcher
    case SS_SENSORS:
      if (k == CK_ESC) { ss = SS_MAIN; }
      return true;
    case SS_TZ:
      if (k == KEY_UP   && tz_sel > 0)        tz_sel--;
      if (k == KEY_DOWN && tz_sel < TZ_N - 1) tz_sel++;
      if (k == KEY_ENTER) { tz_apply(tz_sel); tz_save(); ss = SS_MAIN; }
      if (k == CK_ESC)   { ss = SS_MAIN; }
      return true;
    case SS_FONT:
      if (k == KEY_UP   && term_font_sel > 0)               term_font_sel--;
      if (k == KEY_DOWN && term_font_sel < TERM_FONT_N - 1) term_font_sel++;
      if (k == KEY_ENTER) { term_apply_font(term_font_sel); term_font_save(); ss = SS_MAIN; }
      if (k == CK_ESC)   { ss = SS_MAIN; }
      return true;
    case SS_WIFI:
      if (k == KEY_UP)   { wifi_sel = (wifi_sel - 1 + SS_WIFI_N) % SS_WIFI_N; }
      if (k == KEY_DOWN) { wifi_sel = (wifi_sel + 1) % SS_WIFI_N; }
      if (k == KEY_ENTER) {
        if (wifi_sel == 0) start_scan();
        else if (wifi_sel == 1) { known_sel = 0; ss = SS_KNOWN; }
        else                    { ss = SS_MAIN; }
      }
      if (k == CK_ESC) { ss = SS_MAIN; }
      return true;
    case SS_VPN:
      if (k == KEY_ENTER) {
        wg_conf.enabled = !wg_conf.enabled;
        wg_save();
        if (wg_conf.enabled) wg_ensure(); else wg_teardown();
      }
      if (k == CK_ESC) { ss = SS_MAIN; }
      return true;
    case SS_KNOWN:
      if (k == KEY_UP && known_sel > 0) { known_sel--; }
      if (k == KEY_DOWN && known_sel < known_count - 1) { known_sel++; }
      if ((k == KEY_BKSP || k == 0x7F) && known_count > 0) {
        String was = known[known_sel].ssid;
        wifi_remove(known_sel);
        if (known_sel >= known_count) known_sel = max(0, known_count - 1);
        if (WiFi.status() == WL_CONNECTED && WiFi.SSID() == was) {
          WiFi.disconnect(false, true);
        }
      }
      if (k == CK_ESC) { ss = SS_WIFI; }
      return true;
    case SS_SCAN:
      if (k == CK_ESC) { WiFi.scanDelete(); ss = SS_WIFI; return true; }
      return true;
    case SS_PICK: {
      int n = WiFi.scanComplete();
      if (k == KEY_UP && scan_pick > 0) { scan_pick--; }
      if (k == KEY_DOWN && n > 0 && scan_pick < n - 1) { scan_pick++; }
      if (k == KEY_ENTER && n > 0) {
        pending_ssid = WiFi.SSID(scan_pick);
        int ki = wifi_known_index(pending_ssid);
        if (ki >= 0) {
          // Skip password entry — use the saved one.
          pass_input = known[ki].pass;
          pass_show  = false;
          start_connect();
        } else {
          pass_input = ""; pass_show = false;
          ss = SS_PASS;
        }
      }
      if (k == 'r' || k == 'R') { start_scan(); }
      if (k == CK_ESC) { WiFi.scanDelete(); ss = SS_WIFI; }
      return true;
    }
    case SS_PASS:
      if (k == KEY_BKSP || k == 0x7F) {
        if (pass_input.length() > 0) pass_input.remove(pass_input.length() - 1);
      } else if (k == KEY_ENTER) {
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
      if (k == CK_ESC) { WiFi.disconnect(false, true); ss = SS_WIFI; }
      return true;
    case SS_RESULT:
      if (k == KEY_ENTER || k == CK_ESC) { ss = SS_WIFI; }
      return true;
    case SS_BT:
      if (k == KEY_UP)   { bt_menu_sel = (bt_menu_sel - 1 + SS_BT_N) % SS_BT_N; }
      if (k == KEY_DOWN) { bt_menu_sel = (bt_menu_sel + 1) % SS_BT_N; }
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
      if (k == CK_ESC) { ss = SS_MAIN; }
      return true;
    case SS_BT_NAME:
      if (k == KEY_BKSP || k == 0x7F) {
        if (bt_name_input.length() > 0) bt_name_input.remove(bt_name_input.length() - 1);
      } else if (k == KEY_ENTER) {
        bt_devname = bt_name_input.length() ? bt_name_input : String("RLCD Deck");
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

// --- VPN status + toggle (SS_VPN). Keys are provisioned over USB serial. ---
static void ss_render_vpn()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "VPN");
  u8g2->drawHLine(0, 54, SCREEN_W);

  u8g2->setFont(u8g2_font_7x14_tf);
  int y = 78; char buf[80];

  const char *st;
  if      (!wg_conf.enabled)              st = "disabled";
  else if (!wg_configured())              st = "not configured";
  else if (WiFi.status() != WL_CONNECTED) st = "no wifi";
  else if (wg_up)                         st = "up";
  else                                    st = "connecting...";
  snprintf(buf, sizeof(buf), "Status: %s", st);
  u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 4;

  snprintf(buf, sizeof(buf), "Peer:  %s:%u",
           wg_conf.endpoint.length() ? wg_conf.endpoint.c_str() : "(unset)", wg_conf.port);
  u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 2;
  snprintf(buf, sizeof(buf), "Addr:  %s", wg_conf.local_ip.c_str());
  u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 2;
  snprintf(buf, sizeof(buf), "Keys:  %s",
           wg_configured() ? "provisioned" : "via USB: wg set ...");
  u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 10;

  u8g2->drawHLine(0, y - 8, SCREEN_W);
  draw_menu_row(y + 14, 24, true, 0xF023,
                wg_conf.enabled ? "Turn VPN off" : "Turn VPN on");

  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[Enter] toggle  [Esc] back");
  u8g2->sendBuffer();
}

static void settings_render()
{
  // async scan/connect state ticks each render
  if (ss == SS_SCAN)    ss_tick_scan();
  if (ss == SS_CONNECT) ss_tick_connect();

  switch (ss) {
    case SS_MAIN:    ss_render_main();    break;
    case SS_SENSORS: ss_render_sensors(); break;
    case SS_TZ:      ss_render_tz();      break;
    case SS_FONT:    ss_render_font();    break;
    case SS_WIFI:    ss_render_wifi();    break;
    case SS_VPN:     ss_render_vpn();     break;
    case SS_SCAN:    ss_render_scanning();break;
    case SS_PICK:    ss_render_pick();    break;
    case SS_KNOWN:   ss_render_known();   break;
    case SS_PASS:    ss_render_pass();    break;
    case SS_CONNECT: ss_render_connect(); break;
    case SS_RESULT:  ss_render_result();  break;
    case SS_BT:      ss_render_bt();      break;
    case SS_BT_NAME: ss_render_bt_name(); break;
  }
}

// ============================================================================
//   SSH APP
// ============================================================================

static constexpr int SHA_MAX_CONNS = 8;
struct SshConn { String name; String host; String user; String pass; uint16_t port; };
static SshConn sha_conns[SHA_MAX_CONNS];
static int sha_count = 0;

static void sha_persist()
{
  prefs.begin("ssh", false);
  prefs.putUChar("n", (uint8_t)sha_count);
  for (int i = 0; i < sha_count; i++) {
    char k[6];
    snprintf(k, sizeof(k), "n%d", i); prefs.putString(k, sha_conns[i].name);
    snprintf(k, sizeof(k), "h%d", i); prefs.putString(k, sha_conns[i].host);
    snprintf(k, sizeof(k), "u%d", i); prefs.putString(k, sha_conns[i].user);
    snprintf(k, sizeof(k), "w%d", i); prefs.putString(k, sha_conns[i].pass);
    snprintf(k, sizeof(k), "p%d", i); prefs.putUShort(k, sha_conns[i].port);
  }
  for (int i = sha_count; i < SHA_MAX_CONNS; i++) {
    char k[6];
    snprintf(k, sizeof(k), "n%d", i); prefs.remove(k);
    snprintf(k, sizeof(k), "h%d", i); prefs.remove(k);
    snprintf(k, sizeof(k), "u%d", i); prefs.remove(k);
    snprintf(k, sizeof(k), "w%d", i); prefs.remove(k);
    snprintf(k, sizeof(k), "p%d", i); prefs.remove(k);
  }
  prefs.end();
}
static void sha_load_all()
{
  prefs.begin("ssh", true);
  sha_count = prefs.getUChar("n", 0);
  if (sha_count > SHA_MAX_CONNS) sha_count = SHA_MAX_CONNS;
  for (int i = 0; i < sha_count; i++) {
    char k[6];
    snprintf(k, sizeof(k), "n%d", i); sha_conns[i].name = prefs.getString(k, "");
    snprintf(k, sizeof(k), "h%d", i); sha_conns[i].host = prefs.getString(k, "");
    snprintf(k, sizeof(k), "u%d", i); sha_conns[i].user = prefs.getString(k, "");
    snprintf(k, sizeof(k), "w%d", i); sha_conns[i].pass = prefs.getString(k, "");
    snprintf(k, sizeof(k), "p%d", i); sha_conns[i].port = prefs.getUShort(k, 22);
  }
  prefs.end();
}
static void sha_add(const SshConn &c)
{
  // update by name if exists
  for (int i = 0; i < sha_count; i++) {
    if (sha_conns[i].name == c.name) { sha_conns[i] = c; sha_persist(); return; }
  }
  if (sha_count == SHA_MAX_CONNS) {
    for (int i = 1; i < SHA_MAX_CONNS; i++) sha_conns[i - 1] = sha_conns[i];
    sha_count = SHA_MAX_CONNS - 1;
  }
  sha_conns[sha_count++] = c;
  sha_persist();
}
static void sha_erase(int idx)
{
  if (idx < 0 || idx >= sha_count) return;
  for (int i = idx + 1; i < sha_count; i++) sha_conns[i - 1] = sha_conns[i];
  sha_count--;
  sha_persist();
}

// --- state machine ---
enum SshState { SH_LIST, SH_FORM, SH_CONNECTING, SH_SESSION, SH_ERROR };
static SshState sh = SH_LIST;

// list
static int sh_list_sel = 0;

// form (edit / add) — 5 fields, ↑↓ moves cursor between fields, Enter on last submits
enum SshField { F_NAME = 0, F_HOST, F_PORT, F_USER, F_PASS, F_N };
static const char *SH_FIELD_LABEL[F_N] = { "name", "host", "port", "user", "pass" };
static const uint16_t SH_FIELD_ICON[F_N] = { 0xF02B, 0xF0AC, 0xF0E7, 0xF007, 0xF023 };
// tag, globe, bolt (~port), user, lock
static SshConn sh_form;
static int sh_form_field = 0;
static bool sh_form_pass_show = false;
static int sh_form_editing = -1;    // index into sha_conns being edited; -1 = new

// session
static String sh_error_line;

static inline bool cp_is_nerd(uint32_t cp)
{
  return (cp >= 0xE0A0 && cp <= 0xE0BE) || (cp >= 0xF000 && cp <= 0xF2EB);
}

// ---------- 2D VT100-lite terminal ----------
static constexpr int TERM_COLS_MAX = 65;   // 400/6 rounded
// The grid can be taller than the panel (headroom for a future scrollback), but
// we advertise the real visible height to the remote so its UI lays out to what
// the panel actually shows — no empty band, no frame taller than the screen.
static constexpr int TERM_ROWS_MAX = 48;
static int TERM_COLS = 55;
static int TERM_ROWS = 18;                  // logical rows == grid height == PTY rows
static int SSH_VIS_ROWS = 18;              // rows physically shown on the panel
static int term_view_top = 0;              // top logical row currently on screen (window)
static int TERM_CELL_W = 7;
static int TERM_CELL_H = 15;
static const uint8_t *TERM_FONT = u8g2_font_profont15_tf;
static uint32_t term_grid_main[TERM_ROWS_MAX][TERM_COLS_MAX];
static uint32_t term_grid_alt [TERM_ROWS_MAX][TERM_COLS_MAX];
static bool     term_use_alt = false;

extern const uint8_t u8g2_font_6x12_tf[];
extern const uint8_t u8g2_font_7x14_tf[];
extern const uint8_t u8g2_font_profont15_tf[];
extern const uint8_t u8g2_font_9x15_tf[];
extern const uint8_t u8g2_font_10x20_tf[];
const TermFont TERM_FONTS[] = {
  { u8g2_font_6x12_tf,      6, 12, "6x12   small" },
  { u8g2_font_7x14_tf,      7, 14, "7x14   compact" },
  { u8g2_font_profont15_tf, 7, 15, "profont15 (default)" },
  { u8g2_font_9x15_tf,      9, 15, "9x15   wide" },
  { u8g2_font_10x20_tf,    10, 20, "10x20  big" },
};
const int TERM_FONT_N = sizeof(TERM_FONTS) / sizeof(TERM_FONTS[0]);
int term_font_sel = 2;

static void term_apply_font(int idx);   // forward
static void ssh_pty_resize_current();   // forward, defined near ssh task
static int  term_row = 0, term_col = 0;
static int  term_save_row = 0, term_save_col = 0;
static int  term_saved_main_row = 0, term_saved_main_col = 0;    // stashed when entering alt
static bool term_cursor_visible = true;

#define term_grid (term_use_alt ? term_grid_alt : term_grid_main)
static String sh_input;                     // unused, kept for legacy call sites

// Parser state
enum TermSt { TS_NORM, TS_ESC, TS_CSI, TS_OSC, TS_SCS };
static TermSt   ts = TS_NORM;
static int      csi_p[8];
static int      csi_pn = 0;
static bool     csi_question = false;    // '?' private prefix (DEC private modes)
static bool     csi_priv = false;        // '>' or '=' private prefix (queries)
static uint32_t utf8_acc = 0;
static int      utf8_left = 0;

static void term_clear()
{
  for (int r = 0; r < TERM_ROWS; r++)
    for (int c = 0; c < TERM_COLS; c++) {
      term_grid_main[r][c] = 0;
      term_grid_alt[r][c]  = 0;
    }
  term_use_alt = false;
  term_row = term_col = 0;
  term_save_row = term_save_col = 0;
  term_saved_main_row = term_saved_main_col = 0;
  term_view_top = 0;
  term_cursor_visible = true;
  ts = TS_NORM; csi_pn = 0; csi_question = false;
  utf8_left = 0; utf8_acc = 0;
}

static void term_scroll_up(int n)
{
  if (n <= 0) return;
  if (n > TERM_ROWS) n = TERM_ROWS;
  for (int r = 0; r < TERM_ROWS - n; r++)
    for (int c = 0; c < TERM_COLS; c++)
      term_grid[r][c] = term_grid[r + n][c];
  for (int r = TERM_ROWS - n; r < TERM_ROWS; r++)
    for (int c = 0; c < TERM_COLS; c++)
      term_grid[r][c] = 0;
}

static void term_newline()
{
  term_col = 0;
  term_row++;
  if (term_row >= TERM_ROWS) { term_scroll_up(1); term_row = TERM_ROWS - 1; }
}

static void term_put_glyph(uint32_t cp)
{
  bool wide = cp_is_nerd(cp);
  if (term_col >= TERM_COLS) { term_newline(); }
  if (wide && term_col >= TERM_COLS - 1) { term_newline(); }
  term_grid[term_row][term_col] = cp;
  term_col += wide ? 2 : 1;
}

static void term_csi_dispatch(unsigned char final_)
{
#define P(i, dflt) (csi_pn > (i) ? csi_p[i] : (dflt))
  int n = P(0, 1);
  switch (final_) {
    case 'A': term_row = max(0, term_row - n); break;
    case 'B': term_row = min(TERM_ROWS - 1, term_row + n); break;
    case 'C': term_col = min(TERM_COLS - 1, term_col + n); break;
    case 'D': term_col = max(0, term_col - n); break;
    case 'G': term_col = min(TERM_COLS - 1, max(0, P(0, 1) - 1)); break;
    case 'd': term_row = min(TERM_ROWS - 1, max(0, P(0, 1) - 1)); break;   // VPA
    case 'E': term_col = 0; term_row = min(TERM_ROWS - 1, term_row + n); break;
    case 'F': term_col = 0; term_row = max(0, term_row - n); break;
    case 'X': {                                  // erase N chars in place
      int cnt = P(0, 1);
      for (int c = term_col; c < term_col + cnt && c < TERM_COLS; c++) term_grid[term_row][c] = 0;
      break;
    }
    case 'S': term_scroll_up(n); break;                                    // scroll up
    case 'L': {                                  // insert N blank lines at cursor
      int cnt = P(0, 1);
      for (int r = TERM_ROWS - 1; r >= term_row + cnt; r--)
        for (int c = 0; c < TERM_COLS; c++) term_grid[r][c] = term_grid[r - cnt][c];
      for (int r = term_row; r < term_row + cnt && r < TERM_ROWS; r++)
        for (int c = 0; c < TERM_COLS; c++) term_grid[r][c] = 0;
      break;
    }
    case 'M': {                                  // delete N lines at cursor
      int cnt = P(0, 1);
      for (int r = term_row; r < TERM_ROWS - cnt; r++)
        for (int c = 0; c < TERM_COLS; c++) term_grid[r][c] = term_grid[r + cnt][c];
      for (int r = TERM_ROWS - cnt; r < TERM_ROWS; r++)
        for (int c = 0; c < TERM_COLS; c++) term_grid[r][c] = 0;
      break;
    }
    case 'H': case 'f': {
      int r = max(1, P(0, 1)); int c = max(1, P(1, 1));
      term_row = min(TERM_ROWS - 1, r - 1);
      term_col = min(TERM_COLS - 1, c - 1);
      break;
    }
    case 'J': {                                  // erase display
      int mode = P(0, 0);
      if (mode == 2 || mode == 3) {
        for (int r = 0; r < TERM_ROWS; r++)
          for (int c = 0; c < TERM_COLS; c++) term_grid[r][c] = 0;
      } else if (mode == 0) {                    // cursor→end
        for (int c = term_col; c < TERM_COLS; c++) term_grid[term_row][c] = 0;
        for (int r = term_row + 1; r < TERM_ROWS; r++)
          for (int c = 0; c < TERM_COLS; c++) term_grid[r][c] = 0;
      } else if (mode == 1) {                    // begin→cursor
        for (int r = 0; r < term_row; r++)
          for (int c = 0; c < TERM_COLS; c++) term_grid[r][c] = 0;
        for (int c = 0; c <= term_col; c++) term_grid[term_row][c] = 0;
      }
      break;
    }
    case 'K': {                                  // erase line
      int mode = P(0, 0);
      if (mode == 0) { for (int c = term_col; c < TERM_COLS; c++) term_grid[term_row][c] = 0; }
      else if (mode == 1) { for (int c = 0; c <= term_col; c++) term_grid[term_row][c] = 0; }
      else if (mode == 2) { for (int c = 0; c < TERM_COLS; c++) term_grid[term_row][c] = 0; }
      break;
    }
    case 'P': {                                  // delete N chars
      int cnt = P(0, 1);
      for (int c = term_col; c < TERM_COLS - cnt; c++) term_grid[term_row][c] = term_grid[term_row][c + cnt];
      for (int c = TERM_COLS - cnt; c < TERM_COLS; c++) term_grid[term_row][c] = 0;
      break;
    }
    case '@': {                                  // insert N blank chars
      int cnt = P(0, 1);
      for (int c = TERM_COLS - 1; c >= term_col + cnt; c--) term_grid[term_row][c] = term_grid[term_row][c - cnt];
      for (int c = term_col; c < term_col + cnt && c < TERM_COLS; c++) term_grid[term_row][c] = 0;
      break;
    }
    // Save/restore cursor only for the plain (unprefixed) forms. \e[?u and \e[>u
    // are keyboard-protocol queries, NOT DECRC — treating them as restore would
    // teleport the cursor (e.g. to a stale saved 0,0) and smear every redraw.
    case 's': if (!csi_question && !csi_priv) { term_save_row = term_row; term_save_col = term_col; } break;
    case 'u': if (!csi_question && !csi_priv) { term_row = term_save_row; term_col = term_save_col; } break;
    case 'q': break;                             // cursor-style / keyboard query (e.g. \e[>0q) — ignore
    case 'h':
      if (csi_question) {
        int mode = P(0, 0);
        if (mode == 25) term_cursor_visible = true;
        if (mode == 47 || mode == 1047 || mode == 1049) {
          if (!term_use_alt) {
            if (mode == 1049) { term_saved_main_row = term_row; term_saved_main_col = term_col; }
            term_use_alt = true;
            for (int r = 0; r < TERM_ROWS; r++)
              for (int c = 0; c < TERM_COLS; c++) term_grid_alt[r][c] = 0;
            term_row = term_col = 0;
          }
        }
      }
      break;
    case 'l':
      if (csi_question) {
        int mode = P(0, 0);
        if (mode == 25) term_cursor_visible = false;
        if (mode == 47 || mode == 1047 || mode == 1049) {
          if (term_use_alt) {
            term_use_alt = false;
            if (mode == 1049) { term_row = term_saved_main_row; term_col = term_saved_main_col; }
          }
        }
      }
      break;
    case 'm': break;                             // SGR (colours/attrs) — ignore on B/W
    case 'r': break;                             // scroll region — ignore (we scroll full)
    case 'c': break;                             // device attributes query — ignore
    case 't': break;                             // window operations — ignore
    case 'n': break;                             // status report — ignore
    case '>': case '=': break;                   // keypad modes — ignore
    default:
      // Log so we can see which CSI Claude Code / vim use that we don't handle.
      Serial.printf("[csi] ? %c%c ", csi_question ? '?' : ' ', final_);
      for (int i = 0; i < csi_pn; i++) Serial.printf("%d;", csi_p[i]);
      Serial.println();
      break;
  }
#undef P
}

static void term_feed(const char *buf, int len)
{
  for (int i = 0; i < len; i++) {
    unsigned char c = (unsigned char)buf[i];

    // OSC swallows until BEL or ESC-backslash.
    if (ts == TS_OSC) {
      if (c == 0x07) { ts = TS_NORM; }
      else if (c == 0x1B) { ts = TS_ESC; }
      continue;
    }
    if (ts == TS_ESC) {
      if (c == '[') { ts = TS_CSI; csi_pn = 0; csi_p[0] = 0; csi_question = false; csi_priv = false; continue; }
      if (c == ']') { ts = TS_OSC; continue; }
      if (c == '(' || c == ')' || c == '*' || c == '+') { ts = TS_SCS; continue; }    // SCS G0..G3 (next byte = charset id)
      if (c == 'M') { if (--term_row < 0) term_row = 0; ts = TS_NORM; continue; }      // RI
      if (c == 'D') { term_newline(); ts = TS_NORM; continue; }                        // IND
      if (c == '7') { term_save_row = term_row; term_save_col = term_col; ts = TS_NORM; continue; }  // DECSC
      if (c == '8') { term_row = term_save_row; term_col = term_save_col; ts = TS_NORM; continue; }  // DECRC
      if (c == 'c') { term_clear(); ts = TS_NORM; continue; }                          // RIS
      ts = TS_NORM;
      continue;
    }
    if (ts == TS_SCS) {                          // swallow one charset-id byte
      ts = TS_NORM;
      continue;
    }
    if (ts == TS_CSI) {
      // Private-parameter prefixes must be consumed BEFORE any digits, else the
      // final byte spills out as literal text (e.g. \e[>0q printed "0q").
      if (csi_pn == 0 && csi_p[0] == 0 && (c == '?' || c == '>' || c == '=')) {
        if (c == '?') csi_question = true; else csi_priv = true;
        continue;
      }
      if (c >= '0' && c <= '9') {
        if (csi_pn == 0) csi_pn = 1;
        csi_p[csi_pn - 1] = csi_p[csi_pn - 1] * 10 + (c - '0');
        continue;
      }
      if (c == ';') {
        if (csi_pn == 0) csi_pn = 1;
        if (csi_pn < 8) { csi_pn++; csi_p[csi_pn - 1] = 0; }
        continue;
      }
      if (c >= 0x20 && c <= 0x2F) continue;    // intermediates — ignore
      if (c >= 0x40 && c <= 0x7E) { term_csi_dispatch(c); ts = TS_NORM; continue; }
      ts = TS_NORM;
      continue;
    }

    // TS_NORM

    // UTF-8 assembly
    if (utf8_left > 0) {
      if ((c & 0xC0) == 0x80) {
        utf8_acc = (utf8_acc << 6) | (c & 0x3F);
        if (--utf8_left == 0) term_put_glyph(utf8_acc);
        continue;
      }
      utf8_left = 0;
      // fall through as start byte
    }
    if (c >= 0xC0) {
      if      ((c & 0xE0) == 0xC0) { utf8_acc = c & 0x1F; utf8_left = 1; }
      else if ((c & 0xF0) == 0xE0) { utf8_acc = c & 0x0F; utf8_left = 2; }
      else if ((c & 0xF8) == 0xF0) { utf8_acc = c & 0x07; utf8_left = 3; }
      continue;
    }

    if (c == 0x1B) { ts = TS_ESC; continue; }
    if (c == '\r') { term_col = 0; continue; }
    if (c == '\n') { term_newline(); continue; }
    if (c == '\b') { if (term_col > 0) term_col--; continue; }
    if (c == 0x07) continue;                                   // bell
    if (c == '\t') {
      int next = ((term_col / 8) + 1) * 8;
      if (next >= TERM_COLS) next = TERM_COLS - 1;
      term_col = next;
      continue;
    }
    if (c < 0x20) continue;

    term_put_glyph(c);
  }
}

// Legacy shim so the SSH task and enter/exit points don't need renaming.
static inline void sh_feed(const char *buf, int len) { term_feed(buf, len); }

// --- FreeRTOS SSH task ---
static TaskHandle_t sh_task = nullptr;
static SemaphoreHandle_t sh_mtx = nullptr;
static volatile bool sh_running = false;
static volatile bool sh_stop_req = false;
static SshConn sh_active;
static String sh_pending_send;             // guarded by sh_mtx

static ssh_session cur_session = nullptr;
static ssh_channel cur_channel = nullptr;

static void ssh_pty_resize_current()
{
  if (cur_channel) ssh_channel_change_pty_size(cur_channel, TERM_COLS, TERM_ROWS);
}

static void term_apply_font(int idx)
{
  if (idx < 0 || idx >= TERM_FONT_N) idx = 2;
  term_font_sel = idx;
  TERM_FONT   = TERM_FONTS[idx].font;
  TERM_CELL_W = TERM_FONTS[idx].w;
  TERM_CELL_H = TERM_FONTS[idx].h;
  TERM_COLS   = min(TERM_COLS_MAX, (SCREEN_W - 2 * LEFT_PAD) / TERM_CELL_W);
  // Rows physically shown on the panel for this font — and the size we advertise
  // to the remote PTY, so its UI fits the screen exactly.
  SSH_VIS_ROWS = max(1, min(TERM_ROWS_MAX, (SCREEN_H - STATUS_H - 4) / TERM_CELL_H));
  TERM_ROWS    = SSH_VIS_ROWS;
  int max_top = max(0, TERM_ROWS - SSH_VIS_ROWS);
  if (term_view_top > max_top) term_view_top = max_top;
  ssh_pty_resize_current();
}
static void term_font_load()
{
  prefs.begin("settings", true);
  int f = prefs.getUChar("font", 2);
  prefs.end();
  term_apply_font(f);
}
static void term_font_save()
{
  prefs.begin("settings", false);
  prefs.putUChar("font", (uint8_t)term_font_sel);
  prefs.end();
}

static void sha_send(const String &s)
{
  if (sh_mtx == nullptr) return;
  xSemaphoreTake(sh_mtx, portMAX_DELAY);
  sh_pending_send += s;
  xSemaphoreGive(sh_mtx);
}

static void sha_task_fn(void *arg)
{
  Serial.println("[ssh] task started");
  ssh_session s = ssh_new();
  if (!s) { sh_error_line = "ssh_new failed"; sh = SH_ERROR; sh_running = false; vTaskDelete(nullptr); return; }
  cur_session = s;

  ssh_options_set(s, SSH_OPTIONS_HOST, sh_active.host.c_str());
  ssh_options_set(s, SSH_OPTIONS_PORT, &sh_active.port);
  ssh_options_set(s, SSH_OPTIONS_USER, sh_active.user.c_str());
  long timeout_us = 12000000;
  ssh_options_set(s, SSH_OPTIONS_TIMEOUT_USEC, &timeout_us);

  int rc = ssh_connect(s);
  if (rc != SSH_OK) {
    sh_error_line = String("connect: ") + ssh_get_error(s);
    ssh_free(s); cur_session = nullptr;
    sh = SH_ERROR; sh_running = false; vTaskDelete(nullptr); return;
  }
  rc = ssh_userauth_password(s, nullptr, sh_active.pass.c_str());
  if (rc != SSH_AUTH_SUCCESS) {
    sh_error_line = String("auth: ") + ssh_get_error(s);
    ssh_disconnect(s); ssh_free(s); cur_session = nullptr;
    sh = SH_ERROR; sh_running = false; vTaskDelete(nullptr); return;
  }

  ssh_channel ch = ssh_channel_new(s);
  if (!ch) { sh_error_line = "channel_new failed";
             ssh_disconnect(s); ssh_free(s); cur_session = nullptr;
             sh = SH_ERROR; sh_running = false; vTaskDelete(nullptr); return; }
  cur_channel = ch;

  if (ssh_channel_open_session(ch) != SSH_OK ||
      ssh_channel_request_pty_size(ch, "xterm-256color", TERM_COLS, TERM_ROWS) != SSH_OK) {
    sh_error_line = String("session/pty: ") + ssh_get_error(s);
    ssh_channel_free(ch); cur_channel = nullptr;
    ssh_disconnect(s); ssh_free(s); cur_session = nullptr;
    sh = SH_ERROR; sh_running = false; vTaskDelete(nullptr); return;
  }
  // Tell the mac we're the deck — the user's ~/.zshrc branches on this.
  // macOS sshd_config accepts LC_* by default (AcceptEnv LANG LC_*).
  ssh_channel_request_env(ch, "LC_DECK", "1");
  ssh_channel_request_env(ch, "LC_DECK_NERD", "1");

  if (ssh_channel_request_shell(ch) != SSH_OK) {
    sh_error_line = String("shell: ") + ssh_get_error(s);
    ssh_channel_free(ch); cur_channel = nullptr;
    ssh_disconnect(s); ssh_free(s); cur_session = nullptr;
    sh = SH_ERROR; sh_running = false; vTaskDelete(nullptr); return;
  }

  sh = SH_SESSION;
  term_clear();
  sh_feed("[connected]\n", 12);
  Serial.println("[ssh] shell started, entering IO loop");
  // Shell replaced by request_exec above — no post-connect nudge needed.

  char buf[256];
  int total_read = 0;
  while (!sh_stop_req) {
    if (!ssh_channel_is_open(ch)) {
      Serial.println("[ssh] channel closed by server");
      break;
    }
    // Read stdout — treat SSH_AGAIN (-2) as "try later", not an error.
    int n = ssh_channel_read_timeout(ch, buf, sizeof(buf), 0, 30);
    if (n > 0) { sh_feed(buf, n); total_read += n; }
    else if (n == SSH_ERROR) { Serial.println("[ssh] read err"); break; }
    // Read stderr non-blocking
    n = ssh_channel_read_timeout(ch, buf, sizeof(buf), 1, 0);
    if (n > 0) { sh_feed(buf, n); total_read += n; }
    // n == SSH_AGAIN here is normal.

    // Outgoing
    String out;
    xSemaphoreTake(sh_mtx, portMAX_DELAY);
    if (sh_pending_send.length() > 0) { out = sh_pending_send; sh_pending_send = ""; }
    xSemaphoreGive(sh_mtx);
    if (out.length() > 0) ssh_channel_write(ch, out.c_str(), out.length());

    // EOF only breaks after the peer really closes (is_open=false above)
    if (ssh_channel_is_eof(ch) && !ssh_channel_poll(ch, 0) && !ssh_channel_poll(ch, 1)) {
      Serial.println("[ssh] eof + drained");
      break;
    }

    // (keepalive removed for now; ssh_send_keepalive lives in server.h)

    vTaskDelay(1);
  }
  Serial.printf("[ssh] loop end. bytes_read=%d\r\n", total_read);

  ssh_channel_close(ch);
  ssh_channel_free(ch); cur_channel = nullptr;
  ssh_disconnect(s); ssh_free(s); cur_session = nullptr;
  sh_feed("\n[disconnected]\n", 16);
  sh_running = false;
  sh_task = nullptr;
  Serial.println("[ssh] task exit");
  vTaskDelete(nullptr);
}

static void sha_start(const SshConn &c)
{
  if (sh_running) return;
  sh_active = c;
  sh_error_line = "";
  sh_stop_req = false;
  if (sh_mtx == nullptr) sh_mtx = xSemaphoreCreateMutex();
  sh_pending_send = "";
  sh = SH_CONNECTING;
  sh_running = true;
  xTaskCreatePinnedToCore(sha_task_fn, "ssh", 51 * 1024, nullptr, 5, &sh_task, 1);
}

static void sha_stop()
{
  if (!sh_running) return;
  sh_stop_req = true;
}

// --- app hooks ---
static void sha_enter()
{
  sh_list_sel = 0;
  sh = SH_LIST;
}

static bool sha_key(uint8_t k);
static void sha_render();

// ---- render helpers ----
static void sh_render_list()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "SSH connections");
  u8g2->drawHLine(0, 54, SCREEN_W);

  int total = sha_count + 1;
  int y = 80;
  int row_h = 22;
  for (int i = 0; i < total && y < SCREEN_H - 20; i++) {
    bool sel = (i == sh_list_sel);
    if (sel) {
      u8g2->setDrawColor(1);
      u8g2->drawBox(0, y - (row_h - 6), SCREEN_W, row_h);
      u8g2->setDrawColor(0);
    }
    if (i < sha_count) {
      u8g2->setFont(u8g2_font_nerd15_tf);
      u8g2->drawGlyph(LEFT_PAD, y - 2, 0xF233);      // server icon
      u8g2->setFont(u8g2_font_7x14_tf);
      char line[80];
      snprintf(line, sizeof(line), "%s  (%s@%s:%u)",
               sha_conns[i].name.c_str(),
               sha_conns[i].user.c_str(), sha_conns[i].host.c_str(),
               (unsigned)sha_conns[i].port);
      u8g2->drawStr(LEFT_PAD + 24, y, line);
    } else {
      u8g2->setFont(u8g2_font_nerd15_tf);
      u8g2->drawGlyph(LEFT_PAD, y - 2, 0xF067);      // plus icon
      u8g2->setFont(u8g2_font_7x14_tf);
      u8g2->drawStr(LEFT_PAD + 24, y, "Add new");
    }
    if (sel) u8g2->setDrawColor(1);
    y += row_h + 2;
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8,
                "[Enter] connect  [e] edit  [Bksp] del  [Esc] back");
  u8g2->sendBuffer();
}

static void sh_render_form()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, sh_form_editing >= 0 ? "Edit connection" : "New connection");
  u8g2->drawHLine(0, 54, SCREEN_W);

  u8g2->setFont(u8g2_font_7x14_tf);
  int y = 76;
  String vals[F_N] = {
    sh_form.name, sh_form.host, String(sh_form.port),
    sh_form.user, sh_form_pass_show ? sh_form.pass : String((char)0)  // dummy
  };
  if (!sh_form_pass_show) {
    vals[F_PASS] = "";
    for (int i = 0; i < (int)sh_form.pass.length(); i++) vals[F_PASS] += '*';
  }
  int row_h = ROW_H + 4;
  for (int f = 0; f < F_N; f++) {
    bool sel = (f == sh_form_field);
    if (sel) {
      u8g2->setDrawColor(1);
      u8g2->drawBox(0, y - (ROW_H - 2), SCREEN_W, row_h);
      u8g2->setDrawColor(0);
    }
    u8g2->setFont(u8g2_font_nerd15_tf);
    u8g2->drawGlyph(LEFT_PAD, y, SH_FIELD_ICON[f]);
    u8g2->setFont(u8g2_font_7x14_tf);
    char line[80];
    snprintf(line, sizeof(line), "%-5s: %s", SH_FIELD_LABEL[f], vals[f].c_str());
    u8g2->drawStr(LEFT_PAD + 24, y, line);
    if (sel && (millis() / 500) % 2) {
      int cx = LEFT_PAD + 24 + (5 + 2 + (int)vals[f].length()) * COL_W;
      u8g2->drawStr(cx, y, "_");
    }
    if (sel) u8g2->setDrawColor(1);
    y += row_h;
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8,
                sh_form_field == F_PASS
                  ? "[Enter] connect  [left] show  [up/dn] field  [Esc] back"
                  : "[Enter] next  [up/dn] field  [Esc] back");
  u8g2->sendBuffer();
}

static void sh_render_connecting()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 62, "Connecting...");
  u8g2->setFont(u8g2_font_7x14_tf);
  char buf[80];
  snprintf(buf, sizeof(buf), "%s@%s:%u",
           sh_active.user.c_str(), sh_active.host.c_str(), sh_active.port);
  u8g2->drawStr(LEFT_PAD, 88, buf);
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[Esc] cancel");
  u8g2->sendBuffer();
}

static void sh_render_error()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 62, "SSH error");
  u8g2->setFont(u8g2_font_7x14_tf);
  // wrap long error
  String err = sh_error_line;
  int y = 92;
  while (err.length() > 0 && y < SCREEN_H - 30) {
    String chunk = err.substring(0, min((int)err.length(), TERM_COLS));
    u8g2->drawStr(LEFT_PAD, y, chunk.c_str());
    err.remove(0, chunk.length());
    y += ROW_H + 2;
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[Enter] / [Esc] back");
  u8g2->sendBuffer();
}

// Decode next UTF-8 codepoint from s starting at index i (updated in place).
static uint32_t utf8_next(const String &s, int &i)
{
  if (i >= (int)s.length()) return 0;
  unsigned char c = (unsigned char)s[i];
  if (c < 0x80) { i++; return c; }
  int extra; uint32_t cp;
  if      ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
  else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
  else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
  else { i++; return 0xFFFD; }
  i++;
  while (extra-- > 0 && i < (int)s.length()) {
    unsigned char b = (unsigned char)s[i];
    if ((b & 0xC0) != 0x80) return 0xFFFD;
    cp = (cp << 6) | (b & 0x3F);
    i++;
  }
  return cp;
}
// (cp_is_nerd defined above near the term parser)

// ASCII fallback for common Unicode glyphs the B/W font can't draw, so markers
// like the ❯ selection arrow and box borders stay visible. 0 = nothing to draw.
static char term_ascii_fallback(uint32_t cp)
{
  switch (cp) {
    case 0x276F: case 0x25B6: case 0x25B8: case 0x2192: case 0x27A4: case 0x203A:
      return '>';
    case 0x276E: case 0x25C0: case 0x2190: case 0x2039:
      return '<';
    case 0x2191: return '^';
    case 0x2193: return 'v';
    case 0x2022: case 0x00B7: case 0x2219: case 0x25CF: case 0x25AA: case 0x25E6:
      return '*';
    case 0x2713: case 0x2714: return 'v';        // check marks
    case 0x2717: case 0x2718: case 0x00D7: return 'x';
    case 0x2026: return '.';                      // ellipsis
    case 0x00A0: return ' ';                      // nbsp
    // box drawing / rules
    case 0x2500: case 0x2501: case 0x2504: case 0x2505: case 0x2508: case 0x2509:
    case 0x2013: case 0x2014: case 0x2015: case 0x23AF:
      return '-';
    case 0x2502: case 0x2503: case 0x2506: case 0x2507: case 0x250A: case 0x250B:
      return '|';
    case 0x2588: case 0x2593: case 0x2592: case 0x2591: case 0x25A0:
      return '#';
  }
  // corners & junctions (rounded + square) -> '+'
  if ((cp >= 0x250C && cp <= 0x254B) || (cp >= 0x2550 && cp <= 0x256C) ||
      (cp >= 0x256D && cp <= 0x2570))
    return '+';
  return 0;
}

static void sh_render_session()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();

  // Auto-follow: keep the newest content (cursor or last non-empty row) on screen.
  // The logical grid (TERM_ROWS) is taller than what the panel shows (TERM_VIS_ROWS),
  // so we slide a window over it instead of drawing every row.
  int last_content = 0;
  for (int r = TERM_ROWS - 1; r >= 0; r--) {
    bool any = false;
    for (int c = 0; c < TERM_COLS; c++) if (term_grid[r][c]) { any = true; break; }
    if (any) { last_content = r; break; }
  }
  int bottom  = max(term_row, last_content);
  int max_top = max(0, TERM_ROWS - SSH_VIS_ROWS);
  term_view_top = bottom - SSH_VIS_ROWS + 1;
  if (term_view_top < 0)       term_view_top = 0;
  if (term_view_top > max_top) term_view_top = max_top;

  int top_y = STATUS_H + TERM_CELL_H - 2;

  for (int vr = 0; vr < SSH_VIS_ROWS; vr++) {
    int r = term_view_top + vr;
    if (r >= TERM_ROWS) break;
    int y = top_y + vr * TERM_CELL_H;
    int c = 0;
    while (c < TERM_COLS) {
      uint32_t cp = term_grid[r][c];
      if (cp == 0) { c++; continue; }
      int x = LEFT_PAD + c * TERM_CELL_W;
      if (cp_is_nerd(cp)) {
        u8g2->setFont(u8g2_font_nerd15_tf);
        u8g2->drawGlyph(x, y, cp);
        c += 2;
      } else if (cp >= 0x20 && cp < 0x80) {
        u8g2->setFont(TERM_FONT);
        char buf[2] = {(char)cp, 0};
        u8g2->drawStr(x, y, buf);
        c++;
      } else {
        char fb = term_ascii_fallback(cp);
        if (fb) {
          u8g2->setFont(TERM_FONT);
          char buf[2] = {fb, 0};
          u8g2->drawStr(x, y, buf);
        }
        c++;
      }
    }
  }

  int cvr = term_row - term_view_top;   // cursor's row within the visible window
  if (term_cursor_visible && cvr >= 0 && cvr < SSH_VIS_ROWS && (millis() / 500) % 2) {
    int cx = LEFT_PAD + term_col * TERM_CELL_W;
    int cy = top_y + cvr * TERM_CELL_H;
    // Underscore under the cell — doesn't obscure the glyph beneath.
    u8g2->drawHLine(cx, cy + 1, TERM_CELL_W);
  }

  u8g2->sendBuffer();
}

// ---- key handler ----
static bool sha_key(uint8_t k)
{
  switch (sh) {
    case SH_LIST: {
      int total = sha_count + 1;
      if (k == KEY_UP && sh_list_sel > 0) sh_list_sel--;
      if (k == KEY_DOWN && sh_list_sel < total - 1) sh_list_sel++;
      if (k == KEY_ENTER) {
        if (sh_list_sel == sha_count) {
          // Add new
          sh_form = SshConn{ "", "", "", "", 22 };
          sh_form_field = 0; sh_form_pass_show = false; sh_form_editing = -1;
          sh = SH_FORM;
        } else {
          sha_start(sha_conns[sh_list_sel]);
        }
      }
      if ((k == 'e' || k == 'E') && sh_list_sel < sha_count) {
        sh_form = sha_conns[sh_list_sel];
        sh_form_field = 0; sh_form_pass_show = false;
        sh_form_editing = sh_list_sel;
        sh = SH_FORM;
      }
      if ((k == KEY_BKSP || k == 0x7F) && sh_list_sel < sha_count) {
        sha_erase(sh_list_sel);
        if (sh_list_sel >= sha_count) sh_list_sel = max(0, sha_count - 1 + 1);
      }
      if (k == CK_ESC) return false;   // → launcher
      return true;
    }
    case SH_FORM: {
      if (k == CK_ESC) { sh = SH_LIST; return true; }
      if (k == KEY_UP)   { if (sh_form_field > 0) sh_form_field--; return true; }
      if (k == KEY_DOWN) { if (sh_form_field < F_N - 1) sh_form_field++; return true; }
      if (k == KEY_LEFT && sh_form_field == F_PASS) { sh_form_pass_show = !sh_form_pass_show; return true; }
      if (k == KEY_ENTER) {
        if (sh_form_field < F_N - 1) { sh_form_field++; return true; }
        // submit on Enter at last field
        if (sh_form.name.length() == 0 || sh_form.host.length() == 0 ||
            sh_form.user.length() == 0 || sh_form.port == 0) {
          sh_error_line = "name/host/user/port required";
          sh = SH_ERROR;
        } else {
          if (sh_form_editing >= 0 && sh_form_editing < sha_count) {
            // Overwrite in-place (name may have changed — keeps the slot).
            sha_conns[sh_form_editing] = sh_form;
            sha_persist();
          } else {
            sha_add(sh_form);
          }
          sha_start(sh_form);
        }
        return true;
      }
      if (k == KEY_BKSP || k == 0x7F) {
        String *s = nullptr;
        if (sh_form_field == F_NAME) s = &sh_form.name;
        if (sh_form_field == F_HOST) s = &sh_form.host;
        if (sh_form_field == F_USER) s = &sh_form.user;
        if (sh_form_field == F_PASS) s = &sh_form.pass;
        if (s && s->length() > 0) s->remove(s->length() - 1);
        if (sh_form_field == F_PORT) sh_form.port /= 10;
        return true;
      }
      if (k >= 32 && k < 127) {
        if (sh_form_field == F_NAME) sh_form.name += (char)k;
        else if (sh_form_field == F_HOST) sh_form.host += (char)k;
        else if (sh_form_field == F_USER) sh_form.user += (char)k;
        else if (sh_form_field == F_PASS) sh_form.pass += (char)k;
        else if (sh_form_field == F_PORT && k >= '0' && k <= '9') {
          uint32_t np = (uint32_t)sh_form.port * 10 + (k - '0');
          if (np <= 65535) sh_form.port = (uint16_t)np;
        }
      }
      return true;
    }
    case SH_CONNECTING:
      if (k == CK_ESC) { sha_stop(); sh = SH_LIST; return true; }
      return true;
    case SH_SESSION: {
      if (k == CK_ESC) {
        // Single Esc goes to the remote (needed inside vim/less/claude).
        // Double-tap Esc within 400ms exits back to the SSH list.
        static uint32_t last_esc_ms = 0;
        uint32_t now = millis();
        if (now - last_esc_ms < 400) {
          last_esc_ms = 0;
          sha_stop();
          sh = SH_LIST;
        } else {
          last_esc_ms = now;
          sha_send("\x1b");
        }
        return true;
      }
      // Forward keys straight to the remote — the terminal grid renders whatever it echoes back.
      // ctrl_sticky is declared at file scope so the status bar can show a CTRL badge.

      uint32_t now = millis();

      // Apply an armed Ctrl to this key first (translate letter into control code).
      if (ctrl_sticky) {
        ctrl_sticky = false;
        if      (k >= 'a' && k <= 'z') { sha_send(String((char)(k - 'a' + 1))); return true; }
        else if (k >= 'A' && k <= 'Z') { sha_send(String((char)(k - 'A' + 1))); return true; }
        else if (k == '[')             { sha_send("\x1b"); return true; }   // Ctrl-[ = Esc
        // Any other key while armed — fall through to normal handling, Ctrl consumed.
      }
      // Apply an armed Shift to this key.
      if (shift_sticky) {
        shift_sticky = false;
        if      (k == 0x09)            { sha_send("\x1b[Z"); return true; }  // Shift+Tab (back-tab)
        else if (k >= 'a' && k <= 'z') { sha_send(String((char)(k - 'a' + 'A'))); return true; }
        else if (k >= 32 && k < 127)   { sha_send(String((char)k)); return true; }
        // Non-printable while armed — Shift consumed, fall through.
      }

      // Fn+Tab (0x8C) → send Ctrl+C directly (quick interrupt).
      if (k == 0x8C) { ctrl_sticky = false; shift_sticky = false; sha_send("\x03"); return true; }
      // Tab: double-tap arms Ctrl; a single tap is autocomplete.
      if (k == 0x09) {
        static uint32_t last_tab_ms = 0;
        if (now - last_tab_ms < KEY_DBL_MS) { last_tab_ms = 0; ctrl_sticky = true; shift_sticky = false; return true; }
        last_tab_ms = now; sha_send("\t"); return true;
      }
      // Space: double-tap arms Shift; a single tap is a normal space.
      if (k == 0x20) {
        static uint32_t last_space_ms = 0;
        if (now - last_space_ms < KEY_DBL_MS) { last_space_ms = 0; shift_sticky = true; ctrl_sticky = false; return true; }
        last_space_ms = now; sha_send(" "); return true;
      }

      if (k == KEY_UP)    { sha_send("\x1b[A"); return true; }
      if (k == KEY_DOWN)  { sha_send("\x1b[B"); return true; }
      if (k == KEY_RIGHT) { sha_send("\x1b[C"); return true; }
      if (k == KEY_LEFT)  { sha_send("\x1b[D"); return true; }
      if (k == KEY_ENTER || k == 0x0A) { sha_send("\r"); return true; }
      if (k == KEY_BKSP)               { sha_send("\x7f"); return true; }
      if (k >= 1 && k <= 26)           { sha_send(String((char)k)); return true; }
      if (k >= 32 && k < 127)          { sha_send(String((char)k)); }
      return true;
    }
    case SH_ERROR:
      if (k == KEY_ENTER || k == CK_ESC) { sh = SH_LIST; }
      return true;
  }
  return false;
}

static void sha_render()
{
  switch (sh) {
    case SH_LIST:       sh_render_list();       break;
    case SH_FORM:       sh_render_form();       break;
    case SH_CONNECTING: sh_render_connecting(); break;
    case SH_SESSION:    sh_render_session();    break;
    case SH_ERROR:      sh_render_error();      break;
  }
}

// ============================================================================
//   BLUETOOTH HID KEYBOARD APP
//   Deck acts as a BLE keyboard for a phone. CardKB keystrokes -> BLE HID.
//   Screen shows a local echo of what we've sent (the phone's cursor may be
//   anywhere, so this is feedback that input is flowing, not a mirror of it).
//   Reuses the sticky Ctrl/Shift model (Tab/Space double-tap) from the SSH app.
// ============================================================================

// ble_kbd / ble_inited / bt_devname / bt_enabled and the bt_ble_* helpers are
// declared near the top (shared with Settings -> Bluetooth).

static constexpr int BT_MAX_COLS = (SCREEN_W - 2 * LEFT_PAD) / COL_W;
static constexpr int BT_HISTORY  = 200;
static String bt_history[BT_HISTORY];
static int    bt_count = 0;
static String bt_input;                 // current (not-yet-newlined) echo line

static void bt_echo(char c)
{
  bt_input += c;
  if ((int)bt_input.length() >= BT_MAX_COLS) {
    bt_history[bt_count % BT_HISTORY] = bt_input;
    bt_count++;
    bt_input = "";
  }
}
static void bt_newline()
{
  bt_history[bt_count % BT_HISTORY] = bt_input;
  bt_count++;
  bt_input = "";
}
static void bt_backspace()
{
  if (bt_input.length() > 0) bt_input.remove(bt_input.length() - 1);
}

static void bt_enter()
{
  bt_ble_start();                       // starts advertising with the configured name (no-op if BLE off)
  if (bt_count == 0) {
    bt_history[bt_count % BT_HISTORY] = "Pair in phone Bluetooth."; bt_count++;
    bt_history[bt_count % BT_HISTORY] = "Tab x2 = Ctrl, +Space = lang."; bt_count++;
    bt_history[bt_count % BT_HISTORY] = "Double-Esc = exit."; bt_count++;
    bt_input = "";
  }
}

static bool bt_key(uint8_t k)
{
  uint32_t now = millis();
  bool conn = ble_kbd.isConnected();

  // Esc: single Esc is sent to the phone; double-tap within 400ms exits.
  if (k == CK_ESC) {
    static uint32_t last_esc_ms = 0;
    if (now - last_esc_ms < 400) { last_esc_ms = 0; return false; }   // → launcher
    last_esc_ms = now;
    if (conn) ble_kbd.write(KEY_ESC);   // BleKeyboard.h KEY_ESC (0xB1) → HID Esc to the phone
    return true;
  }

  // Armed Ctrl → send Ctrl+<letter>, or Ctrl+Space to switch phone input language (iOS).
  if (ctrl_sticky) {
    ctrl_sticky = false;
    if (k == 0x20) {   // Ctrl+Space = cycle input source on iOS
      if (conn) { ble_kbd.press(KEY_LEFT_CTRL); ble_kbd.write(' '); ble_kbd.release(KEY_LEFT_CTRL); }
      return true;
    }
    if ((k >= 'a' && k <= 'z') || (k >= 'A' && k <= 'Z')) {
      char c = (k >= 'A' && k <= 'Z') ? (char)(k - 'A' + 'a') : (char)k;
      if (conn) { ble_kbd.press(KEY_LEFT_CTRL); ble_kbd.write(c); ble_kbd.release(KEY_LEFT_CTRL); }
      return true;
    }
    // other keys: Ctrl consumed, fall through to normal handling
  }
  // Armed Shift → uppercase / Shift+Tab.
  if (shift_sticky) {
    shift_sticky = false;
    if (k == 0x09) {
      if (conn) { ble_kbd.press(KEY_LEFT_SHIFT); ble_kbd.write(KEY_TAB); ble_kbd.release(KEY_LEFT_SHIFT); }
      return true;
    }
    if (k >= 'a' && k <= 'z') { char c = (char)(k - 'a' + 'A'); if (conn) ble_kbd.write(c); bt_echo(c); return true; }
    if (k >= 32 && k < 127)   { if (conn) ble_kbd.write((uint8_t)k); bt_echo((char)k); return true; }
    // non-printable: Shift consumed, fall through
  }

  // Fn+Tab (0x8C) → Ctrl+C directly.
  if (k == 0x8C) {
    ctrl_sticky = false; shift_sticky = false;
    if (conn) { ble_kbd.press(KEY_LEFT_CTRL); ble_kbd.write('c'); ble_kbd.release(KEY_LEFT_CTRL); }
    return true;
  }
  // Tab: double-tap arms Ctrl; single tap = Tab.
  if (k == 0x09) {
    static uint32_t last_tab_ms = 0;
    if (now - last_tab_ms < KEY_DBL_MS) { last_tab_ms = 0; ctrl_sticky = true; shift_sticky = false; return true; }
    last_tab_ms = now; if (conn) ble_kbd.write(KEY_TAB); return true;
  }
  // Space: double-tap arms Shift; single tap = space.
  if (k == 0x20) {
    static uint32_t last_space_ms = 0;
    if (now - last_space_ms < KEY_DBL_MS) { last_space_ms = 0; shift_sticky = true; ctrl_sticky = false; return true; }
    last_space_ms = now; if (conn) ble_kbd.write(' '); bt_echo(' '); return true;
  }

  if (k == KEY_UP)    { if (conn) ble_kbd.write(KEY_UP_ARROW);    return true; }
  if (k == KEY_DOWN)  { if (conn) ble_kbd.write(KEY_DOWN_ARROW);  return true; }
  if (k == KEY_LEFT)  { if (conn) ble_kbd.write(KEY_LEFT_ARROW);  return true; }
  if (k == KEY_RIGHT) { if (conn) ble_kbd.write(KEY_RIGHT_ARROW); return true; }
  if (k == KEY_ENTER || k == 0x0A) { if (conn) ble_kbd.write(KEY_RETURN);    bt_newline();   return true; }
  if (k == KEY_BKSP  || k == 0x7F) { if (conn) ble_kbd.write(KEY_BACKSPACE); bt_backspace(); return true; }
  if (k >= 32 && k < 127)          { if (conn) ble_kbd.write((uint8_t)k);    bt_echo((char)k); return true; }
  return true;
}

static void bt_render()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();

  // Connection header (own line, so the shared status bar stays untouched).
  u8g2->setFont(u8g2_font_7x14_tf);
  bool conn = ble_kbd.isConnected();
  char hdr[48];
  const char *st = !bt_enabled ? "off (Settings>Bluetooth)"
                               : (conn ? "connected" : "advertising...");
  snprintf(hdr, sizeof(hdr), "BLE: %s", st);
  u8g2->drawStr(LEFT_PAD, STATUS_H + 14, hdr);
  int div_y = STATUS_H + 20;
  u8g2->drawHLine(0, div_y, SCREEN_W);

  // Echo buffer, auto-following the newest line.
  int area_top = div_y + ROW_H;
  int vis_rows = (SCREEN_H - div_y - 4) / ROW_H;
  if (vis_rows < 1) vis_rows = 1;
  int total = bt_count + 1;             // history + current input line
  int first = max(0, total - vis_rows);
  int y = area_top;
  for (int i = first; i < total; i++) {
    if (i < bt_count) {
      u8g2->drawStr(LEFT_PAD, y, bt_history[i % BT_HISTORY].c_str());
    } else {
      // current input line + blinking cursor
      String vis = bt_input;
      if ((int)vis.length() > BT_MAX_COLS) vis = vis.substring(vis.length() - BT_MAX_COLS);
      u8g2->drawStr(LEFT_PAD, y, vis.c_str());
      if ((millis() / 500) % 2) {
        int cx = LEFT_PAD + (int)vis.length() * COL_W;
        u8g2->drawStr(cx, y, "_");
      }
    }
    y += ROW_H;
  }
  u8g2->sendBuffer();
}

// ============================================================================
//   LAUNCHER
// ============================================================================

static App terminal_app = { "Terminal", "type + Enter + scroll",  0xF120,
                            terminal_enter, terminal_key, terminal_render };
static App sha_app      = { "SSH",      "connect to a host",      0xF233,
                            sha_enter, sha_key, sha_render };
static App btkbd_app    = { "BT Keyboard", "type to your phone",  0xF293,
                            bt_enter, bt_key, bt_render };
static App settings_app = { "Settings", "wifi + sensors + uptime", 0xF013,
                            settings_enter, settings_key, settings_render };
static App *apps[] = { &terminal_app, &sha_app, &btkbd_app, &settings_app };
static constexpr int N_APPS = sizeof(apps) / sizeof(apps[0]);

static int launcher_sel = 0;
static int current_app  = -1;


static void draw_status_bar()
{
  u8g2->setDrawColor(1);

  bool ok = (WiFi.status() == WL_CONNECTED);
  if (ok) {
    long rssi = WiFi.RSSI();
    int bars = (rssi >= -55) ? 4 : (rssi >= -65) ? 3 : (rssi >= -75) ? 2 : 1;
    int bx = 4, by = STATUS_H - 4;
    for (int i = 0; i < 4; i++) {
      int bh = 2 + i * 2;
      if (i < bars) u8g2->drawBox(bx + i * 4, by - bh, 3, bh);
      else          u8g2->drawFrame(bx + i * 4, by - bh, 3, bh);
    }
    u8g2->setFont(u8g2_font_6x10_tf);
    String s = WiFi.SSID();
    if ((int)s.length() > 14) s = s.substring(0, 14);
    u8g2->drawStr(26, STATUS_H - 5, s.c_str());
  } else {
    u8g2->setFont(u8g2_font_6x10_tf);
    u8g2->drawStr(4, STATUS_H - 5, "no wifi");
  }

  // Clock in the centre (only when NTP-synced — epoch > 2020)
  {
    time_t now = time(nullptr);
    if (now > 1577836800L) {              // > 2020-01-01
      struct tm tmv;
      localtime_r(&now, &tmv);
      char clk[8];
      snprintf(clk, sizeof(clk), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
      u8g2->setFont(u8g2_font_6x10_tf);
      int w = u8g2->getStrWidth(clk);
      u8g2->drawStr((SCREEN_W - w) / 2, STATUS_H - 5, clk);
    }
  }

  // VPN lock glyph, just left of the battery, when the tunnel is up.
  if (wg_up) {
    u8g2->setFont(u8g2_font_nerd15_tf);
    u8g2->drawGlyph(SCREEN_W - 40, 14, 0xF023);
  }

  // CTRL / SHIFT badges (if a sticky modifier is armed). Shift left past the
  // VPN glyph so they never overlap.
  if (ctrl_sticky || shift_sticky) {
    u8g2->setFont(u8g2_font_6x10_tf);
    int bw = 28;
    int bx = (wg_up ? SCREEN_W - 40 : SCREEN_W - 22) - bw - 4;
    u8g2->drawFrame(bx, 2, bw, STATUS_H - 4);
    u8g2->drawStr(bx + 2, STATUS_H - 5, ctrl_sticky ? "CTRL" : "SHFT");
  }

  // Battery placeholder (right)
  u8g2->setFont(u8g2_font_nerd15_tf);
  u8g2->drawGlyph(SCREEN_W - 22, 14, 0xF244);

  u8g2->drawHLine(0, STATUS_H, SCREEN_W);
}

static void launcher_render()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_logisoso28_tr);
  {
    const char *title = "RLCD DECK";
    int tw = u8g2->getStrWidth(title);
    // Zone between status bar (y=18) and divider — center vertically & horizontally.
    int zone_top = 18, zone_bot = 62;
    int ascent = u8g2->getAscent();
    int baseline = (zone_top + zone_bot + ascent) / 2;
    u8g2->drawStr((SCREEN_W - tw) / 2, baseline, title);
  }
  u8g2->drawHLine(0, 64, SCREEN_W);
  int y = 96;
  int row_h = 44;
  for (int i = 0; i < N_APPS; i++) {
    bool sel = (i == launcher_sel);
    if (sel) {
      u8g2->setDrawColor(1);
      u8g2->drawBox(0, y - 18, SCREEN_W, row_h - 6);
      u8g2->setDrawColor(0);
    }
    if (apps[i]->icon) {
      u8g2->setFont(u8g2_font_nerd15_tf);
      u8g2->drawGlyph(LEFT_PAD, y - 2, apps[i]->icon);
    }
    u8g2->setFont(u8g2_font_10x20_tf);
    u8g2->drawStr(LEFT_PAD + 24, y, apps[i]->name);
    u8g2->setFont(u8g2_font_6x13_tf);
    u8g2->drawStr(LEFT_PAD + 24, y + 14, apps[i]->tagline);
    if (sel) u8g2->setDrawColor(1);
    y += row_h;
  }
  u8g2->sendBuffer();
}

static void launcher_key(uint8_t k)
{
  if (k == KEY_UP)   launcher_sel = (launcher_sel - 1 + N_APPS) % N_APPS;
  if (k == KEY_DOWN) launcher_sel = (launcher_sel + 1) % N_APPS;
  if (k == KEY_ENTER) {
    current_app = launcher_sel;
    apps[current_app]->enter();
  }
}

// ============================================================================
//   MAIN
// ============================================================================

static bool dirty = true;
static uint32_t last_render_ms = 0;

void setup()
{
  Serial.begin(115200);
  delay(300);
  Serial.println("[boot]");

  lcd.begin(0, U8G2_R1);
  u8g2 = lcd.getU8g2();

  Wire.begin(I2C_SDA, I2C_SCL);
  Wire.setClock(100000);

  WiFi.mode(WIFI_STA);
  wifi_load_all();
  wifi_rebuild_multi();
  tz_load();
  tz_apply(tz_sel);
  term_font_load();
  sha_load_all();
  bt_cfg_load();
  wg_load();
  libssh_begin();
  Serial.printf("[boot] %d saved wifi network(s)\r\n", known_count);
  if (known_count > 0) wifi_multi.run();

  launcher_render();
}

void loop()
{
  static uint8_t  repeat_key = 0;
  static uint32_t repeat_next_ms = 0;
  static uint8_t  last_tap_key = 0;
  static uint32_t last_tap_ms = 0;

  auto dispatch_key = [](uint8_t k) {
    if (current_app >= 0 && k == CK_ESC) {
      bool kept = apps[current_app]->handle_key(k);
      if (!kept) current_app = -1;
    } else if (current_app < 0) {
      launcher_key(k);
    } else {
      apps[current_app]->handle_key(k);
    }
    dirty = true;
  };

  wg_serial_poll();          // USB-serial provisioning: "wg set ...", "wg on/off/show"

  Wire.requestFrom((uint8_t)CARDKB_ADDR, (uint8_t)1);
  if (Wire.available()) {
    uint8_t k = Wire.read();
    if (k != 0) {
      uint32_t now = millis();
      Serial.printf("[key] 0x%02X  +%lums\r\n", k, (unsigned long)(now - last_tap_ms));

      // Any physical press cancels an in-flight synthesized repeat.
      repeat_key = 0;

      // Double-tap (same key within 300ms) starts repeat — but not for Esc, nor
      // Tab/Space, whose double-tap arms the Ctrl/Shift modifiers in the SSH app.
      if (k != CK_ESC && k != 0x09 && k != 0x20 &&
          k == last_tap_key && (now - last_tap_ms) < 300) {
        repeat_key = k;
        repeat_next_ms = now + 200;      // first repeat after 200ms
      }
      last_tap_key = k;
      last_tap_ms = now;

      dispatch_key(k);
    }
  }

  // Synthesized auto-repeat while no new key comes in.
  if (repeat_key && millis() >= repeat_next_ms) {
    dispatch_key(repeat_key);
    repeat_next_ms = millis() + 100;      // 10Hz
  }

  // Periodic WiFiMulti reconnect — skip while user is actively doing WiFi setup.
  static uint32_t last_multi_ms = 0;
  bool wifi_busy = (current_app >= 0 && apps[current_app] == &settings_app &&
                    (ss == SS_SCAN || ss == SS_PICK || ss == SS_PASS ||
                     ss == SS_CONNECT || ss == SS_RESULT));
  if (!wifi_busy && millis() - last_multi_ms > 10000) {
    last_multi_ms = millis();
    if (wifi_multi_dirty) wifi_rebuild_multi();
    if (known_count > 0 && WiFi.status() != WL_CONNECTED) wifi_multi.run();
    wg_ensure();     // bring the VPN tunnel up/down alongside the wifi state
  }

  if (millis() - last_render_ms > 200) {
    last_render_ms = millis();
    dirty = true;
  }

  if (dirty) {
    dirty = false;
    if (current_app < 0) launcher_render();
    else                 apps[current_app]->render();
  }

  delay(5);
}
