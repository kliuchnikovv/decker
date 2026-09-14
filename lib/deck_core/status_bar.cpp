// Shared status bar (wifi bars, clock, VPN lock glyph, CTRL/SHFT badges, battery).
// (Relocated from src/main.cpp ~2357-2415.)
#include "deck_core_internal.h"
#include <time.h>

using namespace deck;   // u8g2, SCREEN_W, STATUS_H, ... (avoids per-line qualification)

namespace deck {

void draw_status_bar()
{
  u8g2->setDrawColor(1);

  bool ok = (WiFi.status() == WL_CONNECTED);
  if (ok) {
    long rssi = WiFi.RSSI();
    int bars = (rssi >= -55) ? 4 : (rssi >= -65) ? 3 : (rssi >= -75) ? 2 : 1;
    int bx = 4, by = STATUS_H - 4;
    for (int i = 0; i < 4; i++) {
      int bh = 2 + i * 2;
      if (i < bars) u8g2->drawBox(bx + i * 4, by - bh, 3, bh);
      else          u8g2->drawFrame(bx + i * 4, by - bh, 3, bh);
    }
    u8g2->setFont(u8g2_font_6x10_tf);
    String s = WiFi.SSID();
    if ((int)s.length() > 14) s = s.substring(0, 14);
    u8g2->drawStr(26, STATUS_H - 5, s.c_str());
  } else {
    u8g2->setFont(u8g2_font_6x10_tf);
    u8g2->drawStr(4, STATUS_H - 5, "no wifi");
  }

  // Clock in the centre (only when NTP-synced — epoch > 2020)
  {
    time_t now = time(nullptr);
    if (now > 1577836800L) {              // > 2020-01-01
      struct tm tmv;
      localtime_r(&now, &tmv);
      char clk[8];
      snprintf(clk, sizeof(clk), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
      u8g2->setFont(u8g2_font_6x10_tf);
      int w = u8g2->getStrWidth(clk);
      u8g2->drawStr((SCREEN_W - w) / 2, STATUS_H - 5, clk);
    }
  }

  // Tailscale lock glyph, just left of the battery, when the tunnel is up.
  if (ts_up) {
    u8g2->setFont(u8g2_font_nerd15_tf);
    u8g2->drawGlyph(SCREEN_W - 40, 14, 0xF023);
  }

  // Bluetooth glyph, left of the VPN/battery cluster, when the BLE radio is up.
  // Outline = radio on but no phone; filled (inverted on a box) = phone connected.
  bool bt_up = ble_active();
  if (bt_up) {
    int bx = SCREEN_W - 58;
    u8g2->setFont(u8g2_font_nerd15_tf);
    if (ble_connected()) {
      u8g2->drawGlyph(bx, 14, 0xF293);          // connected → outline
    } else {
      u8g2->drawBox(bx - 1, 1, 18, STATUS_H - 2);   // on, no phone → filled
      u8g2->setDrawColor(0);
      u8g2->drawGlyph(bx, 14, 0xF293);
      u8g2->setDrawColor(1);
    }
  }

  // CTRL / SHIFT badges (if a sticky modifier is armed). Shift left past the
  // BT / VPN glyphs so they never overlap.
  if (ctrl_sticky || shift_sticky) {
    u8g2->setFont(u8g2_font_6x10_tf);
    int bw = 28;
    int cluster_left = bt_up ? SCREEN_W - 58 : (ts_up ? SCREEN_W - 40 : SCREEN_W - 22);
    int bx = cluster_left - bw - 4;
    u8g2->drawFrame(bx, 2, bw, STATUS_H - 4);
    u8g2->drawStr(bx + 2, STATUS_H - 5, ctrl_sticky ? "CTRL" : "SHFT");
  }

  // Battery placeholder (right)
  u8g2->setFont(u8g2_font_nerd15_tf);
  u8g2->drawGlyph(SCREEN_W - 22, 14, 0xF244);

  u8g2->drawHLine(0, STATUS_H, SCREEN_W);
}

}  // namespace deck
