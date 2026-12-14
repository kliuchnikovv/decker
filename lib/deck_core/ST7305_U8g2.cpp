#include "ST7305_U8g2.h"
#include <driver/gpio.h>   // gpio_hold_en/dis - keep the panel alive across sleep

#define SPI_CLK 24000000
#define ST7305_TILE_WIDTH 38
#define ST7305_TILE_HEIGHT 50
#define ST7305_BUFFER_ROW_BYTES (ST7305_TILE_WIDTH * 8)

static ST7305_U8g2 *g_lcd_instance = nullptr;

static u8x8_display_info_t st7305_display_info = {
  /* chip_enable_level = */ 0,
  /* chip_disable_level = */ 1,
  /* post_chip_enable_wait_ns = */ 0,
  /* pre_chip_disable_wait_ns = */ 0,
  /* reset_pulse_width_ms = */ 20,
  /* post_reset_wait_ms = */ 50,
  /* sda_setup_time_ns = */ 0,
  /* sck_pulse_width_ns = */ 0,
  /* sck_clock_hz = */ SPI_CLK,
  /* spi_mode = */ 0,
  /* i2c_bus_clock_100kHz = */ 4,
  /* data_setup_time_ns = */ 0,
  /* write_pulse_width_ns = */ 0,
  /* tile_width = */ ST7305_TILE_WIDTH,
  /* tile_height = */ ST7305_TILE_HEIGHT,
  /* default_x_offset = */ 0,
  /* flip_mode_x_offset = */ 0,
  /* pixel_width = */ 300,
  /* pixel_height = */ 400
};

ST7305_U8g2::ST7305_U8g2(int sck, int mosi, int dc, int cs, int rst)
  : _sck(sck), _mosi(mosi), _dc(dc), _cs(cs), _rst(rst)
{
  _spi = new SPIClass(HSPI);
  g_lcd_instance = this;
}

ST7305_U8g2::~ST7305_U8g2()
{
  if (_spi) {
    _spi->end();
    delete _spi;
  }
  if (_my_buf) {
    free(_my_buf);
  }
  if (_shadow_buf) {
    free(_shadow_buf);
  }
  if (g_lcd_instance == this) {
    g_lcd_instance = nullptr;
  }
}

void ST7305_U8g2::_cmd(uint8_t cmd)
{
  digitalWrite(_dc, LOW);
  digitalWrite(_cs, LOW);
  _spi->transfer(cmd);
  digitalWrite(_cs, HIGH);
}

void ST7305_U8g2::_data(const uint8_t *data, size_t len)
{
  digitalWrite(_dc, HIGH);
  digitalWrite(_cs, LOW);
  _spi->transferBytes((uint8_t *)data, nullptr, len);
  digitalWrite(_cs, HIGH);
}

void ST7305_U8g2::_cmd_data(uint8_t cmd, const uint8_t *data, size_t len)
{
  digitalWrite(_dc, LOW);
  digitalWrite(_cs, LOW);
  _spi->transfer(cmd);
  if (len > 0) {
    digitalWrite(_dc, HIGH);
    _spi->transferBytes((uint8_t *)data, nullptr, len);
  }
  digitalWrite(_cs, HIGH);
}

void ST7305_U8g2::reset()
{
  digitalWrite(_rst, HIGH);
  delay(50);
  digitalWrite(_rst, LOW);
  delay(20);
  digitalWrite(_rst, HIGH);
  delay(50);
}

uint8_t ST7305_U8g2::u8x8_byte_custom(u8x8_t *u8x8, uint8_t msg, uint8_t arg_int, void *arg_ptr)
{
  (void)u8x8;
  (void)arg_int;
  (void)arg_ptr;

  switch (msg) {
    case U8X8_MSG_BYTE_INIT:
    case U8X8_MSG_BYTE_START_TRANSFER:
    case U8X8_MSG_BYTE_END_TRANSFER:
    case U8X8_MSG_BYTE_SET_DC:
    case U8X8_MSG_BYTE_SEND:
    default:
      return 1;
  }
}

uint8_t ST7305_U8g2::u8x8_d_st7305_custom(u8x8_t *u8x8, uint8_t msg, uint8_t arg_int, void *arg_ptr)
{
  (void)arg_int;

  if (!g_lcd_instance) {
    return 0;
  }

  switch (msg) {
    case U8X8_MSG_DISPLAY_SETUP_MEMORY:
      u8x8_d_helper_display_setup_memory(u8x8, &st7305_display_info);
      break;

    case U8X8_MSG_DISPLAY_INIT:
      g_lcd_instance->fullInit();
      break;

    case U8X8_MSG_DISPLAY_DRAW_TILE: {
      u8x8_tile_t *tile = (u8x8_tile_t *)arg_ptr;
      uint8_t cnt = tile->cnt;
      uint8_t y_pos = tile->y_pos;
      uint8_t x_pos = tile->x_pos;

      int first_col = x_pos * 8;
      int last_col = (x_pos + cnt) * 8 - 1;
      if (last_col >= 300) {
        last_col = 299;
      }

      int addr_start = 0x12 + first_col / 12;
      int addr_end = 0x12 + last_col / 12;
      int send_start = (addr_start - 0x12) * 3;
      int send_cnt = (addr_end - addr_start + 1) * 3;

      int addr_first_col = (addr_start - 0x12) * 12;
      int addr_last_col = (addr_end - 0x12) * 12 + 11;
      if (addr_last_col >= 300) {
        addr_last_col = 299;
      }

      uint8_t *row_base = tile->tile_ptr - ((uint16_t)x_pos * 8U);

      if (g_lcd_instance->_shadow_buf && x_pos == 0 &&
          cnt == ST7305_TILE_WIDTH && y_pos < ST7305_TILE_HEIGHT) {
        size_t row_off = (size_t)y_pos * ST7305_BUFFER_ROW_BYTES;
        uint8_t *srow = g_lcd_instance->_shadow_buf + row_off;
        if (g_lcd_instance->_shadow_valid[y_pos] &&
            memcmp(srow, row_base, ST7305_BUFFER_ROW_BYTES) == 0) {
          break;
        }
        memcpy(srow, row_base, ST7305_BUFFER_ROW_BYTES);
        g_lcd_instance->_shadow_valid[y_pos] = true;
      }

      uint8_t col_bounds[] = {(uint8_t)(0x3C - addr_end), (uint8_t)(0x3C - addr_start)};
      g_lcd_instance->_cmd_data(0x2A, col_bounds, sizeof(col_bounds));

      uint8_t row_bounds[] = {(uint8_t)(y_pos * 4), (uint8_t)(y_pos * 4 + 3)};
      g_lcd_instance->_cmd_data(0x2B, row_bounds, sizeof(row_bounds));

      static const uint8_t st_lut[4][4] = {
        {0x00, 0x80, 0x40, 0xC0},
        {0x00, 0x20, 0x10, 0x30},
        {0x00, 0x08, 0x04, 0x0C},
        {0x00, 0x02, 0x01, 0x03},
      };

      uint8_t all_rows[300] = {0};
      for (int sr = 0; sr < 4; sr++) {
        int shift = sr * 2;
        int base_off = sr * send_cnt;
        int idx = base_off + (addr_first_col >> 2) - send_start;

        for (int col = addr_first_col; col <= addr_last_col; col += 4, idx++) {
          all_rows[idx] = st_lut[0][(row_base[col] >> shift) & 3]
                        | st_lut[1][(row_base[col + 1] >> shift) & 3]
                        | st_lut[2][(row_base[col + 2] >> shift) & 3]
                        | st_lut[3][(row_base[col + 3] >> shift) & 3];
        }
      }

      g_lcd_instance->_cmd_data(0x2C, all_rows, (size_t)send_cnt * 4U);
      break;
    }

    default:
      return 0;
  }

  return 1;
}

void ST7305_U8g2::begin(uint8_t tile_buf_height, const u8g2_cb_t *rotation)
{
  pinMode(_dc, OUTPUT);
  pinMode(_cs, OUTPUT);
  pinMode(_rst, OUTPUT);
  digitalWrite(_cs, HIGH);
  digitalWrite(_dc, HIGH);
  digitalWrite(_rst, HIGH);

  _spi->begin(_sck, -1, _mosi, -1);
  _spi->beginTransaction(SPISettings(SPI_CLK, MSBFIRST, SPI_MODE0));

  u8g2_t *u = u8g2_wrapper.getU8g2();
  u8x8_Setup(u8g2_GetU8x8(u), u8x8_d_st7305_custom, u8x8_dummy_cb, u8x8_byte_custom, u8x8_dummy_cb);

  uint8_t tbh = tile_buf_height == 0 ? ST7305_TILE_HEIGHT : tile_buf_height;
  if (tbh > ST7305_TILE_HEIGHT) {
    tbh = ST7305_TILE_HEIGHT;
  }

  size_t buf_sz = ST7305_BUFFER_ROW_BYTES * tbh;
  _my_buf = (uint8_t *)malloc(buf_sz);
  if (!_my_buf) {
    return;
  }
  memset(_my_buf, 0, buf_sz);

  _shadow_buf = (uint8_t *)malloc(buf_sz);
  if (_shadow_buf) {
    memset(_shadow_buf, 0, buf_sz);
  }
  invalidateShadow();

  u8g2_SetupBuffer(u, _my_buf, tbh, u8g2_ll_hvline_vertical_top_lsb, rotation);
  u8g2_InitDisplay(u);
  u8g2_SetPowerSave(u, 0);
}

void ST7305_U8g2::setInvert(bool on)
{
  _cmd(on ? 0x21 : 0x20);   // ST7305: 0x21 = inversion on, 0x20 = off
}

// --- raw 1bpp frame path -----------------------------------------------------
//
// The u8g2 path draws tile-by-tile. A full-screen 1bpp frame is cheaper written
// straight into the controller's GRAM as one packed buffer.
//
// The controller's column addresses span 12 pixels each and its row addresses 2
// lines each, so a window is set in THOSE units, not in pixels.
//
// Per-row addressing is REQUIRED, not a preference: the controller does not
// auto-increment from the end of one row into the start of the next, so a
// single flat transfer smears the image into vertical striping. That was
// measured on glass, twice.
void ST7305_U8g2::rawFlush(const uint8_t *packed, int x_off, int y_off, int mapping)
{
  if (!packed) return;

  // Column units: 12 pixels per address unit. Row units: 2 lines per unit.
  const int COL_UNITS = 12;
  const int ROW_UNITS = 2;

  int col_start_px = x_off;
  int col_end_px   = x_off + RAW_W - 1;
  int row_start_px = y_off;
  int row_end_px   = y_off + RAW_H - 1;

  if (col_start_px < 0) col_start_px = 0;
  if (col_end_px   > RAW_W - 1) col_end_px   = RAW_W - 1;
  if (row_start_px < 0) row_start_px = 0;
  if (row_end_px   > RAW_H - 1) row_end_px   = RAW_H - 1;

  // The column window, in the controller's units.
  //
  // u8g2's own driver (u8x8_d_st7305_custom) expresses it as
  //
  //     addr_start = 0x12 + first_col / 12
  //     addr_end   = 0x12 + last_col  / 12
  //     bounds     = { 0x3C - addr_end, 0x3C - addr_start }
  //
  // i.e. the column addresses run INVERTED from the right (address 0x3C is
  // column 0) and there is a fixed 0x12 offset. Using the SAME arithmetic is
  // the whole point: the raw path then lands the image exactly where the u8g2
  // path does, and the u8g2 path is the one that has visibly worked on this
  // panel for every other app.
  //
  // The reference Doom port on the same board uses {0x01, 0x2A} instead --
  // it rotates the data itself, so its column 0 is a different physical
  // column. Copying that number here would land the image 17 column units
  // (204 pixels) away from where u8g2 puts it.
  const int LAST_UNIT = 0x3C;    // 60
  const int COL_BASE  = 0x12;
  int unit_first = COL_BASE + col_start_px / COL_UNITS;
  int unit_last  = COL_BASE + col_end_px   / COL_UNITS;
  uint8_t col_bounds[2] = {
    (uint8_t)(LAST_UNIT - unit_last),
    (uint8_t)(LAST_UNIT - unit_first),
  };

  digitalWrite(_cs, LOW);
  _cmd_data(0x2A, col_bounds, sizeof(col_bounds));

  // Rows: 2 lines per unit, so a row unit covers a pair of lines.
  int row_unit_first = row_start_px / ROW_UNITS;
  int row_unit_last  = row_end_px   / ROW_UNITS;

  for (int r = row_unit_first; r <= row_unit_last; r++) {
    uint8_t row_bounds[2] = { (uint8_t)r, (uint8_t)r };
    _cmd_data(0x2B, row_bounds, sizeof(row_bounds));

    // RAMWR + the row's data must be ONE cs-low sequence: the controller
    // discards anything fragmented, and a command/data pair needs DC to change
    // between them.
    digitalWrite(_cs, LOW);
    digitalWrite(_dc, LOW);
    _spi->transfer((uint8_t)0x2C);
    digitalWrite(_dc, HIGH);
    _spi->transferBytes((uint8_t *)(packed + (size_t)r * RAW_ROW_BYTES), nullptr, RAW_ROW_BYTES);
    digitalWrite(_cs, HIGH);
  }
  digitalWrite(_cs, HIGH);
}

void ST7305_U8g2::setPowerMode(bool lpm)
{
  _cmd(lpm ? 0x39 : 0x38);  // 0x39 = LPM (~1 Hz refresh), 0x38 = HPM (~32 Hz)
  delay(120);               // datasheet: the mode switch needs settling time
}

void ST7305_U8g2::displayOn()
{
  _cmd(0x29);
  delay(20);
}

void ST7305_U8g2::displayOff()
{
  _cmd(0x28);
  delay(20);
}

// Full controller re-init. The ST7305 boots into "display off" with an empty
// GRAM, so a reset (however it happened) means the panel has to be brought up
// from scratch before anything can be drawn. fullInit() already pulses RST as
// its first step, so there is no extra reset() here.
void ST7305_U8g2::reinit()
{
  fullInit();
}

// Park the SPI lines in their idle state before the MCU stops driving them.
// CS must be HIGH (chip deselected) and DC LOW (the ST7305 samples DC on the
// clock edge - a floating DC would look like random command/data traffic).
void ST7305_U8g2::sleepPrepare()
{
  digitalWrite(_cs, HIGH);
  digitalWrite(_dc, LOW);
  digitalWrite(_rst, HIGH);
  digitalWrite(_sck, LOW);
  digitalWrite(_mosi, LOW);
  setPowerMode(true);       // LPM: 1 Hz refresh instead of 32 Hz while asleep
}

// Wake-up counterpart: the panel may have been reset (or may still be in LPM),
// so bring it back to a known-good state before the UI paints over it.
void ST7305_U8g2::sleepResume()
{
  // Pins were held across sleep so the ST7305 kept its GRAM intact in LPM.
  // Switch back to HPM and assert display-on without pulsing RST (reinit()
  // would wipe GRAM and flash a blank screen for ~250 ms on every wake).
  setPowerMode(false);
  displayOn();
}

// Hold the display pins' levels across the sleep window. The ESP32-S3 powers
// the TOP domain down during light sleep; un-held pads fall to their sleep
// state, and a low RST pulse resets the ST7305 - which blanks the panel and
// throws away the frame we wanted to keep. Holding keeps every pad exactly
// where we parked it.
void ST7305_U8g2::sleepHoldPins()
{
  const gpio_num_t pins[] = {
    (gpio_num_t)_cs, (gpio_num_t)_dc, (gpio_num_t)_rst,
    (gpio_num_t)_sck, (gpio_num_t)_mosi,
  };
  for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
    gpio_hold_en(pins[i]);
  }
}

void ST7305_U8g2::sleepReleasePins()
{
  const gpio_num_t pins[] = {
    (gpio_num_t)_cs, (gpio_num_t)_dc, (gpio_num_t)_rst,
    (gpio_num_t)_sck, (gpio_num_t)_mosi,
  };
  for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
    gpio_hold_dis(pins[i]);
  }
}

void ST7305_U8g2::invalidateShadow()
{
  memset(_shadow_valid, 0, sizeof(_shadow_valid));
}

void ST7305_U8g2::fullInit()
{
  invalidateShadow();
  reset();

  const uint8_t d6[] = {0x17, 0x02};
  const uint8_t d1[] = {0x01};
  const uint8_t c0[] = {0x11, 0x04};
  const uint8_t c1[] = {0x69, 0x69, 0x69, 0x69};
  const uint8_t c2[] = {0x19, 0x19, 0x19, 0x19};
  const uint8_t c4[] = {0x4B, 0x4B, 0x4B, 0x4B};
  const uint8_t d8[] = {0x80, 0xE9};
  const uint8_t b2[] = {0x02};
  const uint8_t b3[] = {0xE5, 0xF6, 0x05, 0x46, 0x77, 0x77, 0x77, 0x77, 0x76, 0x45};
  const uint8_t b4[] = {0x05, 0x46, 0x77, 0x77, 0x77, 0x77, 0x76, 0x45};
  const uint8_t g_timing[] = {0x32, 0x03, 0x1F};
  const uint8_t b7[] = {0x13};
  const uint8_t b0[] = {0x64};
  const uint8_t c9[] = {0x00};
  const uint8_t m36[] = {0x48};
  const uint8_t m3a[] = {0x11};
  const uint8_t b9[] = {0x20};
  const uint8_t b8[] = {0x29};
  const uint8_t win_a[] = {0x12, 0x2A};
  const uint8_t win_b[] = {0x00, 0xC7};
  const uint8_t m35[] = {0x00};
  const uint8_t d0[] = {0xFF};

  _cmd_data(0xD6, d6, sizeof(d6));
  _cmd_data(0xD1, d1, sizeof(d1));
  _cmd_data(0xC0, c0, sizeof(c0));
  _cmd_data(0xC1, c1, sizeof(c1));
  _cmd_data(0xC2, c2, sizeof(c2));
  _cmd_data(0xC4, c4, sizeof(c4));
  _cmd_data(0xC5, c2, sizeof(c2));
  _cmd_data(0xD8, d8, sizeof(d8));
  _cmd_data(0xB2, b2, sizeof(b2));
  _cmd_data(0xB3, b3, sizeof(b3));
  _cmd_data(0xB4, b4, sizeof(b4));
  _cmd_data(0x62, g_timing, sizeof(g_timing));
  _cmd_data(0xB7, b7, sizeof(b7));
  _cmd_data(0xB0, b0, sizeof(b0));
  _cmd(0x11);
  delay(120);
  _cmd_data(0xC9, c9, sizeof(c9));
  _cmd_data(0x36, m36, sizeof(m36));
  _cmd_data(0x3A, m3a, sizeof(m3a));
  _cmd_data(0xB9, b9, sizeof(b9));
  _cmd_data(0xB8, b8, sizeof(b8));
  _cmd(0x21);
  _cmd_data(0x2A, win_a, sizeof(win_a));
  _cmd_data(0x2B, win_b, sizeof(win_b));
  _cmd_data(0x35, m35, sizeof(m35));
  _cmd_data(0xD0, d0, sizeof(d0));
  _cmd(0x38);
  _cmd(0x29);
}
