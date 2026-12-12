// deck_setup()/deck_loop() — the former setup()/loop() bodies.
// (Relocated from src/main.cpp ~2468-2574.)
#include "deck_core_internal.h"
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
static bool btn_ignore_hold = false;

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
  gpio_wakeup_enable((gpio_num_t)PIN_SLEEP_BTN, GPIO_INTR_LOW_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  esp_light_sleep_start();                        // wakes only on the BOOT button
  gpio_wakeup_disable((gpio_num_t)PIN_SLEEP_BTN);
  deck::sleep_anim_wake();      // startle on resume, then hand back to the UI
  last_activity_ms = millis(); dirty = true; btn_ignore_hold = true;  // resume
}

static void pwr_begin()
{
  pwr_cfg_load();
  pinMode(PIN_SLEEP_BTN, INPUT_PULLUP);      // BOOT: sleep
  pinMode(PIN_DICTATE_BTN, INPUT_PULLUP);    // KEY: dictation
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

void deck_loop()
{
  static uint8_t  repeat_key = 0;
  static uint32_t repeat_next_ms = 0;
  static uint8_t  last_tap_key = 0;
  static uint32_t last_tap_ms = 0;

  auto dispatch_key = [](uint8_t k) {
    if (current_app >= 0 && k == CK_ESC) {
      bool kept = deck_app_list()[current_app]->handle_key(k);
      if (!kept) {
        // Let the app release whatever it claimed before the launcher takes
        // over (e.g. app-sniffer frees the GPIO43/44 pads it muxed to UART).
        if (deck_app_list()[current_app]->exit) deck_app_list()[current_app]->exit();
        current_app = -1;
      }
    } else if (current_app < 0) {
      launcher_key(k);
    } else {
      deck_app_list()[current_app]->handle_key(k);
    }
    dirty = true;
  };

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
        for (int i = 0; i < steps; i++) dispatch_key(synth);
      }
      if (wc) dispatch_key(KEY_ENTER);
    }
  }

  Wire.requestFrom((uint8_t)CARDKB_ADDR, (uint8_t)1);
  if (Wire.available()) {
    uint8_t k = Wire.read();
    if (k != 0) {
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

      dispatch_key(k);
    }
  }

  // Synthesized auto-repeat while no new key comes in.
  if (repeat_key && millis() >= repeat_next_ms) {
    dispatch_key(repeat_key);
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
  static uint32_t btn_down_ms = 0;
  {
    bool down = (digitalRead(PIN_SLEEP_BTN) == LOW);
    uint32_t now = millis();
    if (btn_ignore_hold) {
      if (!down) btn_ignore_hold = false;          // wake-press released -> resume normal
      btn_down_ms = 0;
    } else if (down) {
      if (btn_down_ms == 0) { btn_down_ms = now; last_activity_ms = now; }
    } else if (btn_down_ms != 0) {                  // released
      uint32_t held = now - btn_down_ms;
      btn_down_ms = 0;
      if (held > 40) enter_light_sleep();
    }
  }

  // KEY button (GPIO18): free for now — dictation (voice STT) is disabled pending
  // a lighter transport (the SSH-exec approach exhausted RAM alongside mosh).
  // Intentionally not wired to anything, so a press does nothing (no stray key).

  // Idle sleep: light sleep after the timeout.
  uint32_t idle = millis() - last_activity_ms;
  if (pwr_light_s && idle > (uint32_t)pwr_light_s * 1000) enter_light_sleep();

  if (millis() - last_render_ms > 1000) {
    last_render_ms = millis();
    dirty = true;
  }

  if (dirty) {
    dirty = false;
    if (current_app < 0) launcher_render();
    else                 deck_app_list()[current_app]->render();
  }

  // ST7305 ghost-buster. The only clearing method that actually works is a
  // panel-wide inversion flash — ugly if it fires DURING a scroll. Fire it
  // ONCE per activity burst, after things have settled (~1.2s since the last
  // keypress / wheel tick). last_activity_ms is updated by every input event.
  {
    static uint32_t ghost_bust_at = 0;
    if (last_activity_ms > ghost_bust_at &&
        millis() - last_activity_ms > 1200) {
      ghost_bust_at = last_activity_ms;
      deck_screen_ghost_bust();
    }
  }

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
    if (current_app >= 0) deck_app_list()[current_app]->handle_key(k);
    else                 launcher_key(k);
    dirty = true;
    return;
  }
  if (rest.startsWith("keydec ")) {
    long v = strtol(rest.substring(7).c_str(), nullptr, 10);
    uint8_t k = (uint8_t)v;
    Serial.printf("[app] key %d -> app %d\r\n", (int)k, current_app);
    if (current_app >= 0) deck_app_list()[current_app]->handle_key(k);
    else                 launcher_key(k);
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
  if (line != "reboot") return;
  Serial.printf("[reboot] restarting\r\n");
  Serial.flush();
  delay(100);
  ESP.restart();
}
