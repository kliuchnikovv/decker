// Sleep screen — the supplied lying cat, shown when the deck goes to sleep.
// During light sleep the MCU is halted and the reflective ST7305 just holds the
// last frame, so "animation" is a brief transition on either side of the sleep:
//   - falling asleep: a gentle breathing bob + staged "Zzz", freezing on the
//     rest frame the panel keeps on screen the whole time it sleeps;
//   - waking: a little startle (the cat lifts and settles) as the Zzz vanish.
// All motion translates the whole sprite; a per-pixel morph would tear a 1-bit
// sprite. Sprite from catsleep.h (tools/mascot/gen_sleep.py).
#include "deck_core_internal.h"
#include "catsleep.h"
#include <math.h>

using namespace deck;

namespace deck {

// Sprite sits centred, a little above the middle; hint text below it.
static const int CAT_X = (SCREEN_W - CATSLEEP_W) / 2;
static const int CAT_Y = 95;

// Rising "Zzz" to the upper-right of the cat: up to `n` (0..3) ascending Z's,
// each larger than the last. `dy` shifts the whole stack up (drift while dozing).
static void draw_zzz(int n, int dy)
{
  const int zx = CAT_X + CATSLEEP_W - 4;
  const int zy = CAT_Y - dy;
  const uint8_t *fonts[3] = { u8g2_font_6x12_tf, u8g2_font_7x14_tf, u8g2_font_10x20_tf };
  const int ox[3] = { 0, 6, 14 };
  const int oy[3] = { 0, -11, -26 };
  for (int i = 0; i < n && i < 3; i++) {
    u8g2->setFont(fonts[i]);
    u8g2->drawStr(zx + ox[i], zy + oy[i], "Z");
  }
}

static void draw_hint()
{
  u8g2->setFont(u8g2_font_6x13_tf);
  const char *l = "press side button to wake";
  u8g2->drawStr((SCREEN_W - u8g2->getStrWidth(l)) / 2, 178, l);
}

static void draw_cat(int y)
{
  u8g2->setDrawColor(1);
  u8g2->drawBitmap(CAT_X, y, CATSLEEP_STRIDE, CATSLEEP_H, catsleep_bits);
}

// Falling asleep: ~1.1s of gentle breathing + pulsing Zzz, then the still rest
// frame that the reflective panel holds throughout light sleep.
void sleep_anim_enter()
{
  if (!u8g2) return;
  const int STEPS = 16;
  for (int s = 0; s < STEPS; s++) {
    u8g2->clearBuffer();
    int bob = (s % 4 < 2) ? 0 : 1;            // slow 1px breathing
    draw_cat(CAT_Y + bob);
    draw_zzz(1 + (s % 3), 0);                  // Zzz pulse 1->2->3
    draw_hint();
    u8g2->sendBuffer();
    delay(70);
  }
  // Final resting frame kept on the panel while asleep.
  u8g2->clearBuffer();
  draw_cat(CAT_Y);
  draw_zzz(3, 0);
  draw_hint();
  u8g2->sendBuffer();
}

// Waking: a quick startle arc (cat lifts then settles) while the Zzz fade out.
void sleep_anim_wake()
{
  if (!u8g2) return;
  const int STEPS = 9;
  for (int s = 0; s < STEPS; s++) {
    u8g2->clearBuffer();
    int lift = (int)lroundf(6.0f * sinf((float)M_PI * s / (STEPS - 1)));  // 0..6..0
    draw_cat(CAT_Y - lift);
    int n = 3 - (s * 4 / STEPS);              // Zzz vanish 3..0
    if (n > 0) draw_zzz(n, 0);
    u8g2->sendBuffer();
    delay(55);
  }
}

}  // namespace deck
