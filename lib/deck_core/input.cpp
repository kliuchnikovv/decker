// Keyboard modifier state (sticky Ctrl/Shift). (Relocated from src/main.cpp ~44-45.)
#include "deck_core_internal.h"

bool ctrl_sticky  = false;   // armed Ctrl for next key (shown in status bar)
bool shift_sticky = false;   // armed Shift for next key (shown in status bar)

namespace deck {
  bool ctrl_armed()  { return ctrl_sticky; }
  bool shift_armed() { return shift_sticky; }
  void ctrl_arm(bool v)  { ctrl_sticky = v; }
  void shift_arm(bool v) { shift_sticky = v; }
}
