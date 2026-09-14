// System monitor: CPU load (via per-core FreeRTOS idle hooks) + a status-bar
// toggle. RAM/flash figures are read directly from the ESP API at render time
// (cheap), so only the CPU-load estimate needs sampling state here.
//
// CPU load method: register an idle hook on each core that bumps a counter every
// time the idle task loops. Once per sampling window we convert that to a
// counts-per-second rate and compare it to the highest rate ever seen on that
// core (its fully-idle baseline, which only grows and self-calibrates). Load% =
// 100 - idle%. A busy core never runs its idle task, so its counter stays 0 and
// load reads 100%. Good enough for an at-a-glance monitor, not a profiler.
#include "deck_core_internal.h"
#include "esp_freertos_hooks.h"   // esp_register_freertos_idle_hook_for_cpu

uint8_t cpu_load_pct = 0;      // 0..100, averaged over both cores
bool    sysmon_sb    = false;  // show CPU%+RAM% in the status bar (NVS "settings"/"sysmon_sb")

static volatile uint32_t s_idle_cnt[2] = { 0, 0 };
static uint32_t          s_idle_max[2] = { 1, 1 };   // peak idle rate per core (baseline)
static uint32_t          s_last_ms     = 0;

static bool IRAM_ATTR idle_hook_core0() { s_idle_cnt[0]++; return true; }
static bool IRAM_ATTR idle_hook_core1() { s_idle_cnt[1]++; return true; }

void sysmon_begin()
{
  Preferences prefs;
  prefs.begin("settings", true);
  sysmon_sb = prefs.getBool("sysmon_sb", false);
  prefs.end();

  esp_register_freertos_idle_hook_for_cpu(idle_hook_core0, 0);
  esp_register_freertos_idle_hook_for_cpu(idle_hook_core1, 1);
  s_last_ms = millis();
}

void sysmon_sb_save()
{
  Preferences prefs;
  prefs.begin("settings", false);
  prefs.putBool("sysmon_sb", sysmon_sb);
  prefs.end();
}

// Call frequently; self-gates to a ~500ms window so the estimate is stable.
void sysmon_sample()
{
  uint32_t now = millis();
  uint32_t dt  = now - s_last_ms;
  if (dt < 500) return;
  s_last_ms = now;

  uint32_t load_sum = 0;
  for (int c = 0; c < 2; c++) {
    uint32_t cnt = s_idle_cnt[c];
    s_idle_cnt[c] = 0;
    uint32_t rate = (uint32_t)((uint64_t)cnt * 1000 / dt);   // idle ticks / sec
    if (rate > s_idle_max[c]) s_idle_max[c] = rate;          // grow baseline
    uint32_t idle_pct = s_idle_max[c] ? (rate * 100 / s_idle_max[c]) : 100;
    if (idle_pct > 100) idle_pct = 100;
    load_sum += (100 - idle_pct);
  }
  cpu_load_pct = (uint8_t)(load_sum / 2);
}
