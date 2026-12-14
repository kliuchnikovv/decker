// Thread-safe Toast notification overlay rendered on top of any screen.
#include "deck_core_internal.h"
#include <cstdio>
#include <cstring>

using namespace deck;

static portMUX_TYPE g_toast_mux = portMUX_INITIALIZER_UNLOCKED;
static char     g_msg[48]     = "";
static uint32_t g_expires_ms  = 0;
static bool     g_active      = false;
static bool     g_dirty_edge  = false;

namespace deck {

void toast(const char *msg, uint32_t duration_ms, bool beep)
{
  if (!msg || !msg[0]) return;
  portENTER_CRITICAL(&g_toast_mux);
  snprintf(g_msg, sizeof(g_msg), "%s", msg);
  g_expires_ms = millis() + (duration_ms ? duration_ms : 2500U);
  g_active = true;
  g_dirty_edge = true;
  portEXIT_CRITICAL(&g_toast_mux);

  if (beep) audio_notify(NOTIFY_BELL);
  request_render();
}

}  // namespace deck

bool toast_active()
{
  bool act = false;
  portENTER_CRITICAL(&g_toast_mux);
  act = g_active;
  portEXIT_CRITICAL(&g_toast_mux);
  return act;
}

bool toast_tick()
{
  bool changed = false;
  uint32_t now = millis();
  portENTER_CRITICAL(&g_toast_mux);
  if (g_dirty_edge) {
    g_dirty_edge = false;
    changed = true;
  }
  if (g_active && (int32_t)(now - g_expires_ms) >= 0) {
    g_active = false;
    g_msg[0] = '\0';
    changed = true;
  }
  portEXIT_CRITICAL(&g_toast_mux);
  return changed;
}

void toast_draw()
{
  char msg[48];
  bool act = false;
  portENTER_CRITICAL(&g_toast_mux);
  act = g_active;
  if (act) snprintf(msg, sizeof(msg), "%s", g_msg);
  portEXIT_CRITICAL(&g_toast_mux);
  if (!act || !msg[0]) return;

  u8g2->setFont(u8g2_font_6x12_tf);
  int tw = u8g2->getStrWidth(msg);
  int bw = tw + 22;
  if (bw > SCREEN_W - 24) bw = SCREEN_W - 24;
  int bh = 22;
  int bx = (SCREEN_W - bw) / 2;
  int by = 242;

  // High-contrast floating pill: ink fill + knockout inner border
  u8g2->setDrawColor(1);
  u8g2->drawRBox(bx, by, bw, bh, 5);
  u8g2->setDrawColor(0);
  u8g2->drawRFrame(bx + 1, by + 1, bw - 2, bh - 2, 4);
  u8g2->drawStr(bx + 11, by + 15, msg);
  u8g2->setDrawColor(1);
  u8g2->sendBuffer();
}
