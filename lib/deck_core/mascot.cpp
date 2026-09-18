// Mascot — the supplied 48x48 cat, animated by cycling frames derived from it
// (scratchpad/gen_anim.py): a gentle head nod + tail wag. Every few seconds a
// little "meow" speech bubble pops up beside the cat. Frames are row-major,
// MSB-first (u8g2 drawBitmap). Phase from millis(); the core repaints ~5fps.
#include "deck_core_internal.h"
#include "cat48_anim.h"

using namespace deck;

namespace deck {

// Small rounded speech bubble with a pointer aimed at the cat, drawn to its left.
static void draw_meow_bubble(int catx, int caty)
{
  const char *msg = "meow";
  u8g2->setFont(u8g2_font_6x10_tf);
  int tw = u8g2->getStrWidth(msg);
  int bw = tw + 10, bh = 15;
  int bx = catx - bw - 5;                 // sits just left of the cat
  int by = caty + 4;
  if (bx < 2) bx = 2;

  u8g2->setDrawColor(0); u8g2->drawBox(bx, by, bw, bh);      // clean interior
  u8g2->setDrawColor(1); u8g2->drawRFrame(bx, by, bw, bh, 3);
  u8g2->drawStr(bx + 5, by + bh - 4, msg);
  int ty = by + bh / 2;                                       // pointer to the cat
  u8g2->drawTriangle(bx + bw - 1, ty - 3, bx + bw - 1, ty + 3, bx + bw + 5, ty);
}

void draw_mascot(int x, int top)
{
  uint32_t t = millis();
  int frame = (int)((t / 180) % CAT48_FRAMES);
  u8g2->setDrawColor(1);
  u8g2->drawBitmap(x, top, CAT48_STRIDE, CAT48_H, cat48_anim[frame]);

  if ((t % 6500) < 1600) draw_meow_bubble(x, top);           // occasional "meow"
}

}  // namespace deck
