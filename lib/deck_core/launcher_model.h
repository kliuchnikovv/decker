#pragma once
// Pure (Arduino/U8g2-free) category, 2-column grid, and pagination model
// for Launcher 2.0, testable under `[env:native]`.

#include <cstdint>
#include <vector>

namespace deck {

enum class NavDir : uint8_t {
  Left,
  Right,
  Up,
  Down,
  WheelUp,
  WheelDown,
  NextTab,
};

struct LauncherItem {
  int     global_idx;
  uint8_t category;
};

class LauncherModel {
public:
  static constexpr int MAX_CATS = 4;
  static constexpr int PER_PAGE = 6;  // 2 columns x 3 rows
  static constexpr uint8_t CAT_ALL = 0xFF;

  void set_items(const std::vector<LauncherItem> &items) {
    uint8_t prev_cat = active_cats_.empty() ? CAT_ALL : active_cats_[active_cat_pos_];
    items_ = items;
    active_cats_.clear();
    if (!items_.empty()) {
      active_cats_.push_back(CAT_ALL);
    }
    for (int c = 0; c < MAX_CATS; c++) {
      for (const auto &it : items_) {
        if (it.category == c) {
          active_cats_.push_back((uint8_t)c);
          break;
        }
      }
    }
    active_cat_pos_ = 0;
    for (int i = 0; i < (int)active_cats_.size(); i++) {
      if (active_cats_[i] == prev_cat) {
        active_cat_pos_ = i;
        break;
      }
    }
    rebuild_cat_items();
    if (sel_in_cat_ >= (int)cat_items_.size()) {
      sel_in_cat_ = cat_items_.empty() ? 0 : (int)cat_items_.size() - 1;
    }
  }

  void move(NavDir dir) {
    if (active_cats_.empty()) return;
    int n = (int)cat_items_.size();
    switch (dir) {
      case NavDir::NextTab:
        switch_cat(active_cat_pos_ + 1, false);
        break;
      case NavDir::WheelDown:
        if (sel_in_cat_ + 1 < n) sel_in_cat_++;
        else switch_cat(active_cat_pos_ + 1, false);
        break;
      case NavDir::WheelUp:
        if (sel_in_cat_ > 0) sel_in_cat_--;
        else switch_cat(active_cat_pos_ - 1, true);
        break;
      case NavDir::Right:
        if ((sel_in_cat_ % 2) == 0 && sel_in_cat_ + 1 < n) sel_in_cat_++;
        else switch_cat(active_cat_pos_ + 1, false);
        break;
      case NavDir::Left:
        if ((sel_in_cat_ % 2) == 1) sel_in_cat_--;
        else switch_cat(active_cat_pos_ - 1, true);
        break;
      case NavDir::Down:
        if (sel_in_cat_ + 2 < n) sel_in_cat_ += 2;
        else switch_cat(active_cat_pos_ + 1, false);
        break;
      case NavDir::Up:
        if (sel_in_cat_ - 2 >= 0) sel_in_cat_ -= 2;
        else switch_cat(active_cat_pos_ - 1, true);
        break;
    }
  }

  const std::vector<uint8_t> &active_categories() const { return active_cats_; }
  int active_cat_pos() const { return active_cat_pos_; }
  uint8_t selected_category() const {
    return active_cats_.empty() ? 0 : active_cats_[active_cat_pos_];
  }
  const std::vector<int> &cat_items() const { return cat_items_; }
  int sel_in_cat() const { return sel_in_cat_; }

  int selected_global_idx() const {
    if (cat_items_.empty()) return -1;
    return cat_items_[sel_in_cat_];
  }

  int page() const { return sel_in_cat_ / PER_PAGE; }
  int total_pages() const {
    if (cat_items_.empty()) return 1;
    return ((int)cat_items_.size() + PER_PAGE - 1) / PER_PAGE;
  }
  int page_start() const { return page() * PER_PAGE; }
  int page_end() const {
    int e = page_start() + PER_PAGE;
    return e < (int)cat_items_.size() ? e : (int)cat_items_.size();
  }

private:
  std::vector<LauncherItem> items_;
  std::vector<uint8_t>      active_cats_;
  std::vector<int>          cat_items_;
  int                       active_cat_pos_ = 0;
  int                       sel_in_cat_ = 0;

  void rebuild_cat_items() {
    cat_items_.clear();
    if (active_cats_.empty()) return;
    uint8_t c = active_cats_[active_cat_pos_];
    for (const auto &it : items_) {
      if (c == CAT_ALL || it.category == c) cat_items_.push_back(it.global_idx);
    }
  }

  void switch_cat(int next_pos, bool to_end) {
    int nc = (int)active_cats_.size();
    if (nc == 0) return;
    active_cat_pos_ = ((next_pos % nc) + nc) % nc;
    rebuild_cat_items();
    if (cat_items_.empty()) { sel_in_cat_ = 0; return; }
    sel_in_cat_ = to_end ? (int)cat_items_.size() - 1 : 0;
  }
};

}  // namespace deck
