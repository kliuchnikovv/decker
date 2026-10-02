// Screen: pins, geometry, lcd/u8g2 bring-up. (Relocated from src/main.cpp ~18-40.)
#include "deck_core_internal.h"
#include "ST7305_U8g2.h"

static ST7305_U8g2 lcd(RLCD_SCK_PIN, RLCD_MOSI_PIN, RLCD_DC_PIN, RLCD_CS_PIN, RLCD_RST_PIN);

namespace deck {
  U8G2 *u8g2 = nullptr;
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
