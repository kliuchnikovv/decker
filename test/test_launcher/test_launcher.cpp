#include <unity.h>
#include "launcher_model.h"

void setUp() {}
void tearDown() {}

static std::vector<deck::LauncherItem> sample_items() {
  // Apps (0): 0,1,2,3 ; NetRF (1): 4 ; System (3): 5  (no Games=2)
  return {
    {0, 0}, {1, 0}, {2, 0}, {3, 0},
    {4, 1},
    {5, 3},
  };
}

void test_skips_empty_categories() {
  deck::LauncherModel m;
  m.set_items(sample_items());
  const auto &cats = m.active_categories();
  TEST_ASSERT_EQUAL_INT(4, (int)cats.size());
  TEST_ASSERT_EQUAL_UINT8(deck::LauncherModel::CAT_ALL, cats[0]);
  TEST_ASSERT_EQUAL_UINT8(0, cats[1]);
  TEST_ASSERT_EQUAL_UINT8(1, cats[2]);
  TEST_ASSERT_EQUAL_UINT8(3, cats[3]);
  TEST_ASSERT_EQUAL_INT(6, (int)m.cat_items().size());
  TEST_ASSERT_EQUAL_INT(0, m.selected_global_idx());
}

void test_tab_switching_and_wrapping() {
  deck::LauncherModel m;
  m.set_items(sample_items());
  TEST_ASSERT_EQUAL_UINT8(deck::LauncherModel::CAT_ALL, m.selected_category());

  m.move(deck::NavDir::NextTab);
  TEST_ASSERT_EQUAL_UINT8(0, m.selected_category());
  TEST_ASSERT_EQUAL_INT(0, m.selected_global_idx());

  m.move(deck::NavDir::NextTab);
  TEST_ASSERT_EQUAL_UINT8(1, m.selected_category());
  TEST_ASSERT_EQUAL_INT(4, m.selected_global_idx());

  m.move(deck::NavDir::NextTab);
  TEST_ASSERT_EQUAL_UINT8(3, m.selected_category());
  TEST_ASSERT_EQUAL_INT(5, m.selected_global_idx());

  m.move(deck::NavDir::NextTab);
  TEST_ASSERT_EQUAL_UINT8(deck::LauncherModel::CAT_ALL, m.selected_category());
  TEST_ASSERT_EQUAL_INT(0, m.selected_global_idx());
}

void test_wheel_linear_navigation_crosses_categories() {
  deck::LauncherModel m;
  m.set_items(sample_items());
  // Walk across all 6 items in All (0..5) into Apps (0)
  for (int i = 0; i < 6; i++) m.move(deck::NavDir::WheelDown);
  TEST_ASSERT_EQUAL_UINT8(0, m.selected_category());
  TEST_ASSERT_EQUAL_INT(0, m.selected_global_idx());

  // WheelUp back into last item of All (5)
  m.move(deck::NavDir::WheelUp);
  TEST_ASSERT_EQUAL_UINT8(deck::LauncherModel::CAT_ALL, m.selected_category());
  TEST_ASSERT_EQUAL_INT(5, m.selected_global_idx());

  // WheelUp to 0, then wrap to last item of System (5)
  for (int i = 0; i < 5; i++) m.move(deck::NavDir::WheelUp);
  TEST_ASSERT_EQUAL_INT(0, m.selected_global_idx());
  m.move(deck::NavDir::WheelUp);
  TEST_ASSERT_EQUAL_UINT8(3, m.selected_category());
  TEST_ASSERT_EQUAL_INT(5, m.selected_global_idx());
}

void test_grid_2col_navigation_and_pagination() {
  deck::LauncherModel m;
  std::vector<deck::LauncherItem> many;
  for (int i = 0; i < 8; i++) many.push_back({10 + i, 0});
  m.set_items(many);

  TEST_ASSERT_EQUAL_INT(2, m.total_pages());
  TEST_ASSERT_EQUAL_INT(0, m.page());
  TEST_ASSERT_EQUAL_INT(10, m.selected_global_idx());

  m.move(deck::NavDir::Right);
  TEST_ASSERT_EQUAL_INT(11, m.selected_global_idx());

  m.move(deck::NavDir::Down);
  TEST_ASSERT_EQUAL_INT(13, m.selected_global_idx());

  m.move(deck::NavDir::Down);
  TEST_ASSERT_EQUAL_INT(15, m.selected_global_idx());
  TEST_ASSERT_EQUAL_INT(0, m.page());

  // Move to page 2
  m.move(deck::NavDir::Down);
  TEST_ASSERT_EQUAL_INT(17, m.selected_global_idx());
  TEST_ASSERT_EQUAL_INT(1, m.page());
  TEST_ASSERT_EQUAL_INT(6, m.page_start());
  TEST_ASSERT_EQUAL_INT(8, m.page_end());

  m.move(deck::NavDir::Left);
  TEST_ASSERT_EQUAL_INT(16, m.selected_global_idx());
}

int main(int argc, char **argv) {
  UNITY_BEGIN();
  RUN_TEST(test_skips_empty_categories);
  RUN_TEST(test_tab_switching_and_wrapping);
  RUN_TEST(test_wheel_linear_navigation_crosses_categories);
  RUN_TEST(test_grid_2col_navigation_and_pagination);
  return UNITY_END();
}
