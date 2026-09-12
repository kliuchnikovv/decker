// RLCD Deck — launcher + Terminal + Settings (with WiFi setup).
// Screen 400x300 (U8G2_R1). Keyboard CardKB @ 0x5F on I2C 13/14.
// Esc (0x1B) always steps back one level; Enter drills in.

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <WiFiMulti.h>
#include <Preferences.h>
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

// ---------- key bindings ----------
static constexpr uint8_t KEY_ESC   = 0x1B;
static constexpr uint8_t KEY_ENTER = 0x0D;
static constexpr uint8_t KEY_BKSP  = 0x08;
static constexpr uint8_t KEY_LEFT  = 0xB4;
static constexpr uint8_t KEY_UP    = 0xB5;
static constexpr uint8_t KEY_DOWN  = 0xB6;
static constexpr uint8_t KEY_RIGHT = 0xB7;

// ---------- app interface ----------
struct App {
  const char *name;
  const char *tagline;
  void (*enter)();
  bool (*handle_key)(uint8_t k);   // returns true if the app kept Esc (=don't exit)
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
//   TERMINAL APP
// ============================================================================

static constexpr int TERM_MAX_COLS = (SCREEN_W - 2 * LEFT_PAD) / COL_W;
static constexpr int TERM_TOP      = 8;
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

enum SettState { SS_MAIN, SS_WIFI, SS_SENSORS, SS_SCAN, SS_PICK, SS_PASS, SS_CONNECT, SS_RESULT, SS_KNOWN };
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
  delay(15);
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
static const char *SS_MAIN_ITEMS[] = { "WiFi", "Sensors", "About" };
static constexpr int SS_MAIN_N = 3;
static int main_sel = 0;

static void ss_render_main()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1);
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 24, "Settings");
  u8g2->drawHLine(0, 32, SCREEN_W);
  int y = 68;
  for (int i = 0; i < SS_MAIN_N; i++) {
    char line[48];
    snprintf(line, sizeof(line), "%s %s",
             (i == main_sel) ? ">" : " ", SS_MAIN_ITEMS[i]);
    u8g2->drawStr(LEFT_PAD, y, line);
    y += 30;
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "up/down + Enter   [Esc] back");
  u8g2->sendBuffer();
}

// --- Sensors screen (used to be inline in Settings main) ---
static void ss_render_sensors()
{
  if (millis() - sett_last_sensor_ms > 3000) {
    sett_last_sensor_ms = millis();
    shtc3_read();
  }
  u8g2->clearBuffer(); u8g2->setDrawColor(1);
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 24, "Sensors");
  u8g2->drawHLine(0, 32, SCREEN_W);
  u8g2->setFont(u8g2_font_7x14_tf);
  int y = 60; char buf[80];
  if (!isnan(sett_temp_c)) {
    snprintf(buf, sizeof(buf), "Temp:  %.1f C", sett_temp_c);
    u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 4;
    snprintf(buf, sizeof(buf), "Hum:   %.0f %%", sett_hum);
    u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 4;
  } else {
    u8g2->drawStr(LEFT_PAD, y, "SHTC3: -"); y += ROW_H + 4;
  }
  uint32_t up_s = millis() / 1000;
  snprintf(buf, sizeof(buf), "Up:    %02lu:%02lu:%02lu",
           (unsigned long)(up_s/3600), (unsigned long)((up_s/60)%60),
           (unsigned long)(up_s%60));
  u8g2->drawStr(LEFT_PAD, y, buf); y += ROW_H + 4;
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[Esc] back");
  u8g2->sendBuffer();
}

// --- WiFi status + sub-actions (SS_WIFI) ---
static const char *SS_WIFI_ACTIONS[] = { "Scan & connect", "Known networks", "Back" };
static constexpr int SS_WIFI_N = 3;
static int wifi_sel = 0;

static void ss_render_wifi()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1);
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 24, "WiFi");
  u8g2->drawHLine(0, 32, SCREEN_W);

  u8g2->setFont(u8g2_font_7x14_tf);
  int y = 54; char buf[80];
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
  u8g2->setFont(u8g2_font_10x20_tf);
  for (int i = 0; i < SS_WIFI_N; i++) {
    char line[48];
    snprintf(line, sizeof(line), "%s %s",
             (i == wifi_sel) ? ">" : " ", SS_WIFI_ACTIONS[i]);
    u8g2->drawStr(LEFT_PAD, y, line);
    y += 24;
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "up/down + Enter   [Esc] back");
  u8g2->sendBuffer();
}

// --- known networks list ---
static int known_sel = 0;

static void ss_render_known()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1);
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 24, "Known networks");
  u8g2->drawHLine(0, 32, SCREEN_W);
  u8g2->setFont(u8g2_font_7x14_tf);
  if (known_count == 0) {
    u8g2->drawStr(LEFT_PAD, 60, "(no saved networks)");
  } else {
    if (known_sel >= known_count) known_sel = known_count - 1;
    int y = 54;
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
  u8g2->clearBuffer(); u8g2->setDrawColor(1);
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 40, "Scanning WiFi...");
  u8g2->setFont(u8g2_font_6x13_tf);
  char buf[32];
  snprintf(buf, sizeof(buf), "%lus", (unsigned long)((millis() - scan_start_ms) / 1000));
  u8g2->drawStr(LEFT_PAD, 60, buf);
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

  u8g2->clearBuffer(); u8g2->setDrawColor(1);
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 22, "Pick network");
  u8g2->drawHLine(0, 30, SCREEN_W);

  u8g2->setFont(u8g2_font_7x14_tf);
  int max_visible = (SCREEN_H - 60) / (ROW_H + 2);
  if (scan_pick < scan_top) scan_top = scan_pick;
  if (scan_pick >= scan_top + max_visible) scan_top = scan_pick - max_visible + 1;

  int y = 48;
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
  u8g2->clearBuffer(); u8g2->setDrawColor(1);
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 24, "Password");
  u8g2->drawHLine(0, 32, SCREEN_W);

  u8g2->setFont(u8g2_font_7x14_tf);
  char buf[80];
  snprintf(buf, sizeof(buf), "SSID: %s", pending_ssid.c_str());
  u8g2->drawStr(LEFT_PAD, 54, buf);

  u8g2->drawStr(LEFT_PAD, 90, "pass:");
  String vis;
  if (pass_show) vis = pass_input;
  else           for (int i = 0; i < (int)pass_input.length(); i++) vis += '*';
  int max_input = (SCREEN_W - 2 * LEFT_PAD - 6 * COL_W) / COL_W;
  if ((int)vis.length() > max_input) vis = vis.substring(vis.length() - max_input);
  u8g2->drawStr(LEFT_PAD + 6 * COL_W, 90, vis.c_str());
  if ((millis() / 500) % 2) {
    int cx = LEFT_PAD + (6 + (int)vis.length()) * COL_W;
    u8g2->drawStr(cx, 90, "_");
  }

  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 24,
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
  u8g2->clearBuffer(); u8g2->setDrawColor(1);
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 40, "Connecting...");
  u8g2->setFont(u8g2_font_7x14_tf);
  char buf[80];
  snprintf(buf, sizeof(buf), "%s  (%lus)", pending_ssid.c_str(),
           (unsigned long)((millis() - connect_start_ms) / 1000));
  u8g2->drawStr(LEFT_PAD, 70, buf);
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
  u8g2->clearBuffer(); u8g2->setDrawColor(1);
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 40, result_line1.c_str());
  u8g2->setFont(u8g2_font_7x14_tf);
  u8g2->drawStr(LEFT_PAD, 70, result_line2.c_str());
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, "[Enter] / [Esc] back");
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
          case 0: wifi_sel = 0; ss = SS_WIFI;    return true;
          case 1:               ss = SS_SENSORS; return true;
          case 2:               ss = SS_MAIN;    return true; // "About" placeholder
        }
      }
      return false;                              // Esc → launcher
    case SS_SENSORS:
      if (k == KEY_ESC) { ss = SS_MAIN; }
      return true;
    case SS_WIFI:
      if (k == KEY_UP)   { wifi_sel = (wifi_sel - 1 + SS_WIFI_N) % SS_WIFI_N; }
      if (k == KEY_DOWN) { wifi_sel = (wifi_sel + 1) % SS_WIFI_N; }
      if (k == KEY_ENTER) {
        if (wifi_sel == 0) start_scan();
        else if (wifi_sel == 1) { known_sel = 0; ss = SS_KNOWN; }
        else                    { ss = SS_MAIN; }
      }
      if (k == KEY_ESC) { ss = SS_MAIN; }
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
      if (k == KEY_ESC) { ss = SS_WIFI; }
      return true;
    case SS_SCAN:
      if (k == KEY_ESC) { WiFi.scanDelete(); ss = SS_WIFI; return true; }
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
      if (k == KEY_ESC) { WiFi.scanDelete(); ss = SS_WIFI; }
      return true;
    }
    case SS_PASS:
      if (k == KEY_BKSP || k == 0x7F) {
        if (pass_input.length() > 0) pass_input.remove(pass_input.length() - 1);
      } else if (k == KEY_ENTER) {
        start_connect();
      } else if (k == KEY_LEFT) {
        pass_show = !pass_show;
      } else if (k == KEY_ESC) {
        ss = SS_PICK;
      } else if (k >= 32 && k < 127) {
        pass_input += (char)k;
      }
      return true;
    case SS_CONNECT:
      if (k == KEY_ESC) { WiFi.disconnect(false, true); ss = SS_WIFI; }
      return true;
    case SS_RESULT:
      if (k == KEY_ENTER || k == KEY_ESC) { ss = SS_WIFI; }
      return true;
  }
  return false;
}

static void settings_render()
{
  // async scan/connect state ticks each render
  if (ss == SS_SCAN)    ss_tick_scan();
  if (ss == SS_CONNECT) ss_tick_connect();

  switch (ss) {
    case SS_MAIN:    ss_render_main();    break;
    case SS_SENSORS: ss_render_sensors(); break;
    case SS_WIFI:    ss_render_wifi();    break;
    case SS_SCAN:    ss_render_scanning();break;
    case SS_PICK:    ss_render_pick();    break;
    case SS_KNOWN:   ss_render_known();   break;
    case SS_PASS:    ss_render_pass();    break;
    case SS_CONNECT: ss_render_connect(); break;
    case SS_RESULT:  ss_render_result();  break;
  }
}

// ============================================================================
//   LAUNCHER
// ============================================================================

static App terminal_app = { "Terminal", "type + Enter + scroll",
                            terminal_enter, terminal_key, terminal_render };
static App settings_app = { "Settings", "wifi + sensors + uptime",
                            settings_enter, settings_key, settings_render };
static App *apps[] = { &terminal_app, &settings_app };
static constexpr int N_APPS = sizeof(apps) / sizeof(apps[0]);

static int launcher_sel = 0;
static int current_app  = -1;

static void launcher_render()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1);
  u8g2->setFont(u8g2_font_logisoso28_tr);
  u8g2->drawStr(LEFT_PAD, 40, "RLCD DECK");
  u8g2->setFont(u8g2_font_6x13_tf);
  u8g2->drawStr(LEFT_PAD, 58, "up/down + Enter");
  u8g2->drawHLine(0, 68, SCREEN_W);
  u8g2->setFont(u8g2_font_10x20_tf);
  int y = 100;
  for (int i = 0; i < N_APPS; i++) {
    const char *marker = (i == launcher_sel) ? ">" : " ";
    char line[64];
    snprintf(line, sizeof(line), "%s %s", marker, apps[i]->name);
    u8g2->drawStr(LEFT_PAD, y, line);
    u8g2->setFont(u8g2_font_6x13_tf);
    u8g2->drawStr(LEFT_PAD + 24, y + 14, apps[i]->tagline);
    u8g2->setFont(u8g2_font_10x20_tf);
    y += 44;
  }
  u8g2->setFont(u8g2_font_6x13_tf);
  char footer[64]; bool wifi_ok = (WiFi.status() == WL_CONNECTED);
  snprintf(footer, sizeof(footer), "WiFi: %s   %s",
           wifi_ok ? "on" : "off",
           wifi_ok ? WiFi.localIP().toString().c_str() : "-");
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8, footer);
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
  Serial.printf("[boot] %d saved wifi network(s)\r\n", known_count);
  if (known_count > 0) wifi_multi.run();

  launcher_render();
}

void loop()
{
  Wire.requestFrom((uint8_t)CARDKB_ADDR, (uint8_t)1);
  if (Wire.available()) {
    uint8_t k = Wire.read();
    if (k != 0) {
      Serial.printf("[key] 0x%02X in %s\r\n",
                    k, current_app < 0 ? "launcher" : apps[current_app]->name);
      if (current_app >= 0 && k == KEY_ESC) {
        bool kept = apps[current_app]->handle_key(k);
        if (!kept) current_app = -1;      // app didn't consume Esc → exit
      } else if (current_app < 0) {
        launcher_key(k);
      } else {
        apps[current_app]->handle_key(k);
      }
      dirty = true;
    }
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

  delay(15);
}
