// Shared status bar. Layout: network cluster on the LEFT (wifi bars, SSID,
// Bluetooth, VPN lock), clock in the CENTRE, everything else on the RIGHT
// (CPU/RAM readout, battery %, battery icon, CTRL/SHFT badges).
// (Relocated from src/main.cpp ~2357-2415.)
#include "deck_core_internal.h"
#include <time.h>

using namespace deck;   // u8g2, SCREEN_W, STATUS_H, ... (avoids per-line qualification)

namespace deck {

void draw_status_bar()
{
  u8g2->setDrawColor(1);

  int lx;   // running x just past the left-side text (for the optional sysmon readout)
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
    lx = 26 + u8g2->getStrWidth(s.c_str()) + 6;
  } else {
    u8g2->setFont(u8g2_font_6x10_tf);
    u8g2->drawStr(4, STATUS_H - 5, "no wifi");
    lx = 4 + u8g2->getStrWidth("no wifi") + 6;
  }

  // Network glyphs sit together on the left, just past the SSID, growing right:
  // [signal bars][SSID][BT][VPN].
  // Bluetooth: plain glyph when advertising; a frame around it marks an active
  // phone connection (kept non-inverted so it reads cleanly on the left).
  if (ble_active()) {
    const int slot = 16;   // the ~10px glyph sits centred at +3
    u8g2->setFont(u8g2_font_nerd15_tf);
    u8g2->drawGlyph(lx + 3, 14, 0xF293);
    if (ble_connected()) u8g2->drawFrame(lx - 1, 1, slot + 2, STATUS_H - 2);
    lx += slot + 4;
  }
  // Tailscale (VPN) lock glyph, when the tunnel is up.
  if (ts_up) {
    u8g2->setFont(u8g2_font_nerd15_tf);
    u8g2->drawGlyph(lx, 14, 0xF023);
    lx += 16 + 4;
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

  // ---- right cluster, drawn right-to-left: [CTRL/SHFT] [CPU/RAM] [NN%] [batt] ----
  int x = SCREEN_W - 2;

  // Battery icon (drawn primitives — robust vs. missing font glyphs; proportional
  // fill; an animated fill sweeping up means charging).
  {
    const int bw = 16, bh = 9, nub = 2;
    int by = (STATUS_H - bh) / 2;
    u8g2->drawBox(x - nub, by + 2, nub, bh - 4);      // + terminal nub
    int bx0 = x - nub - bw;                           // body left edge
    u8g2->drawFrame(bx0, by, bw, bh);
    int inner = bw - 4;
    int pct = (bat_pct < 0) ? 0 : bat_pct;
    if (bat_charging) {
      int fw = 1 + (inner - 1) * ((millis() / 250) % 5) / 4;
      u8g2->drawBox(bx0 + 2, by + 2, fw, bh - 4);
    } else {
      int fw = inner * pct / 100;
      if (fw > 0) u8g2->drawBox(bx0 + 2, by + 2, fw, bh - 4);
      if (pct <= 10 && (millis() / 500) % 2) u8g2->drawBox(bx0, by, bw, bh);  // low blink
    }
    x = bx0 - 4;
  }

  // Percent text, left of the icon.
  if (bat_pct >= 0) {
    char pb[6];
    snprintf(pb, sizeof(pb), "%d%%", bat_pct);
    u8g2->setFont(u8g2_font_6x10_tf);
    int pw = u8g2->getStrWidth(pb);
    u8g2->drawStr(x - pw, STATUS_H - 5, pb);
    x -= pw + 4;
  }

  // CPU% / RAM% readout, left of the battery percent (toggled in Settings ->
  // System -> Sensors). Non-network, so it lives in the right cluster.
  if (sysmon_sb) {
    uint32_t heap = ESP.getHeapSize();
    int ram_pct = heap ? (int)(100ULL * (heap - ESP.getFreeHeap()) / heap) : 0;
    char mb[20];
    snprintf(mb, sizeof(mb), "C%d%% R%d%%", cpu_load_pct, ram_pct);
    u8g2->setFont(u8g2_font_6x10_tf);
    int mw = u8g2->getStrWidth(mb);
    u8g2->drawStr(x - mw, STATUS_H - 5, mb);
    x -= mw + 4;
  }

  // CTRL / SHIFT badge (if a sticky modifier is armed).
  if (ctrl_sticky || shift_sticky) {
    u8g2->setFont(u8g2_font_6x10_tf);
    int bw = 28;
    u8g2->drawFrame(x - bw, 2, bw, STATUS_H - 4);
    u8g2->drawStr(x - bw + 2, STATUS_H - 5, ctrl_sticky ? "CTRL" : "SHFT");
  }

  u8g2->drawHLine(0, STATUS_H, SCREEN_W);
}

}  // namespace deck
