// Battery gauge for the onboard 18650 (charger ETA6098; sense on GPIO4).
// No fuel-gauge IC, so % comes from a Li-ion discharge curve. The charger's
// STAT pin drives only the on-board LED (not a GPIO), so "charging" is a
// best-effort heuristic from the voltage trend — not exact.
// (Ported from the pre-split main.cpp battery work.)
#include "deck_core_internal.h"

int   bat_mv = 0;
int   bat_pct = -1;
bool  bat_charging = false;
int   bat_raw_pin_mv = 0;
float bat_cal = 1.0f;

void bat_cfg_load()
{
  Preferences prefs;
  prefs.begin("settings", true);
  bat_cal = prefs.getFloat("bat_cal", 1.0f);
  prefs.end();
  if (bat_cal < 0.80f || bat_cal > 1.20f) bat_cal = 1.0f;
}
void bat_cfg_save()
{
  Preferences prefs;
  prefs.begin("settings", false);
  prefs.putFloat("bat_cal", bat_cal);
  prefs.end();
}

// Open-circuit-ish Li-ion curve (mV -> %). Piecewise-linear between points.
static const struct { int mv; int pct; } BAT_CURVE[] = {
  {4200,100},{4100,90},{4000,80},{3900,65},{3800,50},
  {3700,38},{3600,25},{3500,12},{3400,5},{3300,0},
};
static int voltage_to_pct(int mv)
{
  if (mv >= 4200) return 100;
  if (mv <= 3300) return 0;
  const int n = sizeof(BAT_CURVE) / sizeof(BAT_CURVE[0]);
  for (int i = 0; i + 1 < n; i++) {
    int hi = BAT_CURVE[i].mv, lo = BAT_CURVE[i + 1].mv;
    if (mv <= hi && mv >= lo) {
      int hp = BAT_CURVE[i].pct, lp = BAT_CURVE[i + 1].pct;
      return lp + (hp - lp) * (mv - lo) / (hi - lo);
    }
  }
  return 0;
}

// Median of a few reads to reject the sag from WiFi-TX current spikes.
static int bat_read_pin_mv()
{
  int s[5];
  for (int i = 0; i < 5; i++) { s[i] = analogReadMilliVolts(PIN_BAT_ADC); delay(1); }
  for (int i = 1; i < 5; i++) { int v = s[i], j = i - 1;
    while (j >= 0 && s[j] > v) { s[j + 1] = s[j]; j--; } s[j + 1] = v; }
  return s[2];
}

static int bat_hist[10];
static int bat_hist_i = 0, bat_hist_n = 0;

void battery_sample()
{
  int pin = bat_read_pin_mv();
  bat_raw_pin_mv = pin;
  int vb = (int)(pin * 3.0f * bat_cal);              // /3 divider -> battery volts
  bat_mv = (bat_mv == 0) ? vb : (bat_mv * 4 + vb) / 5;   // EMA smoothing
  bat_pct = voltage_to_pct(bat_mv);

  // Charging heuristic (no STAT GPIO, so best-effort from the voltage trend).
  // A full/idle battery hovering near 4.1-4.2V used to trip a "charging" flag
  // (the old `bat_mv >= 4180` clause) and, on ADC noise, a weak rising trend —
  // which made the status-bar icon animate/blink while UNPLUGGED. Now we require
  // a strong, sustained rise to *arm* charging and a clear fall to *clear* it
  // (hysteresis), and we dropped the "full == charging" clause entirely.
  int oldest = bat_hist[bat_hist_i];                 // slot about to be overwritten (~30s ago)
  bat_hist[bat_hist_i] = bat_mv;
  bat_hist_i = (bat_hist_i + 1) % 10;
  if (bat_hist_n < 10) bat_hist_n++;
  if (bat_hist_n >= 6) {
    int trend = bat_mv - oldest;                     // mV over the window
    if (!bat_charging && trend > 25)  bat_charging = true;   // clear, sustained climb
    else if (bat_charging && trend < 5) bat_charging = false; // stopped climbing -> unplugged/full
  }
}

namespace deck {
  int  bat_percent()     { return bat_pct; }
  int  bat_millivolts()  { return bat_mv; }
  bool bat_is_charging() { return bat_charging; }
}

void battery_begin()
{
  bat_cfg_load();
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_BAT_ADC, ADC_11db);    // pin maxes ~1.4V, well in range
  bat_mv = 0;
  battery_sample();
}
