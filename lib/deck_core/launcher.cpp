// Launcher: self-registering app list (REGISTER_APP), selection state, render/key.
// (Relocated from src/main.cpp ~2350-2354, 2417-2462.)
#include "deck_core_internal.h"
#include <vector>
#include <algorithm>
#include <cstring>

using namespace deck;   // u8g2, SCREEN_W, LEFT_PAD, draw_status_bar, ...

std::vector<App*> &deck_app_list() { static std::vector<App*> v; return v; }
void deck_register_app(App *a) { deck_app_list().push_back(a); }

void launcher_sort()
{
  auto &v = deck_app_list();
  std::sort(v.begin(), v.end(), [](App *x, App *y){
    if (x->order != y->order) return x->order < y->order;
    return strcmp(x->name, y->name) < 0;
  });
}

int launcher_sel = 0;
int current_app  = -1;

void launcher_render()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_logisoso28_tr);
  {
    const char *title = "Decker";
    // Title left-aligned; the mascot sits in the right of the header zone.
    int zone_top = 18, zone_bot = 62;
    int ascent = u8g2->getAscent();
    int baseline = (zone_top + zone_bot + ascent) / 2;
    u8g2->drawStr(LEFT_PAD + 6, baseline, title);
  }
  // Animated mascot in the right of the header zone (status bar ends at 18,
  // divider at 64 — the cat sits between them, feet resting on the divider).
  deck::draw_mascot(SCREEN_W - deck::MASCOT_W - 12, 16);
  u8g2->drawHLine(0, 64, SCREEN_W);
  int y = 96;
  int row_h = 44;
  int n_apps = (int)deck_app_list().size();
  for (int i = 0; i < n_apps; i++) {
    App *a = deck_app_list()[i];
    bool sel = (i == launcher_sel);
    if (sel) {
      u8g2->setDrawColor(1);
      u8g2->drawBox(0, y - 18, SCREEN_W, row_h - 6);
      u8g2->setDrawColor(0);
    }
    if (a->icon) {
      u8g2->setFont(u8g2_font_nerd15_tf);
      u8g2->drawGlyph(LEFT_PAD, y - 2, a->icon);
    }
    u8g2->setFont(u8g2_font_10x20_tf);
    u8g2->drawStr(LEFT_PAD + 24, y, a->name);
    u8g2->setFont(u8g2_font_6x13_tf);
    u8g2->drawStr(LEFT_PAD + 24, y + 14, a->tagline);
    if (sel) u8g2->setDrawColor(1);
    y += row_h;
  }
  u8g2->sendBuffer();
}

void launcher_key(uint8_t k)
{
  int n_apps = (int)deck_app_list().size();
  if (k == KEY_UP   || k == KEY_WHEEL_UP)   launcher_sel = (launcher_sel - 1 + n_apps) % n_apps;
  if (k == KEY_DOWN || k == KEY_WHEEL_DOWN) launcher_sel = (launcher_sel + 1) % n_apps;
  if (k == KEY_ENTER) {
    current_app = launcher_sel;
    deck_app_list()[current_app]->enter();
  }
}
