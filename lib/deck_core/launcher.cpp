// Launcher 2.0 (Cyberdeck OS, E2): header with clock + network pill + cat mascot,
// non-empty category tabs, 2-column app grid, and telemetry/tagline footer.
#include "deck_core_internal.h"
#include "launcher_model.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <vector>

using namespace deck;

std::vector<App*> &deck_app_list() { static std::vector<App*> v; return v; }
void deck_register_app(App *a) { deck_app_list().push_back(a); }

static LauncherModel g_model;
int launcher_sel = 0;
int current_app  = -1;

static const char *const kCatNames[LauncherModel::MAX_CATS] = {
  "Apps", "Net/RF", "Games", "System"
};

static void sync_model()
{
  auto &apps = deck_app_list();
  std::vector<LauncherItem> items;
  items.reserve(apps.size());
  for (int i = 0; i < (int)apps.size(); i++) {
    items.push_back({ i, static_cast<uint8_t>(apps[i]->category) });
  }
  g_model.set_items(items);
  int g = g_model.selected_global_idx();
  if (g >= 0) launcher_sel = g;
}

void launcher_sort()
{
  auto &v = deck_app_list();
  std::sort(v.begin(), v.end(), [](App *x, App *y){
    if (x->order != y->order) return x->order < y->order;
    return strcmp(x->name, y->name) < 0;
  });
  sync_model();
}

// Cache SHTC3 temperature so the 180 ms mascot loop never blocks on I2C.
static void format_cached_temp(char *out, size_t cap)
{
  static uint32_t last_ms = 0;
  static bool     has_val = false;
  static float    last_t  = 0.0f;

  uint32_t now = millis();
  if (!has_val || (now - last_ms) >= 15000U) {
    last_ms = now;
    float t = 0.0f, rh = 0.0f;
    if (env_read(&t, &rh)) {
      last_t = t;
      has_val = true;
    }
  }
  if (has_val) snprintf(out, cap, "%.1fC", last_t);
  else         out[0] = '\0';
}

static void draw_status_pill(const c6_status_t *st)
{
  const char *label = "OFFLINE";
  bool filled = false;
  switch (net_link_state()) {
    case NET_LINK_STATE_SNIFFER_ROLE: label = "SNIFFER"; filled = true; break;
    case NET_LINK_STATE_CONNECTING:   label = "LINKING"; break;
    case NET_LINK_STATE_UP:
      label = (st && st->wifi_up) ? "ONLINE" : "NO WIFI";
      break;
    case NET_LINK_STATE_DOWN:
    default:
      label = "OFFLINE";
      break;
  }

  u8g2->setFont(u8g2_font_6x10_tf);
  int tw = u8g2->getStrWidth(label);
  int pw = tw + 12;
  int ph = 15;
  int px = SCREEN_W - 16 - pw;
  int py = 11;

  if (filled) {
    u8g2->setDrawColor(1);
    u8g2->drawRBox(px, py, pw, ph, 4);
    u8g2->setDrawColor(0);
  } else {
    u8g2->setDrawColor(1);
    u8g2->drawRFrame(px, py, pw, ph, 4);
  }
  u8g2->drawStr(px + 6, py + 11, label);
  u8g2->setDrawColor(1);
}

static void draw_header()
{
  const c6_status_t *st = c6_status_cached();

  u8g2->setDrawColor(1);
  u8g2->setFont(u8g2_font_6x13B_tf);
  u8g2->drawStr(16, 22, "DECKER OS");

  draw_status_pill(st);

  time_t now = time(nullptr);
  bool time_ok = (now > 1577836800L);
  struct tm tmv {};
  if (time_ok) localtime_r(&now, &tmv);

  char clk[8] = "--:--";
  if (time_ok) snprintf(clk, sizeof(clk), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
  u8g2->setFont(u8g2_font_logisoso34_tn);
  u8g2->drawStr(15, 64, clk);

  char date_buf[24] = "NO TIME SYNC";
  if (time_ok) {
    static const char *const kDays[7] = {"SUN","MON","TUE","WED","THU","FRI","SAT"};
    static const char *const kMons[12] = {"JAN","FEB","MAR","APR","MAY","JUN",
                                          "JUL","AUG","SEP","OCT","NOV","DEC"};
    snprintf(date_buf, sizeof(date_buf), "%s %d %s %d",
             kDays[tmv.tm_wday % 7], tmv.tm_mday,
             kMons[tmv.tm_mon % 12], 1900 + tmv.tm_year);
  }

  char net_buf[24] = "no C6";
  if (net_link_state() == NET_LINK_STATE_SNIFFER_ROLE) {
    snprintf(net_buf, sizeof(net_buf), "802.15.4");
  } else if (net_link_up() && st && st->wifi_up) {
    snprintf(net_buf, sizeof(net_buf), "%.14s", st->ssid);
  } else if (net_link_state() == NET_LINK_STATE_UP) {
    snprintf(net_buf, sizeof(net_buf), "no wifi");
  } else if (net_link_state() == NET_LINK_STATE_CONNECTING) {
    snprintf(net_buf, sizeof(net_buf), "linking");
  }

  char sub[64];
  snprintf(sub, sizeof(sub), "%s  \xB7  %s%s%s",
           date_buf, net_buf,
           (st && strcmp(st->vpn_state, "connected") == 0) ? "  \xB7  VPN" : "",
           ble_active() ? "  \xB7  BLE" : "");
  u8g2->setFont(u8g2_font_6x12_tf);
  u8g2->drawStr(16, 82, sub);

  draw_mascot(SCREEN_W - 16 - MASCOT_W, 44);
  u8g2->setDrawColor(1);
  u8g2->drawHLine(16, 92, SCREEN_W - 32);
}

static void draw_tabs()
{
  const auto &cats = g_model.active_categories();
  int cx = 16;
  u8g2->setFont(u8g2_font_6x10_tf);
  for (int i = 0; i < (int)cats.size(); i++) {
    uint8_t c = cats[i];
    const char *lbl = (c == LauncherModel::CAT_ALL) ? "All"
                    : (c < LauncherModel::MAX_CATS) ? kCatNames[c]
                    : "Other";
    int tw = u8g2->getStrWidth(lbl);
    if (i == g_model.active_cat_pos()) {
      u8g2->setDrawColor(1);
      u8g2->drawRBox(cx, 98, tw + 10, 14, 3);
      u8g2->setDrawColor(0);
      u8g2->drawStr(cx + 5, 108, lbl);
      u8g2->setDrawColor(1);
    } else {
      u8g2->setDrawColor(1);
      u8g2->drawStr(cx + 5, 108, lbl);
    }
    cx += tw + 18;
  }
}

static void draw_grid()
{
  auto &apps = deck_app_list();
  const auto &cat_items = g_model.cat_items();
  const int col_w = 176, row_h = 30, gap = 6;
  const int x0 = 16, x1 = 208, y0 = 122;

  int start = g_model.page_start();
  int end   = g_model.page_end();
  for (int pos = start; pos < end; pos++) {
    int slot = pos - start;
    int col = slot % 2;
    int row = slot / 2;
    int x = col ? x1 : x0;
    int y = y0 + row * (row_h + gap);
    int gidx = cat_items[pos];
    App *a = apps[gidx];
    bool sel = (pos == g_model.sel_in_cat());

    if (sel) {
      u8g2->setDrawColor(1);
      u8g2->drawRBox(x, y, col_w, row_h, 4);
      u8g2->setDrawColor(0);
    } else {
      u8g2->setDrawColor(1);
    }

    if (a->icon) {
      u8g2->setFont(u8g2_font_nerd15_tf);
      u8g2->drawGlyph(x + 8, y + 20, a->icon);
    }
    u8g2->setFont(u8g2_font_7x14_tf);
    u8g2->drawStr(x + 30, y + 19, a->name);
    if (deck_app_is_suspended(gidx)) {
      u8g2->drawDisc(x + col_w - 10, y + 15, 3, U8G2_DRAW_ALL);
    }
    u8g2->setDrawColor(1);
  }

  int pages = g_model.total_pages();
  if (pages > 1) {
    int page = g_model.page();
    int dx = SCREEN_W / 2 - (pages * 10) / 2;
    for (int p = 0; p < pages; p++) {
      if (p == page) u8g2->drawDisc(dx + p * 10 + 4, 244, 2, U8G2_DRAW_ALL);
      else           u8g2->drawCircle(dx + p * 10 + 4, 244, 2, U8G2_DRAW_ALL);
    }
  }
}

static void draw_footer()
{
  u8g2->setDrawColor(1);
  u8g2->drawHLine(16, 260, SCREEN_W - 32);
  u8g2->setFont(u8g2_font_6x12_tf);

  char temp_s[16];
  format_cached_temp(temp_s, sizeof(temp_s));

  int pct = bat_percent();
  char bat_s[16];
  if (pct < 0) snprintf(bat_s, sizeof(bat_s), "--%%");
  else         snprintf(bat_s, sizeof(bat_s), "%s %d%%",
                        bat_is_charging() ? "CHG" : "BAT", pct);

  char right_s[32];
  if (temp_s[0]) snprintf(right_s, sizeof(right_s), "%s  %s", temp_s, bat_s);
  else           snprintf(right_s, sizeof(right_s), "%s", bat_s);

  int rw = u8g2->getStrWidth(right_s);
  u8g2->drawStr(SCREEN_W - 16 - rw, 280, right_s);

  int gidx = g_model.selected_global_idx();
  if (gidx >= 0 && gidx < (int)deck_app_list().size()) {
    const char *tag = deck_app_list()[gidx]->tagline;
    if (tag && tag[0]) {
      int max_w = SCREEN_W - 32 - rw - 12;
      char buf[48];
      snprintf(buf, sizeof(buf), "%s", tag);
      size_t len = strlen(buf);
      while (len > 0 && u8g2->getStrWidth(buf) > max_w) {
        buf[--len] = '\0';
      }
      u8g2->drawStr(16, 280, buf);
    }
  }
}

void launcher_render()
{
  if (g_model.selected_global_idx() < 0 && !deck_app_list().empty()) {
    sync_model();
  }
  u8g2->clearBuffer();
  u8g2->setDrawColor(1);
  draw_header();
  draw_tabs();
  draw_grid();
  draw_footer();
  u8g2->sendBuffer();
}

void launcher_key(uint8_t k)
{
  if (deck_app_list().empty()) return;
  if (g_model.selected_global_idx() < 0) sync_model();

  switch (k) {
    case KEY_LEFT:       g_model.move(NavDir::Left);      break;
    case KEY_RIGHT:      g_model.move(NavDir::Right);     break;
    case KEY_UP:         g_model.move(NavDir::Up);        break;
    case KEY_DOWN:       g_model.move(NavDir::Down);      break;
    case KEY_WHEEL_UP:   g_model.move(NavDir::WheelUp);   break;
    case KEY_WHEEL_DOWN: g_model.move(NavDir::WheelDown); break;
    case KEY_TAB:        g_model.move(NavDir::NextTab);   break;
    case KEY_ENTER: {
      int gidx = g_model.selected_global_idx();
      if (gidx >= 0 && gidx < (int)deck_app_list().size()) {
        deck_switch_app(gidx, false);
      }
      return;
    }
    default: break;
  }
  int g = g_model.selected_global_idx();
  if (g >= 0) launcher_sel = g;
}
