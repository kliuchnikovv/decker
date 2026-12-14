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

  // --- raw 1bpp frame path --------------------------------------------------
  // The u8g2 path draws tile-by-tile (38x50 tiles). A full-screen 1bpp frame
  // (e.g. a game) is cheaper written directly into the controller's GRAM as one
  // packed buffer, bypassing u8g2 entirely.
  //
  // Panel geometry in the controller's NATIVE orientation: 300 wide, 400 tall.
  // Each byte holds a 4(x) x 2(y) block of pixels; the buffer is row-major over
  // those blocks:
  //
  //     index = (y / 2) * 75 + (x / 4)
  //     bit   = 7 - ((x % 4) * 2 + (y % 2))
  //
  // (300/4) * (400/2) = 75 * 200 = 15000 bytes = 300*400/8, as it must be for 1bpp.
  //
  // The pack is in the controller's native (portrait) frame. A landscape
  // 400x300 image is written by transposing: panel (px,py) = (dy,dx).
  //
  // Bit 0 = ink (black), bit 1 = background -- the panel's inversion is OFF by
  // default (0x20), so a 0 bit is white.
  static constexpr int RAW_W = 300, RAW_H = 400;
  static constexpr int RAW_ROW_BYTES = RAW_W / 4;             // 75
  static constexpr int RAW_ROWS      = RAW_H / 2;              // 200
  static constexpr int RAW_FB_BYTES  = RAW_ROW_BYTES * RAW_ROWS;  // 15000

  // Write a packed 15000-byte frame to the panel.
  //
  // `mapping` selects the pixel mapping, mirroring the reference Doom port:
  //   bit0 = mirror X, bit1 = invert Y.
  // Mapping 1 (mirror X, no Y flip) is what a landscape 400x300 source needs,
  // because transposing alone yields a mirrored image.
  //
  // The controller does NOT auto-increment from the end of one row into the
  // next, so the frame is written row by row (RASET per row). A single flat
  // transfer smears the image into vertical striping -- that was measured on
  // glass, twice, and is not a preference.
  //
  // `x_off`/`y_off` shift the write window in native (portrait) coordinates.
  void rawFlush(const uint8_t *packed, int x_off = 0, int y_off = 0, int mapping = 1);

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
