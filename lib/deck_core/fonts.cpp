// SSH-terminal mono font table + picker persistence.
// (Relocated from src/main.cpp ~1300-1313, 1626-1638.)
//
// term_apply_font() itself now lives in app-ssh (Task 5) — it reaches into the
// VT-emulator globals that are private to that app. Core only tracks which font
// is selected and fires a callback the app registers, so core never calls an
// app symbol directly.
#include "deck_core_internal.h"

static void (*s_term_font_cb)() = nullptr;

extern const uint8_t u8g2_font_6x12_tf[];
extern const uint8_t u8g2_font_7x14_tf[];
extern const uint8_t u8g2_font_profont15_tf[];
extern const uint8_t u8g2_font_9x15_tf[];
extern const uint8_t u8g2_font_10x20_tf[];

const deck::TermFont TERM_FONTS[] = {
  { u8g2_font_6x12_tf,      6, 12, "6x12   small" },
  { u8g2_font_7x14_tf,      7, 14, "7x14   compact" },
  { u8g2_font_profont15_tf, 7, 15, "profont15 (default)" },
  { u8g2_font_9x15_tf,      9, 15, "9x15   wide" },
  { u8g2_font_10x20_tf,    10, 20, "10x20  big" },
};
const int TERM_FONT_N = sizeof(TERM_FONTS) / sizeof(TERM_FONTS[0]);
int term_font_sel = 2;

void term_font_load()
{
  Preferences prefs;
  prefs.begin("settings", true);
  int f = prefs.getUChar("font", 2);
  prefs.end();
  term_font_sel = (f >= 0 && f < TERM_FONT_N) ? f : 2;
}
void term_font_save()
{
  Preferences prefs;
  prefs.begin("settings", false);
  prefs.putUChar("font", (uint8_t)term_font_sel);
  prefs.end();
}

namespace deck {
  const TermFont &term_font() { return TERM_FONTS[term_font_sel]; }
  void set_term_font_cb(void (*cb)()) { s_term_font_cb = cb; }
}

void deck_fire_term_font_cb() { if (s_term_font_cb) s_term_font_cb(); }
