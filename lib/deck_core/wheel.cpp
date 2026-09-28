// I2C scroll wheel (carotoe M5-Scroll clone) driver on a secondary I2C bus.
//
// Wired to the pin-header: VCC->3V3, GND->GND, SDA->GPIO1, SCL->GPIO2.
// Address 0x40 is safe here — it collides with ES7210 on the PRIMARY bus,
// so the wheel MUST NOT share pins with CardKB (Wire, GPIO13/14). Sharing
// pins by soldering onto the CardKB wire would break I2C on that bus.
//
// The chip protocol on carotoe clones is undocumented; the code below assumes
// the common M5Stack Faces-encoder shape: a single-byte read returns the
// SIGNED accumulated delta since the previous read (auto-clears), and a
// second byte returns the pressed-button state. When the real hardware
// disagrees, adjust the `wheel_poll_hw` block below — the dispatch layer in
// core_main.cpp stays unchanged.
//
// Absent / unpowered chip: wheel_begin() flips a `present` flag off after a
// failed probe and wheel_poll() returns false forever — safe to leave in the
// build before the wheel is soldered on.

#include "deck_core_internal.h"
#include <Wire.h>

static bool     wheel_present = false;
static uint32_t wheel_next_poll_ms = 0;
static uint8_t  wheel_last_pos = 0;      // 8-bit wrap counter from reg 0x10
static bool     wheel_prev_click = false;

// Protocol discovered live (see git log for the discovery pass):
//   reg 0x10 byte 0 — 8-bit position counter, increments by 1 per detent
//                     (wraps naturally); signed diff = rotation delta.
//   reg 0x20 byte 0 — button: 0x01 idle, 0x00 pressed.
// Other bytes at those regs and reg 0x00 aren't useful.
static constexpr uint8_t WHEEL_REG_POS = 0x10;
static constexpr uint8_t WHEEL_REG_BTN = 0x20;

void wheel_begin()
{
  // Second I2C bus. 100 kHz — the wheel's uC is slow and we don't need speed.
  Wire1.begin(WHEEL_SDA_PIN, WHEEL_SCL_PIN, 100000);

  // Bus scan — probes every 7-bit address on BOTH I2C buses so we can triage
  // whether the wheel's chip is alive at all (plug it into CardKB's spot on
  // the primary Wire bus, which has known-good pull-ups) vs. an issue on the
  // secondary Wire1 (no external pull-ups on the pin-header).
  Serial.printf("[wheel] scanning Wire  (SDA=%d SCL=%d)...\r\n", I2C_SDA, I2C_SCL);
  for (uint8_t a = 1; a < 127; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) Serial.printf("[wheel]   Wire  ack 0x%02X\r\n", a);
  }
  Serial.printf("[wheel] scanning Wire1 (SDA=%d SCL=%d)...\r\n",
                WHEEL_SDA_PIN, WHEEL_SCL_PIN);
  int found = 0;
  for (uint8_t a = 1; a < 127; a++) {
    Wire1.beginTransmission(a);
    if (Wire1.endTransmission() == 0) {
      Serial.printf("[wheel]   Wire1 ack 0x%02X\r\n", a);
      found++;
      if (a == WHEEL_ADDR) wheel_present = true;
    }
  }
  Serial.printf("[wheel] Wire1 scan done, %d device(s); target 0x%02X %s\r\n",
                found, WHEEL_ADDR, wheel_present ? "PRESENT" : "absent");

  // Prime the last-position baseline so the first poll doesn't emit a huge
  // synthetic delta from 0 to whatever the chip currently reads.
  if (wheel_present) {
    Wire1.beginTransmission(WHEEL_ADDR);
    Wire1.write(WHEEL_REG_POS);
    if (Wire1.endTransmission() == 0) {
      if (Wire1.requestFrom((uint8_t)WHEEL_ADDR, (uint8_t)1) == 1) {
        wheel_last_pos = Wire1.read();
      }
    }
  }
}

bool wheel_poll(int8_t *out_delta, bool *out_click)
{
  if (!wheel_present) return false;

  uint32_t now = millis();
  if (now < wheel_next_poll_ms) return false;
  wheel_next_poll_ms = now + 20;      // 50 Hz — matches the CardKB polling budget

  auto read_reg = [](uint8_t reg) -> int {
    Wire1.beginTransmission(WHEEL_ADDR);
    Wire1.write(reg);
    if (Wire1.endTransmission() != 0) return -1;
    if (Wire1.requestFrom((uint8_t)WHEEL_ADDR, (uint8_t)1) != 1) return -1;
    return Wire1.read();
  };

  int pos_i = read_reg(WHEEL_REG_POS);
  int btn_i = read_reg(WHEEL_REG_BTN);
  if (pos_i < 0 || btn_i < 0) return false;   // transient bus error — skip tick

  uint8_t pos = (uint8_t)pos_i;
  int8_t  delta = (int8_t)(pos - wheel_last_pos);   // 8-bit wrap → signed diff
  wheel_last_pos = pos;

  bool click = (btn_i == 0x00);        // 0x01 idle, 0x00 pressed
  bool click_edge = (click && !wheel_prev_click);
  wheel_prev_click = click;

  if (delta == 0 && !click_edge) return false;

  if (out_delta) *out_delta = delta;
  if (out_click) *out_click = click_edge;
  return true;
}
