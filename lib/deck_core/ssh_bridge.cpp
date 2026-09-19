// SSH session bridge: a tiny holder that lets one app expose its live
// ssh_session (as an opaque void*) and shell-input writer to other apps through
// deck_core, so deck_core itself never depends on libssh. app-ssh publishes;
// app-audio-stt consumes (see docs/apps-architecture.md).
#include "deck_core.h"
#include <cstddef>

namespace {
  void *g_ssh_session = nullptr;
  void (*g_send_input)(const char *, size_t) = nullptr;
}

namespace deck {
  void  ssh_set_active_session(void *s) { g_ssh_session = s; }
  void *ssh_active_session() { return g_ssh_session; }
  void  ssh_register_input_writer(void (*fn)(const char *, size_t)) { g_send_input = fn; }
  void  ssh_send_input(const char *s, size_t n) { if (g_send_input) g_send_input(s, n); }
}
