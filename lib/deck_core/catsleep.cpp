// Sleep screen — Cyberdeck OS Standby dashboard with the lying cat, clock,
// date, SHTC3 temp/humidity, battery, and background status.
// During light sleep the MCU is halted and the reflective ST7305 holds the
// final rest frame in GRAM at ~1 Hz LPM.
#include "deck_core_internal.h"
#include "catsleep.h"
#include <cstdio>
#include <ctime>
#include <math.h>

using namespace deck;

namespace deck {

static const int CAT_X = (SCREEN_W - CATSLEEP_W) / 2;
static const int CAT_Y = 118;

struct SleepHudSnapshot {
  char clk[8]   = "--:--";
  char date[28] = "NO TIME SYNC";
  char env[24]  = "";
  char bat[20]  = "BAT --";
  char pill[16] = "STANDBY";
  int  bat_pct  = -1;
};

static SleepHudSnapshot capture_hud()
{
  SleepHudSnapshot s;

  time_t now = time(nullptr);
  if (now > 1577836800L) {
    struct tm tmv {};
    localtime_r(&now, &tmv);
    snprintf(s.clk, sizeof(s.clk), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
    static const char *const kDays[7] = {"SUN","MON","TUE","WED","THU","FRI","SAT"};
    static const char *const kMons[12] = {"JAN","FEB","MAR","APR","MAY","JUN",
                                          "JUL","AUG","SEP","OCT","NOV","DEC"};
    snprintf(s.date, sizeof(s.date), "%s %d %s %d",
             kDays[tmv.tm_wday % 7], tmv.tm_mday,
             kMons[tmv.tm_mon % 12], 1900 + tmv.tm_year);
  }

  float t = 0.0f, rh = 0.0f;
  if (env_read(&t, &rh)) {
    snprintf(s.env, sizeof(s.env), "%.1fC  %.0f%% RH", t, rh);
  }

  s.bat_pct = bat_percent();
  if (s.bat_pct >= 0) {
    snprintf(s.bat, sizeof(s.bat), "%s %d%%",
             bat_is_charging() ? "CHG" : "BAT", s.bat_pct);
  }

  if (ssh_shell_active())                 snprintf(s.pill, sizeof(s.pill), "SSH BG");
  else if (c6_role() == C6Role::Sniffer)  snprintf(s.pill, sizeof(s.pill), "SNIFFER");
  else if (wifi_connected())              snprintf(s.pill, sizeof(s.pill), "ONLINE");
  else                                    snprintf(s.pill, sizeof(s.pill), "SLEEP");

  return s;
}

static void draw_hud(const SleepHudSnapshot &s)
{
  u8g2->setDrawColor(1);

  // Top-left: brand + big clock + date
  u8g2->setFont(u8g2_font_6x13B_tf);
  u8g2->drawStr(16, 22, "DECKER OS");

  u8g2->setFont(u8g2_font_logisoso34_tn);
  u8g2->drawStr(15, 62, s.clk);

  u8g2->setFont(u8g2_font_6x12_tf);
  u8g2->drawStr(16, 78, s.date);

  // Top-right: status pill
  u8g2->setFont(u8g2_font_6x10_tf);
  int pw = u8g2->getStrWidth(s.pill) + 12;
  int px = SCREEN_W - 16 - pw;
  u8g2->drawRFrame(px, 11, pw, 15, 4);
  u8g2->drawStr(px + 6, 22, s.pill);

  u8g2->drawHLine(16, 86, SCREEN_W - 32);

  // Bottom telemetry bar
  u8g2->drawHLine(16, 258, SCREEN_W - 32);
  u8g2->setFont(u8g2_font_6x12_tf);
  if (s.env[0]) {
    u8g2->drawStr(16, 280, s.env);
  } else {
    u8g2->drawStr(16, 280, "STANDBY");
  }

  int bw = u8g2->getStrWidth(s.bat);
  u8g2->drawStr(SCREEN_W - 16 - bw, 280, s.bat);
  if (s.bat_pct >= 0) {
    int bx = SCREEN_W - 16 - bw - 62;
    u8g2->drawFrame(bx, 272, 52, 8);
    int fill = (48 * (s.bat_pct > 100 ? 100 : s.bat_pct)) / 100;
    if (fill > 0) u8g2->drawBox(bx + 2, 274, fill, 4);
  }
}

static void draw_zzz(int n, int dy)
{
  const int zx = CAT_X + CATSLEEP_W - 4;
  const int zy = CAT_Y - dy + 14;
  const uint8_t *fonts[3] = { u8g2_font_6x12_tf, u8g2_font_7x14_tf, u8g2_font_10x20_tf };
  const int ox[3] = { 0, 6, 14 };
  const int oy[3] = { 0, -10, -22 };
  for (int i = 0; i < n && i < 3; i++) {
    u8g2->setFont(fonts[i]);
    u8g2->drawStr(zx + ox[i], zy + oy[i], "Z");
  }
}

static void draw_hint()
{
  u8g2->setFont(u8g2_font_6x12_tf);
  const char *l = "press BOOT to wake";
  u8g2->drawStr((SCREEN_W - u8g2->getStrWidth(l)) / 2, 206, l);
}

static void draw_cat(int y)
{
  u8g2->setDrawColor(1);
  u8g2->drawBitmap(CAT_X, y, CATSLEEP_STRIDE, CATSLEEP_H, catsleep_bits);
}

static SleepHudSnapshot s_last_hud;

void sleep_anim_enter()
{
  if (!u8g2) return;
  s_last_hud = capture_hud();
  const int STEPS = 16;
  for (int s = 0; s < STEPS; s++) {
    u8g2->clearBuffer();
    draw_hud(s_last_hud);
    int bob = (s % 4 < 2) ? 0 : 1;
    draw_cat(CAT_Y + bob);
    draw_zzz(1 + (s % 3), 0);
    draw_hint();
    u8g2->sendBuffer();
    delay(70);
  }
  u8g2->clearBuffer();
  draw_hud(s_last_hud);
  draw_cat(CAT_Y);
  draw_zzz(3, 0);
  draw_hint();
  u8g2->sendBuffer();
}

void sleep_anim_wake()
{
  if (!u8g2) return;
  const int STEPS = 9;
  for (int s = 0; s < STEPS; s++) {
    u8g2->clearBuffer();
    draw_hud(s_last_hud);
    int lift = (int)lroundf(6.0f * sinf((float)M_PI * s / (STEPS - 1)));
    draw_cat(CAT_Y - lift);
    int n = 3 - (s * 4 / STEPS);
    if (n > 0) draw_zzz(n, 0);
    draw_hint();
    u8g2->sendBuffer();
    delay(55);
  }
}

}  // namespace deck
