// Mascot — single static cat frame (cat48.h): 48x48, row-major, MSB-first, 1=ink.
// Drawn with u8g2 drawBitmap (MSB-first) rather than drawXBM (LSB-first).
// One frame for now, no animation — just to eyeball the sprite on the panel.
#include "deck_core_internal.h"
#include "cat48.h"

using namespace deck;

namespace deck {

void draw_mascot(int x, int top)
{
  u8g2->setDrawColor(1);
  u8g2->drawBitmap(x, top, 6 /* bytes/row */, 48, cat48);
}

}  // namespace deck
