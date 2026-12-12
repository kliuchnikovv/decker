// Shared status bar. Layout: network cluster on the LEFT (wifi bars, SSID,
// Bluetooth, VPN lock), clock in the CENTRE, everything else on the RIGHT
// (CPU/RAM readout, battery %, battery icon, CTRL/SHFT badges).
// (Relocated from src/main.cpp ~2357-2415.)
#include "deck_core_internal.h"
#include <time.h>
#include <string.h>

using namespace deck;   // u8g2, SCREEN_W, STATUS_H, ... (avoids per-line qualification)

namespace deck {

// Shield VPN mark (see deck_core_internal.h): a heraldic shield — rounded top
// shoulders, sides curving in to a point — with a check emblem ("secured").
// 13x15. filled = tunnel up (solid shield, knocked-out check); else outline +
// inked check. Uses the current draw colour, so it inverts correctly on a
// selected (highlighted) menu row.
void draw_vpn_shield(int x, int top, bool filled)
{
  // half-width per row: widest at the shoulders, tapering to a point.
  static const int8_t hw[15] = {4,5,6,6,6,6,6,6,5,5,4,3,3,2,0};
  const int cx = x + 6;
  const uint8_t fg = u8g2->getDrawColor();
  const uint8_t bg = fg ? 0 : 1;

  if (filled) {
    for (int r = 0; r < 15; r++)
      u8g2->drawHLine(cx - hw[r], top + r, 2 * hw[r] + 1);
  } else {
    u8g2->drawHLine(cx - hw[0], top, 2 * hw[0] + 1);           // top cap
    for (int r = 1; r < 15; r++) {                             // side edges
      u8g2->drawPixel(cx - hw[r], top + r);
      u8g2->drawPixel(cx + hw[r], top + r);
      // fill the horizontal step between adjacent rows so the outline is closed
      int d = hw[r - 1] - hw[r];
      if (d > 0) {
        u8g2->drawHLine(cx - hw[r - 1], top + r, d);
        u8g2->drawHLine(cx + hw[r] + 1, top + r, d);
      }
    }
  }

  // Check emblem, two strokes, drawn 2px thick for legibility.
  u8g2->setDrawColor(filled ? bg : fg);
  for (int dy = 0; dy < 2; dy++) {
    u8g2->drawLine(cx - 3, top + 6 + dy, cx - 1, top + 8 + dy);
    u8g2->drawLine(cx - 1, top + 8 + dy, cx + 3, top + 4 + dy);
  }
  u8g2->setDrawColor(fg);
}

void draw_status_bar()
{
  u8g2->setDrawColor(1);

  int lx;   // running x just past the left-side text (for the optional sysmon readout)
  // Task 5: signal + SSID come from the C6's association, cached over the control
  // channel (deck::wifi_* read the same cache). "Connected" requires both the C6
  // on WiFi and our link to it up.
  const c6_status_t *st = c6_status_cached();
  bool ok = net_link_up() && st->wifi_up;
  if (ok) {
    long rssi = st->rssi;
    int bars = (rssi >= -55) ? 4 : (rssi >= -65) ? 3 : (rssi >= -75) ? 2 : 1;
    int bx = 4, by = STATUS_H - 4;
    for (int i = 0; i < 4; i++) {
      int bh = 2 + i * 2;
      if (i < bars) u8g2->drawBox(bx + i * 4, by - bh, 3, bh);
      else          u8g2->drawFrame(bx + i * 4, by - bh, 3, bh);
    }
    u8g2->setFont(u8g2_font_6x10_tf);
    String s = String(st->ssid);
    if ((int)s.length() > 14) s = s.substring(0, 14);
    u8g2->drawStr(26, STATUS_H - 5, s.c_str());
    lx = 26 + u8g2->getStrWidth(s.c_str()) + 6;
  } else {
    u8g2->setFont(u8g2_font_6x10_tf);
    // Say WHY there is no link. "no link" alone hid three different
    // situations: the deck is in sniffer role (no eppp by design), the link
    // task is still talking to the C6, and the C6 is up but has no WiFi.
    const char *msg;
    switch (net_link_state()) {
      case NET_LINK_STATE_SNIFFER_ROLE: msg = "sniffer";  break;
      case NET_LINK_STATE_CONNECTING:   msg = "linking";  break;
      case NET_LINK_STATE_UP:           msg = "no wifi";  break;  // PPP up, C6 has no WiFi
      case NET_LINK_STATE_DOWN:
      default:                          msg = "no C6";    break;  // no link, no C6 answering
    }
    u8g2->drawStr(4, STATUS_H - 5, msg);
    lx = 4 + u8g2->getStrWidth(msg) + 6;
  }
  // Sniffer role: the C6's radio is doing 802.15.4 capture instead of WiFi,
  // so there is no SSID and no VPN — but the deck IS receiving frames. Show a
  // small radio-wave glyph so the state is unmistakable rather than a bare
  // "sniffer" word next to a dead signal indicator.
  if (c6_role() == C6Role::Sniffer) {
    const int cx = lx + 5, cy = STATUS_H / 2;
    u8g2->drawPixel(cx, cy - 4);
    u8g2->drawPixel(cx, cy + 4);
    u8g2->drawVLine(cx - 2, cy - 3, 7);
    u8g2->drawVLine(cx + 2, cy - 3, 7);
    u8g2->drawVLine(cx - 4, cy - 2, 5);
    u8g2->drawVLine(cx + 4, cy - 2, 5);
    lx += 14;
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
  }  // Tailscale (VPN) shield. The tunnel runs on the C6, so the state comes from
  // the C6's cached status (vpn.state), not the legacy S3-side ts_up flag (which
  // is never set any more — the client lives on the C6).
  //   filled   = tunnel up (vpn.state == "connected")
  //   outline  = VPN present but not connected (idle/connecting/error/...)
  // The shield is drawn whenever the VPN is enabled at all, so the user can
  // see that Tailscale is on but still coming up.
  if (st->vpn_enabled || st->vpn_state[0]) {
    const bool up = strcmp(st->vpn_state, "connected") == 0;
    draw_vpn_shield(lx, 2, up);
    lx += 12 + 6;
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

  // Battery icon (drawn primitives — robust vs. missing font glyphs). Fully
  // STATIC: proportional fill always, a small static bolt overlaid when charging,
  // a static "!" mark when low. No animation/blink — a stale charging guess or an
  // uncalibrated low reading must never make the icon flash (it did before).
  {
    const int bw = 16, bh = 9, nub = 2;
    int by = (STATUS_H - bh) / 2;
    u8g2->drawBox(x - nub, by + 2, nub, bh - 4);      // + terminal nub
    int bx0 = x - nub - bw;                           // body left edge
    u8g2->drawFrame(bx0, by, bw, bh);
    int inner = bw - 4;
    int pct = (bat_pct < 0) ? 0 : bat_pct;
    int fw = inner * pct / 100;
    if (fw > 0) u8g2->drawBox(bx0 + 2, by + 2, fw, bh - 4);

    if (bat_charging) {
      // Tiny lightning bolt centred in the body (static). Drawn in inverse so it
      // shows over the fill: two offset strokes forming a Z/bolt.
      int cx = bx0 + bw / 2, cy = by + bh / 2;
      u8g2->setDrawColor(2);                            // XOR: visible on fill or empty
      u8g2->drawLine(cx + 1, by + 1, cx - 2, cy);
      u8g2->drawLine(cx - 2, cy, cx + 1, cy);
      u8g2->drawLine(cx + 1, cy, cx - 2, by + bh - 2);
      u8g2->setDrawColor(1);
    } else if (pct <= 10) {
      // Static low mark: an exclamation dot-and-bar next to the (near-empty) body.
      int mx = bx0 - 5;
      u8g2->drawVLine(mx, by + 1, bh - 4);
      u8g2->drawPixel(mx, by + bh - 2);
    }
    x = bx0 - 4;
    if (!bat_charging && pct <= 10) x -= 6;            // room for the low mark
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
