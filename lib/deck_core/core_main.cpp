// deck_setup()/deck_loop() — the former setup()/loop() bodies.
// (Relocated from src/main.cpp ~2468-2574.)
#include "deck_core_internal.h"
#include <Wire.h>
#include <libssh_esp32.h>

static bool dirty = true;
// Apps (e.g. app-ssh) call this to force an immediate repaint instead of waiting
// for the next ~200ms render tick (avoids input/output lag on live sessions).
namespace deck { void request_render() { dirty = true; } }
static uint32_t last_render_ms = 0;

void deck_setup()
{
  launcher_sort();   // static registrars (REGISTER_APP) have run by now

  Serial.begin(115200);
  delay(300);
  Serial.println("[boot]");

  deck_screen_begin();

  Wire.begin(I2C_SDA, I2C_SCL);
  Wire.setClock(100000);

  WiFi.mode(WIFI_STA);
  wifi_load_all();
  wifi_rebuild_multi();
  tz_load();     // also applies the loaded time zone (tz_sel is settings.cpp-private)
  term_font_load();
  bt_cfg_load();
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

  Wire.requestFrom((uint8_t)CARDKB_ADDR, (uint8_t)1);
  if (Wire.available()) {
    uint8_t k = Wire.read();
    if (k != 0) {
      uint32_t now = millis();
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
