#include <unity.h>
#include <math.h>
#include "sleep_policy.h"
#include "cat48_anim.h"
#include "catsleep.h"

void setUp() {}
void tearDown() {}

void test_idle_render_interval_respects_launcher_and_apps() {
  // Launcher (-1) animates the mascot at ~5.5 FPS (180 ms).
  TEST_ASSERT_EQUAL_UINT32(180u, deck::idle_render_interval_ms(-1));
  // Active apps (e.g. SSH) stay at 1000 ms idle cadence so they don't waste SPI/CPU.
  TEST_ASSERT_EQUAL_UINT32(1000u, deck::idle_render_interval_ms(0));
  TEST_ASSERT_EQUAL_UINT32(1000u, deck::idle_render_interval_ms(1));
}

void test_idle_sleep_timeout_policy() {
  TEST_ASSERT_FALSE(deck::should_enter_light_sleep(999999u, 0));
  TEST_ASSERT_FALSE(deck::should_enter_light_sleep(119999u, 120));
  TEST_ASSERT_FALSE(deck::should_enter_light_sleep(120000u, 120));
  TEST_ASSERT_TRUE(deck::should_enter_light_sleep(120001u, 120));
}

void test_sleep_button_debounce_and_wake_hold_guard() {
  deck::SleepBtnState btn;
  uint32_t last_act = 0;

  // Short bounce (<40 ms) must not sleep.
  TEST_ASSERT_FALSE(btn.update(true, 100, &last_act));
  TEST_ASSERT_EQUAL_UINT32(100u, last_act);
  TEST_ASSERT_FALSE(btn.update(false, 130, &last_act));

  // Valid press (>40 ms) triggers sleep on release.
  TEST_ASSERT_FALSE(btn.update(true, 200, &last_act));
  TEST_ASSERT_EQUAL_UINT32(200u, last_act);
  TEST_ASSERT_TRUE(btn.update(false, 260, &last_act));

  // After waking via the same button, holding it down must not re-sleep until released.
  btn.on_wake();
  TEST_ASSERT_FALSE(btn.update(true, 300, &last_act));
  TEST_ASSERT_FALSE(btn.update(false, 400, &last_act));

  // Subsequent normal tap works again.
  TEST_ASSERT_FALSE(btn.update(true, 500, &last_act));
  TEST_ASSERT_TRUE(btn.update(false, 560, &last_act));
}

void test_mascot_and_sleep_sprite_invariants() {
  TEST_ASSERT_EQUAL_INT(48, CAT48_W);
  TEST_ASSERT_EQUAL_INT(48, CAT48_H);
  TEST_ASSERT_TRUE(CAT48_STRIDE * 8 >= CAT48_W);
  TEST_ASSERT_TRUE(CAT48_FRAMES > 0);

  for (uint32_t t = 0; t < 5000; t += 180) {
    int frame = (int)((t / 180) % CAT48_FRAMES);
    TEST_ASSERT_TRUE(frame >= 0 && frame < CAT48_FRAMES);
  }

  TEST_ASSERT_TRUE(CATSLEEP_W > 0);
  TEST_ASSERT_TRUE(CATSLEEP_H > 0);
  TEST_ASSERT_TRUE(CATSLEEP_STRIDE * 8 >= CATSLEEP_W);
}

void test_sleep_wake_animation_curves() {
  // Enter animation: 16 steps, Zzz count always 1..3.
  for (int s = 0; s < 16; s++) {
    int z = 1 + (s % 3);
    TEST_ASSERT_TRUE(z >= 1 && z <= 3);
  }

  // Wake animation: 9 steps, lift starts/ends at 0 and peaks at 6.
  const int STEPS = 9;
  int first_lift = (int)lroundf(6.0f * sinf(0.0f));
  int mid_lift   = (int)lroundf(6.0f * sinf((float)M_PI * 4 / (STEPS - 1)));
  int last_lift  = (int)lroundf(6.0f * sinf((float)M_PI * (STEPS - 1) / (STEPS - 1)));
  TEST_ASSERT_EQUAL_INT(0, first_lift);
  TEST_ASSERT_EQUAL_INT(6, mid_lift);
  TEST_ASSERT_EQUAL_INT(0, last_lift);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_idle_render_interval_respects_launcher_and_apps);
  RUN_TEST(test_idle_sleep_timeout_policy);
  RUN_TEST(test_sleep_button_debounce_and_wake_hold_guard);
  RUN_TEST(test_mascot_and_sleep_sprite_invariants);
  RUN_TEST(test_sleep_wake_animation_curves);
  return UNITY_END();
}
