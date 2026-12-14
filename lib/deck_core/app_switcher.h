#pragma once
// Pure C++17 App Switcher state (up to MAX_SUSPENDED apps kept alive in RAM/PSRAM).
// Testable under `[env:native]`.

#include <cstdint>

namespace deck {

class AppSwitcher {
public:
  static constexpr int MAX_SUSPENDED = 3;

  bool is_suspended(int app_idx) const {
    if (app_idx < 0) return false;
    for (int i = 0; i < count_; i++) {
      if (slots_[i] == app_idx) return true;
    }
    return false;
  }

  int count() const { return count_; }
  int at(int pos) const { return (pos >= 0 && pos < count_) ? slots_[pos] : -1; }

  // Mark `app_idx` as suspended (MRU at index 0). If full, returns the
  // evicted oldest app_idx so the caller can run its exit() cleanup; else -1.
  int suspend(int app_idx) {
    if (app_idx < 0) return -1;
    remove(app_idx);
    int evicted = -1;
    if (count_ == MAX_SUSPENDED) {
      evicted = slots_[MAX_SUSPENDED - 1];
      count_--;
    }
    for (int i = count_; i > 0; i--) slots_[i] = slots_[i - 1];
    slots_[0] = app_idx;
    count_++;
    return evicted;
  }

  // Remove `app_idx` from the suspended list (on resume or explicit exit).
  bool remove(int app_idx) {
    for (int i = 0; i < count_; i++) {
      if (slots_[i] == app_idx) {
        for (int j = i; j < count_ - 1; j++) slots_[j] = slots_[j + 1];
        count_--;
        return true;
      }
    }
    return false;
  }

  void clear() { count_ = 0; }

private:
  int slots_[MAX_SUSPENDED] = {-1, -1, -1};
  int count_ = 0;
};

}  // namespace deck
