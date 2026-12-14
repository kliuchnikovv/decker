// The panel's 1bpp packing, checked against the working u8g2 driver.
//
// The raw 1bpp path (deck::panel_raw) exists so a full-screen monochrome
// frame can be written straight into the controller's GRAM. It has to agree
// with the u8g2 driver on two things:
//
//   1. WHICH BIT a pixel goes in -- the buffer is row-major over 4(x) x 2(y)
//      blocks, so a byte holds four columns of two lines each.
//
//   2. WHERE A COLUMN ADDRESS GOES -- the controller's column addresses run
//      inverted from the right, with a fixed 0x12 offset.
//
// Both are easy to get subtly wrong and impossible to check without a panel
// on the desk, so they are pinned here against the u8g2 driver's own
// arithmetic.
//
// The deck_core library cannot be linked into the native test environment
// (it pulls in Arduino), so the formulas are restated here. If the driver
// changes, this test must change with it -- that is the point: it is a
// transcription of the driver's rules, and a change to one without the other
// is exactly the bug it exists to catch.

#include <unity.h>
#include <stdint.h>
#include <string.h>

// --- The panel's geometry and packing ---------------------------------------
//
// From deck_core.h (deck::panel_raw) and ST7305_U8g2.h:
//
//     index = (y / 2) * 75 + (x / 4)
//     bit   = 7 - ((x % 4) * 2 + (y % 2))
//
// 300x400 native portrait, 1 bit per pixel, 15000 bytes.
constexpr int PANEL_W = 300, PANEL_H = 400;
constexpr int ROW_BYTES = PANEL_W / 4;              // 75
constexpr int ROWS      = PANEL_H / 2;              // 200
constexpr int FB_BYTES  = ROW_BYTES * ROWS;         // 15000

constexpr int LAST_COL_UNIT = 0x3C;                 // 60
constexpr int COL_UNIT_BASE  = 0x12;

// Where a pixel goes in the packed buffer.
static int packed_index(int x, int y)
{
  return (y / 2) * ROW_BYTES + (x / 4);
}

static int packed_bit(int x, int y)
{
  return 7 - ((x % 4) * 2 + (y % 2));
}

// The column window, as u8g2's driver computes it.
static void column_window(int first_col, int last_col, uint8_t bounds[2])
{
  int addr_start = COL_UNIT_BASE + first_col / 12;
  int addr_end   = COL_UNIT_BASE + last_col  / 12;
  bounds[0] = (uint8_t)(LAST_COL_UNIT - addr_end);
  bounds[1] = (uint8_t)(LAST_COL_UNIT - addr_start);
}

// --- The tests ---------------------------------------------------------------

void test_geometry_is_one_bit_per_pixel(void)
{
  // 300x400 pixels at one bit each is exactly 15000 bytes -- no slack, no
  // rounding. A mismatch here means the buffer and the panel disagree.
  TEST_ASSERT_EQUAL_INT(15000, FB_BYTES);
  TEST_ASSERT_EQUAL_INT(PANEL_W * PANEL_H / 8, FB_BYTES);
}

// Every pixel must land in a distinct bit of a distinct byte.
void test_every_pixel_has_its_own_bit(void)
{
  // A bitmap of which bits are used, one bit per packed byte. 15000 bytes is
  // too big to track byte-by-byte, so track it as a count per byte in a
  // smaller sweep: the pattern repeats every 4 columns x 2 lines, so one
  // 4x2 block is enough to prove it.
  for (int y = 0; y < 2; y++) {
    for (int x = 0; x < 4; x++) {
      // All eight pixels of the block share one byte.
      TEST_ASSERT_EQUAL_INT(0, packed_index(x, y));

      // ...and they take eight DIFFERENT bits of it.
      int bits = 0;
      for (int j = 0; j < 2; j++) {
        for (int i = 0; i < 4; i++) {
          bits |= 1 << packed_bit(i + x, j + y);
        }
      }
      TEST_ASSERT_EQUAL_INT(0xFF, bits);
    }
  }
}

// The packing must match u8g2's own bit assignment.
//
// u8g2's driver composes each output byte from four source columns with a
// lookup table:
//
//     st_lut[0] = {0x00, 0x80, 0x40, 0xC0}
//     st_lut[1] = {0x00, 0x20, 0x10, 0x30}
//     st_lut[2] = {0x00, 0x08, 0x04, 0x0C}
//     st_lut[3] = {0x00, 0x02, 0x01, 0x03}
//
// How the table is indexed (from the driver):
//
//     for (int sr = 0; sr < 4; sr++) {
//         int shift = sr * 2;
//         ... st_lut[sr][(row_base[col + sr] >> shift) & 3] ...
//     }
//
// So st_lut[sr] is the output byte for the source column group sr (the
// column's low two bits), and the INDEX into it is the 2-bit value
// (source_byte >> shift) & 3.
//
// That 2-bit value holds the two lines of the column: bit 0 is the pixel on
// line 0 and bit 1 is the pixel on line 1. Reading st_lut[0]:
//
//     value 0 (line0=0, line1=0) -> 0x00   no ink
//     value 1 (line0=1, line1=0) -> 0x80   bit 7
//     value 2 (line0=0, line1=1) -> 0x40   bit 6
//     value 3 (line0=1, line1=1) -> 0xC0   bits 7 and 6
//
// So for the first column group: line 0 -> bit 7, line 1 -> bit 6. The
// formula bit = 7 - ((px%4)*2 + (py%2)) says the same thing, and the test
// below checks it case by case.
void test_bit_layout_matches_u8g2(void)
{
  static const uint8_t st_lut[4][4] = {
    {0x00, 0x80, 0x40, 0xC0},
    {0x00, 0x20, 0x10, 0x30},
    {0x00, 0x08, 0x04, 0x0C},
    {0x00, 0x02, 0x01, 0x03},
  };

  for (int group = 0; group < 4; group++) {
    // The 2-bit value: bit 0 is the pixel on line 0, bit 1 the one on line 1.
    for (int value = 0; value < 4; value++) {
      uint8_t expected = st_lut[group][value];

      uint8_t actual = 0;
      for (int line = 0; line < 2; line++) {
        int px = group;                 // the column group
        if (value & (1 << line)) {
          actual |= (uint8_t)(1u << packed_bit(px, line));
        }
      }

      TEST_ASSERT_EQUAL_HEX8(expected, actual);
    }
  }
}

// The column window for the full panel width.
//
// u8g2's driver computes, for the whole width:
//     addr_start = 0x12 + 0/12   = 0x12
//     addr_end   = 0x12 + 299/12 = 0x2A
//     bounds     = { 0x3C - 0x2A, 0x3C - 0x12 } = { 0x12, 0x2A }
//
// That pair is what actually works on this panel, so it is what the raw path
// has to produce.
void test_column_window_for_full_width(void)
{
  uint8_t bounds[2];
  column_window(0, PANEL_W - 1, bounds);
  TEST_ASSERT_EQUAL_HEX8(0x12, bounds[0]);
  TEST_ASSERT_EQUAL_HEX8(0x2A, bounds[1]);
}

// The window must move consistently with the requested column range.
//
// The addresses run inverted from the right, so a narrower window starts at a
// LARGER value:
//
//     cols   0..299 -> {0x12, 0x2A}
//     cols   0..149 -> {0x1E, 0x2A}
//     cols 100..299 -> {0x12, 0x22}
//
// The start bound depends only on the last column, the end bound only on the
// first, and the start is never above the end.
void test_column_window_tracks_the_range(void)
{
  uint8_t full[2], narrow[2], shifted[2];

  column_window(0, PANEL_W - 1, full);
  column_window(0, 149, narrow);
  column_window(100, PANEL_W - 1, shifted);

  // The start bound is the end of the window, the end bound its start, and
  // because the addresses are inverted the start is the smaller number.
  TEST_ASSERT_TRUE(full[0] <= full[1]);
  TEST_ASSERT_TRUE(narrow[0] <= narrow[1]);
  TEST_ASSERT_TRUE(shifted[0] <= shifted[1]);

  // Narrowing the window from the right moves the start bound inward.
  TEST_ASSERT_TRUE(narrow[0] > full[0]);
  // The end bound depends on the first column, which is unchanged.
  TEST_ASSERT_EQUAL_HEX8(full[1], narrow[1]);

  // Moving the window right moves the end bound inward.
  TEST_ASSERT_TRUE(shifted[1] < full[1]);
  // ...and leaves the start bound alone.
  TEST_ASSERT_EQUAL_HEX8(full[0], shifted[0]);
}

// A pixel set must be readable back from the packed buffer -- the round trip
// the blit relies on.
void test_set_and_read_back(void)
{
  static uint8_t buf[FB_BYTES];
  memset(buf, 0x00, sizeof(buf));

  auto set_pixel = [](uint8_t *b, int x, int y, bool black, int mapping) {
    if (mapping & 1) x = PANEL_W - 1 - x;
    if (mapping & 2) y = PANEL_H - 1 - y;
    int index = packed_index(x, y);
    int bit   = packed_bit(x, y);
    if (black) b[index] |= (uint8_t)(1u << bit);
    else       b[index] &= (uint8_t)~(1u << bit);
  };

  auto get_pixel = [](const uint8_t *b, int x, int y, int mapping) {
    if (mapping & 1) x = PANEL_W - 1 - x;
    if (mapping & 2) y = PANEL_H - 1 - y;
    return (b[packed_index(x, y)] >> packed_bit(x, y)) & 1;
  };

  // A pattern that touches every bit position of a block and both mappings.
  for (int y = 0; y < 8; y++) {
    for (int x = 0; x < 16; x++) {
      bool ink = ((x + y) & 1) != 0;
      set_pixel(buf, x, y, ink, 0);
    }
  }

  for (int y = 0; y < 8; y++) {
    for (int x = 0; x < 16; x++) {
      bool ink = ((x + y) & 1) != 0;
      TEST_ASSERT_EQUAL_INT(ink ? 1 : 0, get_pixel(buf, x, y, 0));
    }
  }

  // Mapping 1 mirrors X, so a write at logical x lands at native x = 299-x.
  // Reading it back must therefore use the SAME logical x -- not the
  // mirrored one, which would mirror a second time.
  memset(buf, 0x00, sizeof(buf));
  set_pixel(buf, 10, 5, true, 1);
  TEST_ASSERT_EQUAL_INT(1, get_pixel(buf, 10, 5, 1));
  TEST_ASSERT_EQUAL_INT(0, get_pixel(buf, PANEL_W - 1 - 10, 5, 1));

  // And the mirror really did move it: the native position is 299-10.
  TEST_ASSERT_EQUAL_INT(1, get_pixel(buf, PANEL_W - 1 - 10, 5, 0));
}

int main(int, char **)
{
  UNITY_BEGIN();
  RUN_TEST(test_geometry_is_one_bit_per_pixel);
  RUN_TEST(test_every_pixel_has_its_own_bit);
  RUN_TEST(test_bit_layout_matches_u8g2);
  RUN_TEST(test_column_window_for_full_width);
  RUN_TEST(test_column_window_tracks_the_range);
  RUN_TEST(test_set_and_read_back);
  return UNITY_END();
}
