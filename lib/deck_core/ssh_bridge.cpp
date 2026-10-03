// SSH session bridge: a tiny holder that lets one app expose its live
// ssh_session (as an opaque void*) and shell-input writer to other apps through
// deck_core, so deck_core itself never depends on libssh. app-ssh publishes;
// app-audio-stt consumes (see docs/apps-architecture.md).
#include "deck_core.h"
#include <cstddef>
#include <cstdint>

namespace {
  void *g_ssh_session = nullptr;
  void (*g_send_input)(const char *, size_t) = nullptr;
  bool  g_shell_active = false;
  bool (*g_exec_capture)(const char *, const uint8_t *, size_t, char *, size_t) = nullptr;
}

namespace deck {
  void  ssh_set_active_session(void *s) { g_ssh_session = s; }
  void *ssh_active_session() { return g_ssh_session; }
  void  ssh_register_input_writer(void (*fn)(const char *, size_t)) { g_send_input = fn; }
  void  ssh_send_input(const char *s, size_t n) { if (g_send_input) g_send_input(s, n); }

  void  ssh_set_shell_active(bool on) { g_shell_active = on; }
  bool  ssh_shell_active() { return g_shell_active; }

  void  ssh_register_exec_capture(bool (*fn)(const char *, const uint8_t *, size_t, char *, size_t)) { g_exec_capture = fn; }
  bool  ssh_exec_capture(const char *cmd, const uint8_t *in, size_t in_len, char *out, size_t out_cap) {
    if (out && out_cap) out[0] = 0;
    return g_exec_capture ? g_exec_capture(cmd, in, in_len, out, out_cap) : false;
  }
}
