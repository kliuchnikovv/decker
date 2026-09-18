// Mascot — a small Claude-style sitting cat, tail up, drawn with primitives so
// the animation (tail sway, blink, ear twitch) is parametric rather than a set
// of stored bitmap frames. Monochrome silhouette: filled black body with the
// eyes/nose knocked out in white. Frame phase comes from millis(), so callers
// just need the periodic ~5fps repaint the core already does.
//
// All geometry is kept within a MASCOT_W x MASCOT_H box measured from (x,top)
// (top-left) — ears at the very top row, paws at the very bottom — so callers
// can place it against a status bar / divider without clipping.
#include "deck_core_internal.h"
#include <math.h>

using namespace deck;

namespace deck {

// A thick curved tail: sample a quadratic Bezier (base -> control -> tip) and
// stamp a disc at each step. `sway` shifts the control/tip sideways for motion.
static void draw_tail(int bx, int by, float sway)
{
  const int baseX = bx + 30, baseY = by + 33;    // where the tail leaves the body
  const int tipX  = bx + 42 + (int)sway, tipY = by + 4;
  const int ctlX  = bx + 47 + (int)(sway * 1.5f), ctlY = by + 16;
  for (int i = 1; i <= 12; i++) {
    float t = i / 12.0f, u = 1.0f - t;
    int qx = (int)(u * u * baseX + 2 * u * t * ctlX + t * t * tipX);
    int qy = (int)(u * u * baseY + 2 * u * t * ctlY + t * t * tipY);
    int r = (i > 8) ? 2 : 3;                      // taper the tip a touch
    u8g2->drawDisc(qx, qy, r);
  }
}

void draw_mascot(int x, int top)
{
  uint32_t t = millis();
  float sway   = sinf(t / 420.0f) * 4.0f;        // tail tip drift, +-4px
  bool  blink  = (t % 4200) < 180;               // brief blink every ~4.2s
  bool  twitch = (t % 6500) < 220;               // right-ear twitch every ~6.5s

  u8g2->setDrawColor(1);

  // Tail (behind the body).
  draw_tail(x, top, sway);

  // Body: bottom-heavy sitting blob (extends to the bottom row).
  u8g2->drawFilledEllipse(x + 18, top + 33, 13, 11);
  u8g2->drawBox(x + 7, top + 33, 24, 11);        // flatten the seated base

  // Front paws.
  u8g2->drawDisc(x + 12, top + 41, 3);
  u8g2->drawDisc(x + 24, top + 41, 3);

  // Head.
  u8g2->drawDisc(x + 18, top + 14, 11);

  // Ears (triangles); the right one flicks inward on a twitch. Apex sits on the
  // top row so nothing pokes above the box.
  u8g2->drawTriangle(x + 6,  top + 7, x + 10, top + 0, x + 16, top + 6);
  if (twitch)
    u8g2->drawTriangle(x + 20, top + 6, x + 26, top + 3, x + 30, top + 8);
  else
    u8g2->drawTriangle(x + 20, top + 6, x + 26, top + 0, x + 30, top + 7);

  // Face knocked out in white.
  u8g2->setDrawColor(0);
  if (blink) {
    u8g2->drawHLine(x + 11, top + 14, 5);
    u8g2->drawHLine(x + 21, top + 14, 5);
  } else {
    u8g2->drawDisc(x + 13, top + 13, 2);
    u8g2->drawDisc(x + 23, top + 13, 2);
  }
  u8g2->drawTriangle(x + 17, top + 18, x + 21, top + 18, x + 19, top + 21);  // nose
  u8g2->setDrawColor(1);

  // Whiskers.
  u8g2->drawLine(x + 8,  top + 19, x + 15, top + 20);
  u8g2->drawLine(x + 8,  top + 22, x + 15, top + 22);
  u8g2->drawLine(x + 28, top + 19, x + 21, top + 20);
  u8g2->drawLine(x + 28, top + 22, x + 21, top + 22);
}

}  // namespace deck
