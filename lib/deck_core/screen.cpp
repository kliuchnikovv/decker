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
