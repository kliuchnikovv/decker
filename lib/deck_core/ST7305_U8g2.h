#pragma once

#include <Arduino.h>
#include <SPI.h>
#include <U8g2lib.h>

class ST7305_U8g2 {
private:
  int _sck;
  int _mosi;
  int _dc;
  int _cs;
  int _rst;
  SPIClass *_spi = nullptr;
  U8G2 u8g2_wrapper;
  uint8_t *_my_buf = nullptr;
  uint8_t *_shadow_buf = nullptr;
  bool _shadow_valid[50] = {false};
  void invalidateShadow();

  void _cmd(uint8_t cmd);
  void _data(const uint8_t *data, size_t len);
  void _cmd_data(uint8_t cmd, const uint8_t *data, size_t len);

  static uint8_t u8x8_d_st7305_custom(u8x8_t *u8x8, uint8_t msg, uint8_t arg_int, void *arg_ptr);
  static uint8_t u8x8_byte_custom(u8x8_t *u8x8, uint8_t msg, uint8_t arg_int, void *arg_ptr);

public:
  ST7305_U8g2(int sck = 11, int mosi = 12, int dc = 5, int cs = 40, int rst = 41);
  ~ST7305_U8g2();

  // tile_buf_height 0 means full-buffer mode, about 15 KB RAM for 300x400.
  // A smaller value can be used with firstPage()/nextPage(), but this demo uses full-buffer mode.
  void begin(uint8_t tile_buf_height = 0, const u8g2_cb_t *rotation = U8G2_R0);
  void reset();
  void fullInit();
  // Panel-wide inversion (ST7305 0x21 on / 0x20 off). fullInit() leaves it ON,
  // which is the deck's default "dark" look; setInvert(false) is the light theme.
  void setInvert(bool on);

  // --- power / sleep -------------------------------------------------------
  // HPM (0x38) = panel self-refreshes at ~32 Hz; LPM (0x39) = ~1 Hz. The image
  // in GRAM is unchanged by the switch, so LPM is what we want while the deck
  // sleeps (the panel keeps showing the last frame on its own).
  void setPowerMode(bool lpm);
  // Display ON (0x29) / OFF (0x28). 0x28 blanks the panel entirely - never use it
  // for "sleep", use setPowerMode(true) instead.
  void displayOn();
  void displayOff();

  // Prepare the panel for the MCU going to sleep: park the SPI pins in a known
  // idle state and switch the controller to LPM. The pins must be HELD while
  // the MCU sleeps - see sleepHoldPins()/sleepReleasePins().
  void sleepPrepare();
  // Re-arm the panel after the MCU woke up: release the pin holds, switch back
  // to HPM and make sure the display is on. Cheap enough to call unconditionally.
  void sleepResume();
  // Full re-init of the controller (reset + the whole init sequence). Needed if
  // the panel lost power/reset while the MCU was asleep - the ST7305 then comes
  // up with "display off" and an empty GRAM, so the frame has to be redrawn.
  void reinit();
  // Hold / release the display pins' output level across a sleep window. Without
  // this the RST pad drops LOW while the TOP power domain is down, which
  // hardware-resets the ST7305 and blanks the panel (its power-on default is
  // "display off"), losing the frame we wanted to keep on screen.
  void sleepHoldPins();
  void sleepReleasePins();

  U8G2 *getU8g2()
  {
    return &u8g2_wrapper;
  }
};
