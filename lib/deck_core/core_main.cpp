// deck_setup()/deck_loop() — the former setup()/loop() bodies.
// (Relocated from src/main.cpp ~2468-2574.)
#include "deck_core_internal.h"
#include "sleep_policy.h"
#include "app_switcher.h"
#include <Wire.h>
#include <libssh_esp32.h>
#include <esp_sleep.h>            // light/deep sleep + wake sources
#include <driver/gpio.h>          // gpio_wakeup_enable for light-sleep button wake
#include <string.h>
#include <strings.h>
#include <stdlib.h>

// USB-serial app control (defined at the bottom of this file).
static void app_serial_exec(const String &line);
static void reboot_serial_exec(const String &line);
void ts_serial_exec_line(const String &line);
void wifi_serial_exec_line(const String &line);
void ssh_serial_exec_line(const String &line);

// --- single USB-serial line reader -----------------------------------------
// One reader owns Serial so the REPLs can't race for the same bytes. Each
// complete '\n'-terminated line is offered to every consumer; each ignores
// lines that aren't addressed to it.
static void serial_poll()
{
  static String line;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      if (line.length()) {
        ts_serial_exec_line(line);
        wifi_serial_exec_line(line);
        app_serial_exec(line);
        ssh_serial_exec_line(line);
        net_link_serial_exec_line(line);
        reboot_serial_exec(line);
        line = "";
      }
      continue;
    }
    line += c;
    if (line.length() > 400) line = "";
  }
}

static bool dirty = true;
// Let apps force an immediate repaint (e.g. app-ssh when mosh/SSH output arrives)
// instead of waiting for the ~200ms periodic tick. Just raises the dirty flag;
// safe to call from another FreeRTOS task.
namespace deck { void request_render() { dirty = true; } }
static uint32_t last_render_ms = 0;
// After a button-wake, ignore the still-held press so it doesn't instantly
// re-trigger sleep; cleared once the button is released.
static deck::SleepBtnState sleep_btn;

// ---------------------------------------------------------------------------
//   POWER / SLEEP  (config here so Settings can edit it; kept next to loop
//   because the sleep-entering functions need `dirty` and the render buffer)
// ---------------------------------------------------------------------------
// Idle light sleep — the CardKB cannot wake the MCU (no INT line):
//   idle > pwr_light_s -> light sleep (state kept, instant resume)
// The GPIO18 side button both enters (short tap) and wakes light sleep. Deep
// sleep was removed: it was effectively a power-off, which we don't want.
uint16_t pwr_light_s = 120;      // idle secs -> light sleep (0 = disabled)
uint32_t last_activity_ms = 0;

void pwr_cfg_load()
{
  Preferences prefs;
  prefs.begin("settings", true);
  pwr_light_s = prefs.getUShort("pwr_lt", 120);
  prefs.end();
}
void pwr_cfg_save()
{
  Preferences prefs;
  prefs.begin("settings", false);
  prefs.putUShort("pwr_lt", pwr_light_s);
  prefs.end();
}

static void enter_light_sleep()
{
  deck::sleep_anim_enter();     // falling-asleep transition; leaves the rest cat on the panel
  delay(60);                    // let the final frame latch before the MCU halts

  // Park the panel in LPM and HOLD its pins: light sleep powers the TOP domain
  // down, and an un-held RST pad would reset the ST7305 - which blanks the
  // panel (its power-on default is "display off") and loses the cat frame.
  deck_screen_sleep_prepare();

  gpio_wakeup_enable((gpio_num_t)PIN_SLEEP_BTN, GPIO_INTR_LOW_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  esp_light_sleep_start();                        // wakes only on the BOOT button
  gpio_wakeup_disable((gpio_num_t)PIN_SLEEP_BTN);

  // The panel may have been reset while we were asleep - bring it back to a
  // known-good state (HPM + display on) BEFORE the wake animation paints.
  deck_screen_sleep_resume();

  deck::sleep_anim_wake();      // startle on resume, then hand back to the UI
  last_activity_ms = millis(); dirty = true; sleep_btn.on_wake();  // resume
}

static void pwr_begin()
{
  pwr_cfg_load();
  pinMode(PIN_SLEEP_BTN, INPUT_PULLUP);      // BOOT: sleep (active-low)
  pinMode(PIN_DICTATE_BTN, INPUT_PULLUP);    // KEY: active-low (usable when C6 is in Sniffer role)
  last_activity_ms = millis();
}

void deck_setup()
{
  launcher_sort();   // static registrars (REGISTER_APP) have run by now

  Serial.begin(115200);
  delay(300);
  Serial.println("[boot]");

  deck_screen_begin();

  Wire.begin(I2C_SDA, I2C_SCL);
  Wire.setClock(100000);

  wheel_begin();     // secondary I2C bus for the scroll wheel (no-op if absent)

  audio_begin();

  // Task 4: the S3 native WiFi driver is gone (the C6 owns the radio + NAPT).
  // No WiFi.mode()/esp_wifi_init() here — that boot-path init is exactly the
  // ~154 KB internal-SRAM the eppp uplink reclaims. The uplink is started below.
  battery_begin();
  sysmon_begin();     // CPU-load idle hooks + status-bar toggle from NVS
  pwr_begin();
  wifi_load_all();
  wifi_rebuild_multi();
  tz_load();     // also applies the loaded time zone (tz_sel is settings.cpp-private)
  theme_load();  // applies saved light/dark panel inversion
  term_font_load();
  dim_load();    // grey/dim dither density for terminal renderers
  bt_cfg_load();
  bt_ble_start();   // honour the persisted master toggle at boot: bring the BLE
                    // radio up (and the status-bar glyph with it) when BT is
                    // enabled, instead of only on the first Settings/app visit.
                    // No-op when the toggle is off (bt_ble_start checks it).
  ts_cfg_load();
  libssh_begin();
  // Task 4: bring the eppp uplink to the C6 up in the background (non-blocking —
  // the launcher must appear even with the C6 powered down). Replaces the old
  // WiFiMulti.run() boot-time association.
  net_link_start();

  launcher_render();
}

// Deliver a key to the current app (or the launcher). This is the single
// path every key takes -- the CardKB, the scroll wheel and the USB console's
// "app key" injection all funnel through here, so an app's exit handling
// (handle_key returning false -> exit() callback -> launcher) happens the same
// way regardless of the key's source.
static void deck_dispatch_key(uint8_t k)
{
  // CardKB Fn+Esc (0x80): global Command Palette.
  if (k == 0x80) {
    palette_toggle();
    dirty = true;
    return;
  }
  if (palette_is_open()) {
    palette_key(k);
    dirty = true;
    return;
  }
  if (current_app >= 0 && k == CK_ESC) {
    bool kept = deck_app_list()[current_app]->handle_key(k);
    if (!kept) {
      // Explicit exit: tear down and remove from suspended list.
      if (deck_app_list()[current_app]->exit) deck_app_list()[current_app]->exit();
      current_app = -1;
    }
  } else if (current_app < 0) {
    launcher_key(k);
  } else {
    deck_app_list()[current_app]->handle_key(k);
  }
  dirty = true;
}

void deck_loop()
{
  static uint8_t  repeat_key = 0;
  static uint32_t repeat_next_ms = 0;
  static uint8_t  last_tap_key = 0;
  static uint32_t last_tap_ms = 0;

  serial_poll();              // USB-serial REPLs: "ts ...", "wifi ...", "app ..."
  c6_status_poll();          // refresh cached C6 WiFi/VPN status (self-gated to ~3s)
  sysmon_sample();           // CPU-load estimate (self-gated to ~500ms windows)

  // Scroll wheel: synthesize K_UP / K_DOWN per rotation step, K_ENTER on click.
  // Every existing app already handles those keys — no per-app plumbing needed.
  // Wheel events skip the CardKB double-tap / auto-repeat tracker so slow turns
  // don't accidentally arm sticky Ctrl/Shift or trigger 10Hz repeat.
  {
    int8_t wd = 0; bool wc = false;
    if (wheel_poll(&wd, &wc)) {
      last_activity_ms = millis();
      repeat_key = 0;                 // any wheel input cancels a synthesised repeat
      if (wd != 0) {
        uint8_t synth = (wd < 0) ? KEY_WHEEL_UP : KEY_WHEEL_DOWN;
        int steps = wd < 0 ? -wd : wd;
        if (steps > 8) steps = 8;     // clamp bursts so a big flick doesn't hang the UI
        for (int i = 0; i < steps; i++) deck_dispatch_key(synth);
      }
      if (wc) deck_dispatch_key(KEY_ENTER);
    }
  }

  for (int cardkb_burst = 0; cardkb_burst < 4; cardkb_burst++) {
    Wire.requestFrom((uint8_t)CARDKB_ADDR, (uint8_t)1);
    if (!Wire.available()) break;
    uint8_t k = Wire.read();
    if (k == 0) break;

    uint32_t now = millis();
    last_activity_ms = now;                 // keypress resets the idle-sleep timer
    Serial.printf("[key] 0x%02X  +%lums\r\n", k, (unsigned long)(now - last_tap_ms));

    // Any physical press cancels an in-flight synthesized repeat.
    repeat_key = 0;

    // Double-tap (same key within 300ms) starts repeat — but not for Esc, nor
    // Tab/Space, whose double-tap arms the Ctrl/Shift modifiers in the SSH app.
    if (k != CK_ESC && k != 0x09 && k != 0x20 &&
        k == last_tap_key && (now - last_tap_ms) < 300) {
      repeat_key = k;
      repeat_next_ms = now + 200;      // first repeat after 200ms
    }
    last_tap_key = k;
    last_tap_ms = now;

    deck_dispatch_key(k);
  }

  // Synthesized auto-repeat while no new key comes in.
  if (repeat_key && millis() >= repeat_next_ms) {
    deck_dispatch_key(repeat_key);
    repeat_next_ms = millis() + 100;      // 10Hz
  }

  // Task 4: no periodic WiFiMulti reconnect — the C6 owns the radio and the eppp
  // link self-maintains (eppp_connect retries inside net_link's background task).
  // The old ts_ensure() tick is gone with the S3-side MicroLink (Task 6 wires the
  // SSH->tailnet data path over the link instead).

  // Battery sampling every ~3s; repaint on any change.
  static uint32_t last_bat_ms = 0;
  if (millis() - last_bat_ms > 3000) {
    last_bat_ms = millis();
    int prev_pct = bat_pct; bool prev_chg = bat_charging;
    battery_sample();
    if (bat_pct != prev_pct || bat_charging != prev_chg) dirty = true;
  }

  // BOOT button (GPIO0): a tap enters light sleep; the same button wakes, and the
  // press that woke us is ignored until released. (Deep sleep removed.)
  if (sleep_btn.update(digitalRead(PIN_SLEEP_BTN) == LOW, millis(), &last_activity_ms)) {
    enter_light_sleep();
  }

  // Idle sleep: light sleep after the timeout.
  uint32_t idle = millis() - last_activity_ms;
  if (deck::should_enter_light_sleep(idle, pwr_light_s)) enter_light_sleep();

  if (millis() - last_render_ms > deck::idle_render_interval_ms(current_app)) {
    last_render_ms = millis();
    dirty = true;
  }

  if (toast_tick()) dirty = true;

  // Background state watchers -> Toast notifications (skip initial boot settle).
  {
    static bool init = false;
    static bool prev_wifi = false, prev_vpn = false, low_bat_warned = false;
    const c6_status_t *cs = c6_status_cached();
    bool wifi_ok = net_link_up() && cs && cs->wifi_up;
    bool vpn_ok  = deck::vpn_is_up();
    if (!init && millis() > 8000) {
      init = true;
      prev_wifi = wifi_ok;
      prev_vpn  = vpn_ok;
    } else if (init) {
      if (wifi_ok != prev_wifi) {
        prev_wifi = wifi_ok;
        deck::toast(wifi_ok ? "WiFi connected" : "WiFi disconnected", 2500, wifi_ok);
      }
      if (vpn_ok && !prev_vpn) {
        deck::toast("Tailscale connected", 2500, true);
      }
      prev_vpn = vpn_ok;
      if (bat_pct >= 0 && bat_pct <= 15 && !bat_charging) {
        if (!low_bat_warned) {
          low_bat_warned = true;
          deck::toast("Battery low!", 3500, true);
        }
      } else if (bat_pct > 20 || bat_charging) {
        low_bat_warned = false;
      }
    }
  }

  if (dirty) {
    dirty = false;
    if (palette_is_open())     palette_render();
    else if (current_app < 0)  launcher_render();
    else                       deck_app_list()[current_app]->render();
    if (toast_active())        toast_draw();
  }

  // ST7305 ghost-buster disabled for now (periodic inversion flash).
  // {
  //   static uint32_t ghost_bust_at = 0;
  //   if (last_activity_ms > ghost_bust_at &&
  //       millis() - last_activity_ms > 1200) {
  //     ghost_bust_at = last_activity_ms;
  //     deck_screen_ghost_bust();
  //   }
  // }

  delay(5);
}

// --- USB-serial app control: "app list" | "app <name>" | "app key <hex>" ---
// The deck's only input is the CardKB on I2C, so a headless/bench test cannot
// drive the UI. These commands launch an app by name and inject key events so
// the whole app flow (connect, error, session) can be exercised over USB.
static int app_find_by_name(const char *name)
{
  auto &list = deck_app_list();
  for (size_t i = 0; i < list.size(); i++) {
    if (list[i] && list[i]->name && strcasecmp(list[i]->name, name) == 0)
      return (int)i;
  }
  return -1;
}

static void app_serial_exec(const String &line)
{
  if (!line.startsWith("app")) return;
  String rest = line.substring(3); rest.trim();

  if (rest == "list") {
    auto &list = deck_app_list();
    Serial.printf("[app] %u registered\r\n", (unsigned)list.size());
    for (size_t i = 0; i < list.size(); i++)
      Serial.printf("[app] %u: %s (%s)\r\n", (unsigned)i,
                    list[i]->name, list[i]->tagline);
    return;
  }
  if (rest.startsWith("key ")) {
    String h = rest.substring(4); h.trim();
    long v = strtol(h.c_str(), nullptr, 16);
    uint8_t k = (uint8_t)v;
    Serial.printf("[app] key 0x%02X -> app %d\r\n", k, current_app);
    // Route through the same dispatch as a real keypress, so the app's exit
    // path runs: an Esc handler returning false must actually leave the app
    // (and call its exit() callback). Calling handle_key() directly skipped
    // that, so an injected Esc could never close the app.
    deck_dispatch_key(k);
    dirty = true;
    return;
  }
  if (rest.startsWith("keydec ")) {
    long v = strtol(rest.substring(7).c_str(), nullptr, 10);
    uint8_t k = (uint8_t)v;
    Serial.printf("[app] key %d -> app %d\r\n", (int)k, current_app);
    deck_dispatch_key(k);
    dirty = true;
    return;
  }
  // "app <name>" — launch that app (as if selected in the launcher).
  int idx = app_find_by_name(rest.c_str());
  if (idx < 0) {
    Serial.printf("[app] no such app: %s\r\n", rest.c_str());
    return;
  }
  current_app = idx;
  deck_app_list()[current_app]->enter();
  Serial.printf("[app] launched %s\r\n", deck_app_list()[current_app]->name);
  dirty = true;
}

// "reboot" — restart the deck. The C6's role flag (mode sniffer|gateway) is
// only read at boot, so switching roles needs a restart on both boards; this
// saves reflashing the S3 just to pick the new transport up.
static void reboot_serial_exec(const String &line)
{
  if (line == "palette") { palette_toggle(); dirty = true; return; }
  if (line == "gpio18")  { Serial.printf("[gpio18] val=%d\r\n", digitalRead(PIN_DICTATE_BTN)); return; }
  if (line != "reboot") return;
  Serial.printf("[reboot] restarting\r\n");
  Serial.flush();
  delay(100);
  ESP.restart();
}

void deck_request_sleep()
{
  enter_light_sleep();
}

static deck::AppSwitcher g_switcher;

bool deck_app_is_suspended(int app_idx)
{
  return g_switcher.is_suspended(app_idx);
}

void deck_close_app(int app_idx)
{
  auto &list = deck_app_list();
  if (app_idx < 0 || app_idx >= (int)list.size()) return;
  if (app_idx == current_app) {
    if (list[app_idx]->exit) list[app_idx]->exit();
    current_app = -1;
  } else if (g_switcher.remove(app_idx)) {
    if (list[app_idx]->exit) list[app_idx]->exit();
  }
  dirty = true;
}

void deck_switch_app(int app_idx, bool suspend_current)
{
  auto &list = deck_app_list();
  if (current_app >= 0 && current_app < (int)list.size() && current_app != app_idx) {
    if (suspend_current) {
      if (list[current_app]->suspend) list[current_app]->suspend();
      int evicted = g_switcher.suspend(current_app);
      if (evicted >= 0 && evicted < (int)list.size() && list[evicted]->exit) {
        list[evicted]->exit();
      }
    } else {
      if (list[current_app]->exit) list[current_app]->exit();
      g_switcher.remove(current_app);
    }
  }
  if (app_idx < 0 || app_idx >= (int)list.size()) {
    current_app = -1;
  } else {
    current_app = app_idx;
    if (g_switcher.remove(app_idx)) {
      if (list[current_app]->resume) list[current_app]->resume();
    } else {
      list[current_app]->enter();
    }
  }
  dirty = true;
}
