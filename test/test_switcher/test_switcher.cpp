#include <unity.h>
#include "app_switcher.h"

void setUp() {}
void tearDown() {}

void test_suspend_and_resume_mru_order() {
  deck::AppSwitcher sw;
  TEST_ASSERT_EQUAL_INT(-1, sw.suspend(1));
  TEST_ASSERT_EQUAL_INT(-1, sw.suspend(3));
  TEST_ASSERT_EQUAL_INT(2, sw.count());
  TEST_ASSERT_TRUE(sw.is_suspended(1));
  TEST_ASSERT_TRUE(sw.is_suspended(3));
  TEST_ASSERT_EQUAL_INT(3, sw.at(0));
  TEST_ASSERT_EQUAL_INT(1, sw.at(1));

  TEST_ASSERT_TRUE(sw.remove(3));
  TEST_ASSERT_FALSE(sw.is_suspended(3));
  TEST_ASSERT_EQUAL_INT(1, sw.count());
}

void test_suspend_evicts_oldest_past_max() {
  deck::AppSwitcher sw;
  TEST_ASSERT_EQUAL_INT(-1, sw.suspend(0));
  TEST_ASSERT_EQUAL_INT(-1, sw.suspend(1));
  TEST_ASSERT_EQUAL_INT(-1, sw.suspend(2));
  // Suspending a 4th app must evict the oldest (0).
  TEST_ASSERT_EQUAL_INT(0, sw.suspend(4));
  TEST_ASSERT_FALSE(sw.is_suspended(0));
  TEST_ASSERT_TRUE(sw.is_suspended(4));
  TEST_ASSERT_EQUAL_INT(3, sw.count());
}

int main(int argc, char **argv) {
  UNITY_BEGIN();
  RUN_TEST(test_suspend_and_resume_mru_order);
  RUN_TEST(test_suspend_evicts_oldest_past_max);
  return UNITY_END();
}
