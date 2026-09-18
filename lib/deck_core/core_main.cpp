// deck_setup()/deck_loop() — the former setup()/loop() bodies.
// (Relocated from src/main.cpp ~2468-2574.)
#include "deck_core_internal.h"
#include <Wire.h>
#include <libssh_esp32.h>
#include <esp_sleep.h>            // light/deep sleep + wake sources
#include <driver/gpio.h>          // gpio_wakeup_enable for light-sleep button wake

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
// Two-stage idle sleep — the CardKB cannot wake the MCU (no INT line):
//   idle > pwr_light_s -> light sleep (state kept, instant resume)
//   idle > pwr_deep_s  -> deep sleep  (full off, reboots on wake)
// Wake source for both is the GPIO18 side button; a long-press of it powers off.
uint16_t pwr_light_s = 120;      // idle secs -> light sleep (0 = disabled)
uint16_t pwr_deep_s  = 600;      // idle secs -> deep sleep  (0 = disabled)
uint32_t last_activity_ms = 0;

void pwr_cfg_load()
{
  Preferences prefs;
  prefs.begin("settings", true);
  pwr_light_s = prefs.getUShort("pwr_lt", 120);
  pwr_deep_s  = prefs.getUShort("pwr_dp", 600);
  prefs.end();
}
void pwr_cfg_save()
{
  Preferences prefs;
  prefs.begin("settings", false);
  prefs.putUShort("pwr_lt", pwr_light_s);
  prefs.putUShort("pwr_dp", pwr_deep_s);
  prefs.end();
}

static void pwr_sleep_note()
{
  if (!deck::u8g2) return;
  deck::u8g2->clearBuffer(); deck::u8g2->setDrawColor(1);
  deck::u8g2->setFont(u8g2_font_10x20_tf);
  const char *l1 = "Sleeping";
  deck::u8g2->drawStr((deck::SCREEN_W - deck::u8g2->getStrWidth(l1)) / 2, 150, l1);
  deck::u8g2->setFont(u8g2_font_6x13_tf);
  const char *l2 = "press side button to wake";
  deck::u8g2->drawStr((deck::SCREEN_W - deck::u8g2->getStrWidth(l2)) / 2, 175, l2);
  deck::u8g2->sendBuffer();
}

static void enter_deep_sleep()
{
  pwr_sleep_note();
  delay(80);
  WiFi.disconnect(true, false);
  esp_sleep_enable_ext0_wakeup((gpio_num_t)PIN_WAKE_BTN, 0);  // wake on button low
  esp_deep_sleep_start();                                     // never returns; reboots on wake
}

static void enter_light_sleep()
{
  pwr_sleep_note();
  delay(80);
  gpio_wakeup_enable((gpio_num_t)PIN_WAKE_BTN, GPIO_INTR_LOW_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  uint32_t esc = (pwr_deep_s > pwr_light_s) ? (uint32_t)(pwr_deep_s - pwr_light_s) : 0;
  if (esc) esp_sleep_enable_timer_wakeup((uint64_t)esc * 1000000ULL);
  esp_light_sleep_start();
  esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
  gpio_wakeup_disable((gpio_num_t)PIN_WAKE_BTN);
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
  if (cause == ESP_SLEEP_WAKEUP_TIMER) { enter_deep_sleep(); }  // no button -> power off
  else { last_activity_ms = millis(); dirty = true; btn_ignore_hold = true; }  // button -> resume
}

static void pwr_begin()
{
  pwr_cfg_load();
  pinMode(PIN_WAKE_BTN, INPUT_PULLUP);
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

  audio_begin();

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(true);          // modem-sleep: radio dozes between beacons (big idle saving)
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
  Serial.printf("[boot] %d saved wifi network(s)\r\n", known_count);
  if (known_count > 0) wifi_multi.run();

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
      if (!kept) current_app = -1;
    } else if (current_app < 0) {
      launcher_key(k);
    } else {
      deck_app_list()[current_app]->handle_key(k);
    }
    dirty = true;
  };

  ts_serial_poll();          // USB-serial provisioning: "ts set authkey=..", "ts on/off/show"
  sysmon_sample();           // CPU-load estimate (self-gated to ~500ms windows)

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

  // Periodic WiFiMulti reconnect — skip while user is actively doing WiFi setup.
  static uint32_t last_multi_ms = 0;
  bool wifi_busy = (current_app >= 0 && deck_app_list()[current_app] == &settings_app &&
                    deck_settings_busy());
  if (!wifi_busy && millis() - last_multi_ms > 10000) {
    last_multi_ms = millis();
    if (wifi_multi_dirty) wifi_rebuild_multi();
    if (known_count > 0 && WiFi.status() != WL_CONNECTED) wifi_multi.run();
    ts_ensure();     // bring the Tailscale tunnel up alongside the wifi state
  }

  // Battery sampling every ~3s; repaint on any change.
  static uint32_t last_bat_ms = 0;
  if (millis() - last_bat_ms > 3000) {
    last_bat_ms = millis();
    int prev_pct = bat_pct; bool prev_chg = bat_charging;
    battery_sample();
    if (bat_pct != prev_pct || bat_charging != prev_chg) dirty = true;
  }

  // KEY side button (GPIO18): short press = light sleep, long-press (>1.5s) = deep
  // sleep. Same button wakes; the press that woke us is ignored until released.
  static uint32_t btn_down_ms = 0;
  static bool     btn_acted   = false;   // deep-sleep already fired this hold
  {
    bool down = (digitalRead(PIN_WAKE_BTN) == LOW);
    uint32_t now = millis();
    if (btn_ignore_hold) {
      if (!down) btn_ignore_hold = false;          // wake-press released -> resume normal
      btn_down_ms = 0; btn_acted = false;
    } else if (down) {
      if (btn_down_ms == 0) { btn_down_ms = now; last_activity_ms = now; btn_acted = false; }
      else if (!btn_acted && now - btn_down_ms > 1500) { btn_acted = true; enter_deep_sleep(); }
    } else if (btn_down_ms != 0) {                  // released
      uint32_t held = now - btn_down_ms;
      btn_down_ms = 0;
      if (!btn_acted && held > 40) enter_light_sleep();   // short tap = light sleep
      btn_acted = false;
    }
  }

  // Idle sleep: deep after the longer timeout, light after the shorter one.
  uint32_t idle = millis() - last_activity_ms;
  if (pwr_deep_s && idle > (uint32_t)pwr_deep_s * 1000)        enter_deep_sleep();
  else if (pwr_light_s && idle > (uint32_t)pwr_light_s * 1000) enter_light_sleep();

  if (millis() - last_render_ms > 200) {
    last_render_ms = millis();
    dirty = true;
  }

  if (dirty) {
    dirty = false;
    if (current_app < 0) launcher_render();
    else                 deck_app_list()[current_app]->render();
  }

  delay(5);
}
