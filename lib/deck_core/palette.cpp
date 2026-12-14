// Command Palette: global quick-action overlay toggled via CardKB Fn+Esc
// (0x80) from anywhere.
#include "deck_core_internal.h"
#include <cstdio>
#include <cstring>

using namespace deck;

static bool g_open = false;
static int  g_sel  = 0;
static int  g_top  = 0;

enum FixedAction : int {
  ACT_THEME = 0,
  ACT_SOUND,
  ACT_VOLUME,
  ACT_TAILSCALE,
  ACT_C6_RADIO,
  ACT_SLEEP,
  ACT_FIXED_N,
};

static int total_items()
{
  int n_apps = (int)deck_app_list().size();
  int extra_launcher = (current_app >= 0) ? 2 : 0;
  return ACT_FIXED_N + extra_launcher + n_apps;
}

bool palette_is_open() { return g_open; }

void palette_close() { g_open = false; }

void palette_toggle()
{
  g_open = !g_open;
  if (g_open) {
    int n = total_items();
    if (g_sel >= n) g_sel = 0;
    if (g_top > g_sel) g_top = g_sel;
  }
}

static void format_item(int idx, char *label, size_t lcap, char *val, size_t vcap)
{
  val[0] = '\0';
  switch (idx) {
    case ACT_THEME:
      snprintf(label, lcap, "Theme");
      snprintf(val, vcap, "%s", theme_is_dark() ? "Dark" : "Light");
      return;
    case ACT_SOUND:
      snprintf(label, lcap, "Sound");
      snprintf(val, vcap, "%s", audio_enabled() ? "ON" : "OFF");
      return;
    case ACT_VOLUME:
      snprintf(label, lcap, "Volume");
      snprintf(val, vcap, "%d%%", audio_volume());
      return;
    case ACT_TAILSCALE: {
      snprintf(label, lcap, "Tailscale");
      const c6_status_t *cs = c6_status_cached();
      if (!net_link_up())        snprintf(val, vcap, "no C6");
      else if (!ts_is_enabled()) snprintf(val, vcap, "off");
      else if (cs->vpn_state[0]) snprintf(val, vcap, "%.12s", cs->vpn_state);
      else                       snprintf(val, vcap, "connecting");
      return;
    }
    case ACT_C6_RADIO:
      snprintf(label, lcap, "C6 Radio");
      snprintf(val, vcap, "%s", c6_role() == C6Role::Sniffer ? "Sniffer" : "Gateway");
      return;
    case ACT_SLEEP:
      snprintf(label, lcap, "Sleep now");
      snprintf(val, vcap, "LPM");
      return;
    default:
      break;
  }

  int pos = idx - ACT_FIXED_N;
  if (current_app >= 0) {
    if (pos == 0) {
      snprintf(label, lcap, "Go: Launcher");
      snprintf(val, vcap, "suspend");
      return;
    }
    if (pos == 1) {
      snprintf(label, lcap, "Close active");
      snprintf(val, vcap, "exit");
      return;
    }
    pos -= 2;
  }
  auto &apps = deck_app_list();
  if (pos >= 0 && pos < (int)apps.size()) {
    snprintf(label, lcap, "Go: %s", apps[pos]->name);
    if (pos == current_app)                 snprintf(val, vcap, "active");
    else if (deck_app_is_suspended(pos))    snprintf(val, vcap, "bg");
  }
}

static void run_action(int idx, int dir)
{
  switch (idx) {
    case ACT_THEME:
      set_theme_dark(!theme_is_dark());
      return;
    case ACT_SOUND:
      audio_set_enabled(!audio_enabled());
      if (audio_enabled()) audio_notify(NOTIFY_BELL);
      return;
    case ACT_VOLUME: {
      int v = audio_volume() + (dir != 0 ? dir * 10 : 10);
      if (dir == 0 && audio_volume() >= 100) v = 10;
      if (v < 0) v = 0;
      if (v > 100) v = 100;
      audio_set_volume(v);
      audio_notify(NOTIFY_BELL);
      return;
    }
    case ACT_TAILSCALE:
      if (dir == 0) ts_set_enabled(!ts_is_enabled());
      return;
    case ACT_C6_RADIO:
      if (dir == 0) {
        if (c6_role() == C6Role::Sniffer) deck::net_link_request_gateway();
        else                              deck::net_link_request_sniffer();
      }
      return;
    case ACT_SLEEP:
      if (dir == 0) {
        g_open = false;
        deck_request_sleep();
      }
      return;
    default:
      break;
  }

  int pos = idx - ACT_FIXED_N;
  if (current_app >= 0) {
    if (pos == 0) {
      g_open = false;
      deck_switch_app(-1, true);
      return;
    }
    if (pos == 1) {
      g_open = false;
      deck_close_app(current_app);
      return;
    }
    pos -= 2;
  }
  auto &apps = deck_app_list();
  if (pos >= 0 && pos < (int)apps.size()) {
    if (dir < 0 && deck_app_is_suspended(pos)) {
      deck_close_app(pos);
      deck::toast("Closed background app", 1500);
      return;
    }
    if (dir != 0) return;
    g_open = false;
    if (pos != current_app) deck_switch_app(pos, true);
  }
}

bool palette_key(uint8_t k)
{
  if (!g_open) return false;
  int n = total_items();
  if (n <= 0) { g_open = false; return true; }

  switch (k) {
    case CK_ESC:
      g_open = false;
      return true;
    case KEY_UP:
    case KEY_WHEEL_UP:
      g_sel = (g_sel - 1 + n) % n;
      return true;
    case KEY_DOWN:
    case KEY_WHEEL_DOWN:
      g_sel = (g_sel + 1) % n;
      return true;
    case KEY_LEFT:
      run_action(g_sel, -1);
      return true;
    case KEY_RIGHT:
      run_action(g_sel, +1);
      return true;
    case KEY_ENTER:
      run_action(g_sel, 0);
      return true;
    default:
      return true;
  }
}

void palette_render()
{
  u8g2->clearBuffer();
  u8g2->setDrawColor(1);
  draw_status_bar();

  // Centered Cyberdeck OS modal card: x=20..380, y=24..286
  const int mx = 20, my = 24, mw = SCREEN_W - 40, mh = 262;
  u8g2->drawRFrame(mx, my, mw, mh, 6);

  // Header inside modal
  u8g2->setFont(u8g2_font_6x13B_tf);
  u8g2->drawStr(mx + 12, my + 18, "COMMAND PALETTE");
  const char *pill = "ESC CLOSE";
  u8g2->setFont(u8g2_font_6x10_tf);
  int pw = u8g2->getStrWidth(pill) + 10;
  u8g2->drawRFrame(mx + mw - 10 - pw, my + 6, pw, 14, 3);
  u8g2->drawStr(mx + mw - 10 - pw + 5, my + 16, pill);
  u8g2->drawHLine(mx + 10, my + 26, mw - 20);

  // Scrollable list (7 visible rows)
  const int n = total_items();
  const int max_vis = 7;
  const int row_h = 26;
  if (g_sel < g_top) g_top = g_sel;
  if (g_sel >= g_top + max_vis) g_top = g_sel - max_vis + 1;
  if (g_top < 0) g_top = 0;

  int y = my + 34;
  for (int i = g_top; i < n && i < g_top + max_vis; i++) {
    bool sel = (i == g_sel);
    if (sel) {
      u8g2->setDrawColor(1);
      u8g2->drawRBox(mx + 10, y, mw - 20, row_h - 2, 4);
      u8g2->setDrawColor(0);
    }
    char lbl[40], val[24];
    format_item(i, lbl, sizeof(lbl), val, sizeof(val));
    u8g2->setFont(u8g2_font_7x14_tf);
    u8g2->drawStr(mx + 18, y + 16, lbl);
    if (val[0]) {
      u8g2->setFont(u8g2_font_6x12_tf);
      int vw = u8g2->getStrWidth(val);
      u8g2->drawStr(mx + mw - 18 - vw, y + 16, val);
    }
    u8g2->setDrawColor(1);
    y += row_h + 2;
  }

  // Modal footer hint
  u8g2->drawHLine(mx + 10, my + mh - 24, mw - 20);
  u8g2->setFont(u8g2_font_6x10_tf);
  u8g2->drawStr(mx + 12, my + mh - 9, "UP/DN nav   LT/RT adj   ENTER run   ESC close");
  u8g2->sendBuffer();
}
