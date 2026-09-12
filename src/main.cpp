// Step 5: local terminal. Output area scrolls, prompt echoes input on Enter.
// Screen 400x300 (U8G2_R1). Font: 7x14 → ~57 cols, ~17 output rows + prompt.
// Scroll: CardKB arrow keys (up/down = ~/. per Fn or 0xB5/0xB6 depending on firmware).

#include <Arduino.h>
#include <Wire.h>
#include "ST7305_U8g2.h"

#define RLCD_SCK_PIN 11
#define RLCD_MOSI_PIN 12
#define RLCD_DC_PIN 5
#define RLCD_CS_PIN 40
#define RLCD_RST_PIN 41

#define I2C_SDA 13
#define I2C_SCL 14
#define CARDKB_ADDR 0x5F

static constexpr int SCREEN_W = 400;
static constexpr int SCREEN_H = 300;
static constexpr int COL_W = 7;
static constexpr int ROW_H = 14;
static constexpr int LEFT_PAD = 6;
static constexpr int TOP_PAD = 6;
static constexpr int MAX_COLS = (SCREEN_W - 2 * LEFT_PAD) / COL_W;   // ≈ 55
static constexpr int OUTPUT_TOP = TOP_PAD + 2;
static constexpr int PROMPT_H = ROW_H + 4;
static constexpr int OUTPUT_BOTTOM = SCREEN_H - PROMPT_H - 4;
static constexpr int VISIBLE_ROWS = (OUTPUT_BOTTOM - OUTPUT_TOP) / ROW_H;

static ST7305_U8g2 lcd(RLCD_SCK_PIN, RLCD_MOSI_PIN, RLCD_DC_PIN, RLCD_CS_PIN, RLCD_RST_PIN);
static U8G2 *u8g2 = nullptr;

// Output history: rolling ring of lines, wrapped to MAX_COLS on push.
static const int MAX_HISTORY = 200;
static String history[MAX_HISTORY];
static int history_count = 0;   // total lines ever pushed
static int scroll_off = 0;      // 0 = pinned to bottom; N = N lines up from bottom

static String input_line;

static void pushLine(const String &line)
{
  // wrap to MAX_COLS
  int start = 0;
  while (start < (int)line.length()) {
    int len = min(MAX_COLS, (int)line.length() - start);
    int idx = history_count % MAX_HISTORY;
    history[idx] = line.substring(start, start + len);
    history_count++;
    start += len;
  }
  if (line.length() == 0) {
    int idx = history_count % MAX_HISTORY;
    history[idx] = "";
    history_count++;
  }
}

static void pushStr(const char *s) { pushLine(String(s)); }

static void render()
{
  u8g2->clearBuffer();
  u8g2->setDrawColor(1);
  u8g2->setFont(u8g2_font_7x14_tf);

  // output area
  int total_lines = history_count;
  int bottom_line = total_lines - 1 - scroll_off;   // index of newest visible line
  int top_line = bottom_line - VISIBLE_ROWS + 1;
  if (top_line < 0) top_line = 0;

  int y = OUTPUT_TOP + ROW_H;
  for (int ln = top_line; ln <= bottom_line; ln++) {
    if (ln < 0 || ln >= total_lines) { y += ROW_H; continue; }
    int idx = ln % MAX_HISTORY;
    u8g2->drawStr(LEFT_PAD, y, history[idx].c_str());
    y += ROW_H;
  }

  // divider
  int div_y = SCREEN_H - PROMPT_H - 2;
  u8g2->drawHLine(0, div_y, SCREEN_W);

  // scroll indicator (if not pinned to bottom)
  if (scroll_off > 0) {
    char ind[24];
    snprintf(ind, sizeof(ind), "[-%d]", scroll_off);
    int w = u8g2->getStrWidth(ind);
    u8g2->drawStr(SCREEN_W - w - LEFT_PAD, div_y - 2, ind);
  }

  // prompt
  int py = SCREEN_H - 6;
  u8g2->drawStr(LEFT_PAD, py, "> ");
  String vis = input_line;
  int max_input = MAX_COLS - 2;
  if ((int)vis.length() > max_input) vis = vis.substring(vis.length() - max_input);
  u8g2->drawStr(LEFT_PAD + 2 * COL_W, py, vis.c_str());
  if ((millis() / 500) % 2) {
    int cx = LEFT_PAD + (2 + (int)vis.length()) * COL_W;
    u8g2->drawStr(cx, py, "_");
  }

  u8g2->sendBuffer();
}

static void handle_key(uint8_t k)
{
  Serial.printf("[step5] key 0x%02X\r\n", k);

  // CardKB v1.1 arrows: 0xB4=left 0xB5=up 0xB6=down 0xB7=right
  if (k == 0xB5) {                // up = scroll older
    int max_off = max(0, history_count - VISIBLE_ROWS);
    if (scroll_off < max_off) scroll_off++;
    return;
  }
  if (k == 0xB6) {                // down = scroll newer
    if (scroll_off > 0) scroll_off--;
    return;
  }
  // ← / → intentionally not consumed here — reserved for cursor nav in step6
  if (k == 0x08 || k == 0x7F) {   // backspace
    if (input_line.length() > 0) input_line.remove(input_line.length() - 1);
    scroll_off = 0;
    return;
  }
  if (k == 0x0D || k == 0x0A) {   // enter → echo to output
    pushLine(String("> ") + input_line);
    input_line = "";
    scroll_off = 0;
    return;
  }
  if (k >= 32 && k < 127) {
    input_line += (char)k;
    scroll_off = 0;
    return;
  }
  // unknown key — log the code as a history line (helps map missing keys)
  char note[24];
  snprintf(note, sizeof(note), "[key 0x%02X]", k);
  pushStr(note);
  scroll_off = 0;
}

void setup()
{
  Serial.begin(115200);
  delay(300);
  Serial.println("[step5] boot");

  lcd.begin(0, U8G2_R1);
  u8g2 = lcd.getU8g2();

  Wire.begin(I2C_SDA, I2C_SCL);
  Wire.setClock(100000);

  pushStr("RLCD DECK - local terminal");
  pushStr("step 5 online. type + Enter.");
  pushStr("arrows up/down = scroll.");
  pushStr("(next: wifi_select, ssh)");
  pushStr("");
  render();
}

void loop()
{
  Wire.requestFrom((uint8_t)CARDKB_ADDR, (uint8_t)1);
  if (Wire.available()) {
    uint8_t k = Wire.read();
    if (k != 0) handle_key(k);
  }

  static uint32_t last = 0;
  if (millis() - last > 80) {
    last = millis();
    render();
  }
  delay(15);
}
