// Mascot — 48x48 chunky-pixel sitting calico cat + 2-paw Bongo drumming:
// sitting idle/tail/blink/ear/purr (0..5) and 2-paw bongo up/L/R/both (6..9).
#include "deck_core_internal.h"
#include "cat48_anim.h"

using namespace deck;

namespace deck {

static void draw_bubble(int catx, int caty, const char *msg)
{
  u8g2->setFont(u8g2_font_6x10_tf);
  int tw = u8g2->getStrWidth(msg);
  int bw = tw + 10, bh = 15;
  int bx = catx - bw - 6;
  int by = caty + 6;
  if (bx < 2) bx = 2;

  u8g2->setDrawColor(0); u8g2->drawBox(bx, by, bw, bh);
  u8g2->setDrawColor(1); u8g2->drawRFrame(bx, by, bw, bh, 3);
  u8g2->drawStr(bx + 5, by + bh - 4, msg);
  int ty = by + bh / 2;
  u8g2->drawTriangle(bx + bw - 1, ty - 3, bx + bw - 1, ty + 3, bx + bw + 5, ty);
}

// 48-tick choreography at 180 ms/tick (~8.6 s per cycle).
static const uint8_t kMascotSeq[48] = {
  // 0..11: sitting + tail wag + blink + ear twitch
  0, 0, 1, 2, 1, 0, 3, 0, 4, 0, 1, 2,
  // 12..25: 2-paw Bongo drumming! (left, right, both up, both slap)
  6, 7, 8, 7, 8, 6, 9, 6, 7, 8, 7, 8, 6, 9,
  // 26..35: back to sitting + blink + tail wag
  0, 0, 3, 0, 1, 2, 1, 0, 3, 0,
  // 36..47: happy purr ^ ^ + settle
  5, 5, 5, 5, 5, 0, 1, 2, 1, 0, 0, 0
};

void draw_mascot(int x, int top)
{
  uint32_t t = millis();
  uint32_t tick = t / 180;
  int step = (int)(tick % 48);
  int cycle = (int)(tick / 48);
  int frame = kMascotSeq[step];
  if (frame >= CAT48_FRAMES) frame = 0;

  u8g2->setDrawColor(1);
  u8g2->drawBitmap(x, top, CAT48_STRIDE, CAT48_H, cat48_anim[frame]);

  if (step >= 12 && step <= 25) {
    draw_bubble(x, top, "pat!");
  } else if (step >= 36 && step <= 40) {
    draw_bubble(x, top, (cycle & 1) ? "purr" : "meow");
  }
}

}  // namespace deck
