// Screen: pins, geometry, lcd/u8g2 bring-up. (Relocated from src/main.cpp ~18-40.)
#include "deck_core_internal.h"
#include "ST7305_U8g2.h"

static ST7305_U8g2 lcd(RLCD_SCK_PIN, RLCD_MOSI_PIN, RLCD_DC_PIN, RLCD_CS_PIN, RLCD_RST_PIN);

namespace deck {
  U8G2 *u8g2 = nullptr;

  void draw_page_header(const char *title, const char *pill)
  {
    u8g2->setDrawColor(1);
    u8g2->setFont(u8g2_font_10x20_tf);
    u8g2->drawStr(16, 46, title);
    if (pill && pill[0]) {
      u8g2->setFont(u8g2_font_6x10_tf);
      int pw = u8g2->getStrWidth(pill) + 12;
      int px = SCREEN_W - 16 - pw;
      u8g2->drawRFrame(px, 30, pw, 15, 4);
      u8g2->drawStr(px + 6, 41, pill);
    }
    u8g2->drawHLine(16, 54, SCREEN_W - 32);
  }

  void draw_hint_bar(const char *hint, const char *right)
  {
    u8g2->setDrawColor(1);
    u8g2->drawHLine(16, 272, SCREEN_W - 32);
    u8g2->setFont(u8g2_font_6x10_tf);
    if (right && right[0]) {
      int rw = u8g2->getStrWidth(right);
      u8g2->drawStr(SCREEN_W - 16 - rw, 289, right);
    }
    if (hint && hint[0]) {
      u8g2->drawStr(16, 289, hint);
    }
  }

  void draw_rounded_row_bg(int y_top, int h)
  {
    u8g2->setDrawColor(1);
    u8g2->drawRBox(16, y_top, SCREEN_W - 32, h, 4);
    u8g2->setDrawColor(0);
  }

  namespace panel_raw {
    void flush(const uint8_t *packed, int x_off, int y_off, int mapping)
    {
      lcd.rawFlush(packed, x_off, y_off, mapping);
    }
  }
}

void deck_screen_begin()
{
  lcd.begin(0, U8G2_R1);
  deck::u8g2 = lcd.getU8g2();
}

// Theme wrapper: the lcd instance is file-private here, so Settings flips the
// panel-wide inversion through this. dark = the default look (inversion on).
void deck_screen_set_theme(bool dark)
{
  lcd.setInvert(dark);
}

// --- sleep support ----------------------------------------------------------
// The ST7305 is a reflective panel with its own GRAM: the host writes a frame
// and the controller holds and refreshes it on its own (32 Hz in HPM, 1 Hz in
// LPM). Two things have to happen around the MCU's sleep window, otherwise the
// panel goes blank and stays blank until the deck is power-cycled:
//
//  1. The display pins must be HELD while the MCU sleeps. Light sleep powers
//     the TOP domain down; an un-held RST pad drops LOW, which hardware-resets
//     the ST7305 - and its power-on default is "display off". The frame is
//     gone, the panel is blank, and only a full re-init brings it back.
//  2. The panel should be in LPM (0x39) while asleep so it stops refreshing at
//     32 Hz; HPM (0x38) is restored on wake.
//
// After waking we re-assert display-on + HPM, because the controller may have
// been reset behind our back (or was left in LPM).
void deck_screen_sleep_prepare()
{
  lcd.sleepPrepare();
  lcd.sleepHoldPins();
}

void deck_screen_sleep_resume()
{
  lcd.sleepReleasePins();
  // sleepResume() re-runs the controller's init sequence, because the panel may
  // have been reset while we slept - and then it comes up with the power-on
  // inversion (0x21 = dark). Re-apply the user's theme afterwards.
  lcd.sleepResume();
  lcd.setInvert(deck::theme_is_dark());
}

// Ghost buster. ST7305 is a reflective bistable LCD — on burst-updated regions
// (fast scroll, lots of per-row changes) pixels don't fully flip and leave
// faded leftovers from previous frames. Toggling panel inversion forces every
// pixel to transition twice end-to-end, which refreshes the whole screen and
// clears ghost pixels. Delays are short enough (~60ms total) to be invisible
// as a user-perceivable "flash" between normal frames. Called periodically
// from the core render loop (see deck_loop).
void deck_screen_ghost_bust()
{
  // Only way to actually clear ST7305 ghosts is to force every pixel through
  // the opposite state and back — a brief panel-wide inversion flash. Caller
  // (deck_loop) rate-limits this to idle moments so the flash lands AFTER a
  // scroll/typing burst finishes, not during.
  bool dark = deck::theme_is_dark();
  lcd.setInvert(!dark);
  delay(25);
  lcd.setInvert(dark);
}
