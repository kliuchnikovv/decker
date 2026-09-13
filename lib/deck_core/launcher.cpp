// Launcher: static app list (Task 1 keeps the old apps[]/N_APPS array — the
// REGISTER_APP self-registration switch is Task 2), selection state, render/key.
// (Relocated from src/main.cpp ~2350-2354, 2417-2462.)
#include "deck_core_internal.h"

using namespace deck;   // u8g2, SCREEN_W, LEFT_PAD, draw_status_bar, ...

App *apps[] = { &terminal_app, &sha_app, &btkbd_app, &settings_app };
const int N_APPS = sizeof(apps) / sizeof(apps[0]);

int launcher_sel = 0;
int current_app  = -1;

void launcher_render()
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

void launcher_key(uint8_t k)
{
  if (k == KEY_UP)   launcher_sel = (launcher_sel - 1 + N_APPS) % N_APPS;
  if (k == KEY_DOWN) launcher_sel = (launcher_sel + 1) % N_APPS;
  if (k == KEY_ENTER) {
    current_app = launcher_sel;
    apps[current_app]->enter();
  }
}
