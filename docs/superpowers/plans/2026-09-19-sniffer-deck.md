# 802.15.4 Sniffer Deck Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Пассивный монитор эфира 802.15.4 — ESP32-C6 ловит кадры в
promiscuous-режиме и шлёт компактную ASCII-сводку по UART; ESP32-S3
(RLCD-дек) парсит её и рисует дашборд эфира.

**Architecture:** Две прошивки. C6 = отдельный PlatformIO-проект
(`c6-sniffer/`, `framework=espidf`), RX-only. S3 = приложение `app-sniffer`
в архитектуре `deck_core` (сиб-репозиторий, `symlink://` + `REGISTER_APP`).
Чистая логика S3 (парсер строк, модель данных) вынесена в Arduino-независимые
файлы и покрыта host-юнит-тестами (`pio test -e native`); железо и рендер
проверяются на устройстве с подтверждением пользователя.

**Tech Stack:** ESP-IDF (esp_ieee802154, C6), Arduino + U8g2 + deck_core (S3),
PlatformIO, Unity (native unit tests).

**Spec:** `docs/superpowers/specs/2026-09-19-sniffer-deck-design.md`

## Global Constraints

- **Границы (жёстко):** только пассивный RX. НЕ реализовывать TX/инъекцию,
  deauth, глушение, спуфинг, подбор ключей, любые атаки. Из референс-кода C6
  переносить ТОЛЬКО приёмную часть.
- **Провод:** S3 GP43(TX)→C6 RX, S3 GP44(RX)←C6 TX, GND↔GND. На S3 НЕ трогать
  GP18 (KEY), GP19/20 (USB), GP0 (BOOT), GP1/GP2 (I²C скролл-колеса). На C6 НЕ
  использовать strapping 8/9/15 и USB-JTAG 12/13 для UART.
  (Изначально было GP17/GP1 — но GP1 занят I²C1-SDA колеса, и `Serial1.begin()`
  пере-муксил GP1 на UART1-RX, убивая шину колеса до конца загрузки.)
- **UART:** 115200 8N1, ASCII, разделитель `,`, конец строки `\n`.
- **Контракт строк:** `F,<ch>,<type>,<src>,<dst>,<rssi>,<lqi>` (кадр);
  `S,<total>,<uniq>,<ch>` (сводка ~1Гц); `#<text>` (статус C6). `type` ∈
  {DATA,ACK,CMD,BEACON,MAC,UNK}. `src`/`dst` = `0xXXXX` или `?`.
- **S3-приложение:** использует ТОЛЬКО публичный `deck::` API из
  `deck_core.h`; свой NVS namespace `"sniffer"`; НЕ включать
  `deck_core_internal.h`.
- **Сборка S3:** из репо `decker`, `lib_archive = no` обязан остаться.
- **Рендер RLCD:** не чаще 2–4 Гц, только по изменению.
- Пользователь общается по-русски; код/команды — англ. Коммиты заканчивать:
  `Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>`.

---

## File Structure

**S3 `app-sniffer` (сиб-репозиторий `../app-sniffer/`):**
- `library.json` — метаданные библиотеки (`depends: deck_core`).
- `platformio.ini` — только `[env:native]` для host-юнит-тестов (прошивка
  его игнорирует, читает `library.json`).
- `src/sniffer_parser.h` / `sniffer_parser.cpp` — **чистый** парсер одной
  UART-строки → `ParseResult`. Без Arduino/deck. Тестируется на хосте.
- `src/sniffer_model.h` / `sniffer_model.cpp` — **чистая** модель: таблица
  устройств, кольцевой лог, счётчики, fps. Без Arduino/deck. Тестируется.
- `src/app_sniffer.cpp` — склейка: `REGISTER_APP`, `Serial1`, аккумулятор
  строк, диспетч экранов, рендер через `deck::` API. Только на железе.
- `test/test_parser/test_parser.cpp` — Unity-тесты парсера.
- `test/test_model/test_model.cpp` — Unity-тесты модели.

**C6 `c6-sniffer/` (подкаталог `decker`):**
- `platformio.ini` — `[env:c6]`, `board=esp32-c6-devkitc-1`,
  `framework=espidf`.
- `sdkconfig.defaults` — включить 802.15.4.
- `src/main.c` — `app_main`, UART init, promiscuous RX, форматтер строк,
  1Гц-таймер сводки, BOOT channel-hop.
- `CMakeLists.txt` + `src/CMakeLists.txt` — стандартные IDF.

**Модификации:**
- `decker/platformio.ini` — добавить `symlink://../app-sniffer` в `lib_deps`.

---

## Task 1: `app-sniffer` scaffold + native test harness

Создаёт репозиторий приложения и доказывает, что host-тесты запускаются
(до написания реальной логики). Даёт инфраструктуру для TDD в Task 2–3.

**Files:**
- Create: `../app-sniffer/library.json`
- Create: `../app-sniffer/platformio.ini`
- Create: `../app-sniffer/src/sniffer_parser.h`
- Create: `../app-sniffer/src/sniffer_parser.cpp`
- Create: `../app-sniffer/test/test_parser/test_parser.cpp`

**Interfaces:**
- Produces: заголовок `sniffer_parser.h` с типами `sniffer::LineKind`,
  `FrameMsg`, `SummaryMsg`, `ParseResult` и функцией
  `ParseResult sniffer::parse_line(const char *line)` (реализация — Task 2).

- [ ] **Step 1: Создать репозиторий и library.json**

```bash
mkdir -p ../app-sniffer/src ../app-sniffer/test/test_parser
cd ../app-sniffer && git init -q && cd -
```

`../app-sniffer/library.json`:
```json
{
  "name": "app-sniffer",
  "version": "0.1.0",
  "description": "802.15.4 sniffer dashboard app for the deck",
  "dependencies": { "deck_core": "*" }
}
```

- [ ] **Step 2: Написать platformio.ini с native-окружением**

`../app-sniffer/platformio.ini` (компилируем ТОЛЬКО чистые файлы, без
`app_sniffer.cpp`, который тянет Arduino):
```ini
[env:native]
platform = native
test_framework = unity
build_src_filter = +<sniffer_parser.cpp> +<sniffer_model.cpp>
build_flags = -std=c++17
```

- [ ] **Step 3: Написать заголовок парсера (интерфейс, без реализации)**

`../app-sniffer/src/sniffer_parser.h`:
```cpp
#pragma once
#include <cstdint>

namespace sniffer {

enum class LineKind { Frame, Summary, Status, Invalid };

struct FrameMsg {
  uint8_t  ch = 0;
  char     type[8] = {0};   // "DATA","ACK",... NUL-terminated
  uint16_t src = 0;         bool src_known = false;
  uint16_t dst = 0;         bool dst_known = false;
  int16_t  rssi = 0;
  uint8_t  lqi = 0;
};

struct SummaryMsg {
  uint32_t total_frames = 0;
  uint16_t unique_devices = 0;
  uint8_t  channel = 0;
};

struct ParseResult {
  LineKind   kind = LineKind::Invalid;
  FrameMsg   frame;      // valid when kind == Frame
  SummaryMsg summary;    // valid when kind == Summary
};

// Parse ONE complete line (без завершающего \n). Robust: любая
// некорректная строка -> kind == Invalid, без падений/UB.
ParseResult parse_line(const char *line);

}  // namespace sniffer
```

- [ ] **Step 4: Написать один тривиальный тест (проверка харнесса)**

`../app-sniffer/test/test_parser/test_parser.cpp`:
```cpp
#include <unity.h>
#include "sniffer_parser.h"
using namespace sniffer;

void setUp() {}
void tearDown() {}

void test_empty_line_is_invalid() {
  ParseResult r = parse_line("");
  TEST_ASSERT_TRUE(r.kind == LineKind::Invalid);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_empty_line_is_invalid);
  return UNITY_END();
}
```

- [ ] **Step 5: Заглушка реализации, чтобы линковалось**

`../app-sniffer/src/sniffer_parser.cpp`:
```cpp
#include "sniffer_parser.h"

namespace sniffer {

ParseResult parse_line(const char *line) {
  ParseResult r;
  r.kind = LineKind::Invalid;
  (void)line;
  return r;
}

}  // namespace sniffer
```

Также создать пустой `../app-sniffer/src/sniffer_model.cpp` с одной строкой
`// filled in Task 3`, чтобы `build_src_filter` не ругался на отсутствие
файла:
```cpp
// sniffer_model.cpp — implemented in Task 3
```

- [ ] **Step 6: Запустить тест — должен пройти**

Run: `cd ../app-sniffer && pio test -e native`
Expected: `test_empty_line_is_invalid` PASS. Харнесс работает.

- [ ] **Step 7: Commit**

```bash
cd ../app-sniffer && git add -A && git commit -m "chore(sniffer): app scaffold + native test harness

Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>" && cd -
```

---

## Task 2: UART line parser (TDD, host)

Реализует `parse_line` полностью: F/S/#/invalid, устойчивость к мусору.

**Files:**
- Modify: `../app-sniffer/src/sniffer_parser.cpp`
- Modify: `../app-sniffer/test/test_parser/test_parser.cpp`

**Interfaces:**
- Consumes: типы из `sniffer_parser.h` (Task 1).
- Produces: рабочая `parse_line` для Task 4 (склейка) и Task 3 (модель
  потребляет `FrameMsg`/`SummaryMsg`).

- [ ] **Step 1: Написать падающие тесты**

Заменить тело `test_parser.cpp` на полный набор (оставив `setUp/tearDown`):
```cpp
#include <unity.h>
#include <cstring>
#include "sniffer_parser.h"
using namespace sniffer;

void setUp() {}
void tearDown() {}

void test_empty_line_is_invalid() {
  TEST_ASSERT_TRUE(parse_line("").kind == LineKind::Invalid);
}

void test_frame_basic() {
  ParseResult r = parse_line("F,15,DATA,0x1a2b,0x0000,-72,240");
  TEST_ASSERT_TRUE(r.kind == LineKind::Frame);
  TEST_ASSERT_EQUAL_UINT8(15, r.frame.ch);
  TEST_ASSERT_EQUAL_STRING("DATA", r.frame.type);
  TEST_ASSERT_TRUE(r.frame.src_known);
  TEST_ASSERT_EQUAL_HEX16(0x1a2b, r.frame.src);
  TEST_ASSERT_TRUE(r.frame.dst_known);
  TEST_ASSERT_EQUAL_HEX16(0x0000, r.frame.dst);
  TEST_ASSERT_EQUAL_INT16(-72, r.frame.rssi);
  TEST_ASSERT_EQUAL_UINT8(240, r.frame.lqi);
}

void test_frame_unknown_addr() {
  ParseResult r = parse_line("F,26,BEACON,?,?,-40,180");
  TEST_ASSERT_TRUE(r.kind == LineKind::Frame);
  TEST_ASSERT_EQUAL_UINT8(26, r.frame.ch);
  TEST_ASSERT_EQUAL_STRING("BEACON", r.frame.type);
  TEST_ASSERT_FALSE(r.frame.src_known);
  TEST_ASSERT_FALSE(r.frame.dst_known);
}

void test_frame_wrong_field_count_invalid() {
  TEST_ASSERT_TRUE(parse_line("F,15,DATA,0x1a2b").kind == LineKind::Invalid);
  TEST_ASSERT_TRUE(parse_line("F,15,DATA,0x1a2b,0x0000,-72,240,extra").kind
                   == LineKind::Invalid);
}

void test_frame_bad_channel_invalid() {
  // канал вне 11..26
  TEST_ASSERT_TRUE(parse_line("F,99,DATA,0x0001,0x0000,-72,240").kind
                   == LineKind::Invalid);
}

void test_summary_basic() {
  ParseResult r = parse_line("S,1920,7,15");
  TEST_ASSERT_TRUE(r.kind == LineKind::Summary);
  TEST_ASSERT_EQUAL_UINT32(1920, r.summary.total_frames);
  TEST_ASSERT_EQUAL_UINT16(7, r.summary.unique_devices);
  TEST_ASSERT_EQUAL_UINT8(15, r.summary.channel);
}

void test_summary_wrong_field_count_invalid() {
  TEST_ASSERT_TRUE(parse_line("S,1920,7").kind == LineKind::Invalid);
}

void test_status_line() {
  TEST_ASSERT_TRUE(parse_line("# channel hop -> 20").kind
                   == LineKind::Status);
}

void test_garbage_is_invalid() {
  TEST_ASSERT_TRUE(parse_line("Xzzz,,,,").kind == LineKind::Invalid);
  TEST_ASSERT_TRUE(parse_line(",,,,").kind == LineKind::Invalid);
}

void test_overlong_line_invalid() {
  char big[300];
  memset(big, 'F', sizeof(big));
  big[sizeof(big) - 1] = 0;
  TEST_ASSERT_TRUE(parse_line(big).kind == LineKind::Invalid);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_empty_line_is_invalid);
  RUN_TEST(test_frame_basic);
  RUN_TEST(test_frame_unknown_addr);
  RUN_TEST(test_frame_wrong_field_count_invalid);
  RUN_TEST(test_frame_bad_channel_invalid);
  RUN_TEST(test_summary_basic);
  RUN_TEST(test_summary_wrong_field_count_invalid);
  RUN_TEST(test_status_line);
  RUN_TEST(test_garbage_is_invalid);
  RUN_TEST(test_overlong_line_invalid);
  return UNITY_END();
}
```

- [ ] **Step 2: Запустить — тесты должны падать**

Run: `cd ../app-sniffer && pio test -e native`
Expected: FAIL (заглушка возвращает Invalid для всего; frame/summary-тесты
падают).

- [ ] **Step 3: Реализовать parse_line**

Заменить `../app-sniffer/src/sniffer_parser.cpp`:
```cpp
#include "sniffer_parser.h"
#include <cstdlib>
#include <cstring>

namespace sniffer {

namespace {

constexpr int MAX_LINE = 128;
constexpr int MAX_FIELDS = 8;

// Скопировать line в buf и разбить по ',' на поля. Возвращает число полей,
// или -1 если строка длиннее MAX_LINE (защита от мусора/переполнения).
int split(const char *line, char *buf, char **fields) {
  size_t n = strlen(line);
  if (n == 0 || n >= (size_t)MAX_LINE) return -1;
  memcpy(buf, line, n + 1);
  int count = 0;
  fields[count++] = buf;
  for (char *p = buf; *p; ++p) {
    if (*p == ',') {
      *p = 0;
      if (count >= MAX_FIELDS) return -1;
      fields[count++] = p + 1;
    }
  }
  return count;
}

// Строгий парс десятичного int в диапазоне. false при мусоре/выходе.
bool to_int(const char *s, long lo, long hi, long *out) {
  if (!s || !*s) return false;
  char *end = nullptr;
  long v = strtol(s, &end, 10);
  if (end == s || *end != 0) return false;
  if (v < lo || v > hi) return false;
  *out = v;
  return true;
}

// Адрес: "?" -> known=false; "0xXXXX" -> разобрать. false при мусоре.
bool to_addr(const char *s, uint16_t *out, bool *known) {
  if (!s || !*s) return false;
  if (strcmp(s, "?") == 0) { *known = false; *out = 0; return true; }
  char *end = nullptr;
  long v = strtol(s, &end, 16);   // принимает 0x-префикс
  if (end == s || *end != 0 || v < 0 || v > 0xFFFF) return false;
  *known = true; *out = (uint16_t)v; return true;
}

}  // namespace

ParseResult parse_line(const char *line) {
  ParseResult r;
  r.kind = LineKind::Invalid;
  if (!line) return r;
  if (line[0] == '#') { r.kind = LineKind::Status; return r; }

  char buf[MAX_LINE];
  char *f[MAX_FIELDS];
  int n = split(line, buf, f);
  if (n < 1) return r;

  if (strcmp(f[0], "F") == 0 && n == 7) {
    long ch, rssi, lqi;
    FrameMsg m;
    if (!to_int(f[1], 11, 26, &ch)) return r;
    if (f[2][0] == 0 || strlen(f[2]) >= sizeof(m.type)) return r;
    if (!to_addr(f[3], &m.src, &m.src_known)) return r;
    if (!to_addr(f[4], &m.dst, &m.dst_known)) return r;
    if (!to_int(f[5], -128, 20, &rssi)) return r;
    if (!to_int(f[6], 0, 255, &lqi)) return r;
    m.ch = (uint8_t)ch;
    strncpy(m.type, f[2], sizeof(m.type) - 1);
    m.rssi = (int16_t)rssi;
    m.lqi = (uint8_t)lqi;
    r.kind = LineKind::Frame;
    r.frame = m;
    return r;
  }

  if (strcmp(f[0], "S") == 0 && n == 4) {
    long total, uniq, ch;
    if (!to_int(f[1], 0, 4000000000L, &total)) return r;
    if (!to_int(f[2], 0, 65535, &uniq)) return r;
    if (!to_int(f[3], 11, 26, &ch)) return r;
    r.kind = LineKind::Summary;
    r.summary.total_frames = (uint32_t)total;
    r.summary.unique_devices = (uint16_t)uniq;
    r.summary.channel = (uint8_t)ch;
    return r;
  }

  return r;  // Invalid
}

}  // namespace sniffer
```

- [ ] **Step 4: Запустить — все тесты зелёные**

Run: `cd ../app-sniffer && pio test -e native`
Expected: 10 тестов PASS.

- [ ] **Step 5: Commit**

```bash
cd ../app-sniffer && git add -A && git commit -m "feat(sniffer): robust UART line parser (F/S/#), host-tested

Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>" && cd -
```

---

## Task 3: Data model (TDD, host)

Таблица устройств, кольцевой лог, счётчики, fps.

**Files:**
- Modify: `../app-sniffer/src/sniffer_model.cpp`
- Create: `../app-sniffer/src/sniffer_model.h`
- Create: `../app-sniffer/test/test_model/test_model.cpp`

**Interfaces:**
- Consumes: `FrameMsg`, `SummaryMsg` из `sniffer_parser.h`.
- Produces: класс `sniffer::Model` для Task 4/8/9/10 — методы:
  `reset()`, `on_frame(const FrameMsg&, uint32_t now_ms)`,
  `on_summary(const SummaryMsg&)`, `tick(uint32_t now_ms)`,
  `total_frames() -> uint32_t`, `unique_devices() -> uint16_t`,
  `channel() -> uint8_t`, `fps() -> float`,
  `device_count() -> int`, `device(int) -> const Device&`,
  `log_count() -> int`, `log_at(int) -> const LogEntry&`.
  Константы `MAX_DEVICES=64`, `LOG_CAP=200`.

- [ ] **Step 1: Написать заголовок модели**

`../app-sniffer/src/sniffer_model.h`:
```cpp
#pragma once
#include <cstdint>
#include "sniffer_parser.h"

namespace sniffer {

constexpr int MAX_DEVICES = 64;
constexpr int LOG_CAP = 200;

struct Device {
  uint16_t addr = 0;
  uint32_t frames = 0;
  int16_t  last_rssi = 0;
  uint8_t  last_ch = 0;
  uint32_t last_seen_ms = 0;
  bool     used = false;
};

struct LogEntry {
  uint8_t  ch = 0;
  char     type[8] = {0};
  uint16_t src = 0;  bool src_known = false;
  uint16_t dst = 0;  bool dst_known = false;
  int16_t  rssi = 0;
};

class Model {
 public:
  void reset();
  void on_frame(const FrameMsg &f, uint32_t now_ms);
  void on_summary(const SummaryMsg &s);
  void tick(uint32_t now_ms);   // вызывать ~1Гц: фиксирует fps за секунду

  uint32_t total_frames() const;   // summary если был, иначе локальный счёт
  uint16_t unique_devices() const; // summary если был, иначе device_count
  uint8_t  channel() const;
  float    fps() const;

  int device_count() const;
  const Device &device(int i) const;   // i in [0, device_count)

  int log_count() const;               // min(seen, LOG_CAP)
  const LogEntry &log_at(int i) const; // 0 = самый старый ... новейший в конце

 private:
  Device   devices_[MAX_DEVICES];
  int      device_count_ = 0;

  LogEntry log_[LOG_CAP];
  int      log_head_ = 0;   // индекс следующей записи
  int      log_size_ = 0;

  uint32_t local_frames_ = 0;
  bool     has_summary_ = false;
  uint32_t summary_total_ = 0;
  uint16_t summary_uniq_ = 0;
  uint8_t  channel_ = 0;

  uint32_t fps_window_start_ = 0;
  uint32_t fps_window_count_ = 0;
  float    fps_last_ = 0.0f;

  Device *find_or_add(uint16_t addr, uint32_t now_ms);
};

}  // namespace sniffer
```

- [ ] **Step 2: Написать падающие тесты**

`../app-sniffer/test/test_model/test_model.cpp`:
```cpp
#include <unity.h>
#include "sniffer_model.h"
using namespace sniffer;

void setUp() {}
void tearDown() {}

static FrameMsg mk(uint16_t src, int16_t rssi, uint8_t ch) {
  FrameMsg f;
  f.ch = ch; f.src = src; f.src_known = true;
  f.dst = 0; f.dst_known = true; f.rssi = rssi; f.lqi = 200;
  f.type[0] = 'D'; f.type[1] = 'A'; f.type[2] = 'T'; f.type[3] = 'A';
  return f;
}

void test_first_frame_adds_device() {
  Model m; m.reset();
  m.on_frame(mk(0x1111, -60, 15), 1000);
  TEST_ASSERT_EQUAL_INT(1, m.device_count());
  TEST_ASSERT_EQUAL_HEX16(0x1111, m.device(0).addr);
  TEST_ASSERT_EQUAL_UINT32(1, m.device(0).frames);
  TEST_ASSERT_EQUAL_INT16(-60, m.device(0).last_rssi);
}

void test_repeat_src_increments_not_duplicates() {
  Model m; m.reset();
  m.on_frame(mk(0x1111, -60, 15), 1000);
  m.on_frame(mk(0x1111, -55, 15), 1100);
  TEST_ASSERT_EQUAL_INT(1, m.device_count());
  TEST_ASSERT_EQUAL_UINT32(2, m.device(0).frames);
  TEST_ASSERT_EQUAL_INT16(-55, m.device(0).last_rssi);  // обновился
}

void test_unknown_src_not_added_as_device() {
  Model m; m.reset();
  FrameMsg f = mk(0, -60, 15); f.src_known = false;
  m.on_frame(f, 1000);
  TEST_ASSERT_EQUAL_INT(0, m.device_count());
  TEST_ASSERT_EQUAL_INT(1, m.log_count());  // но в лог попал
}

void test_log_is_ring_buffer() {
  Model m; m.reset();
  for (int i = 0; i < LOG_CAP + 10; ++i)
    m.on_frame(mk((uint16_t)(0x2000 + i), -50, 15), 1000 + i);
  TEST_ASSERT_EQUAL_INT(LOG_CAP, m.log_count());
  // новейшая запись = последний src
  TEST_ASSERT_EQUAL_HEX16((uint16_t)(0x2000 + LOG_CAP + 9),
                          m.log_at(m.log_count() - 1).src);
  // старейшая сохранившаяся = запись под индексом 10
  TEST_ASSERT_EQUAL_HEX16((uint16_t)(0x2000 + 10), m.log_at(0).src);
}

void test_local_counters_without_summary() {
  Model m; m.reset();
  m.on_frame(mk(0x1111, -60, 15), 1000);
  m.on_frame(mk(0x2222, -60, 15), 1000);
  TEST_ASSERT_EQUAL_UINT32(2, m.total_frames());
  TEST_ASSERT_EQUAL_UINT16(2, m.unique_devices());
}

void test_summary_overrides_counters() {
  Model m; m.reset();
  m.on_frame(mk(0x1111, -60, 15), 1000);
  SummaryMsg s; s.total_frames = 1920; s.unique_devices = 7; s.channel = 20;
  m.on_summary(s);
  TEST_ASSERT_EQUAL_UINT32(1920, m.total_frames());
  TEST_ASSERT_EQUAL_UINT16(7, m.unique_devices());
  TEST_ASSERT_EQUAL_UINT8(20, m.channel());
}

void test_fps_over_one_second() {
  Model m; m.reset();
  m.tick(0);                       // старт окна @0
  for (int i = 0; i < 5; ++i) m.on_frame(mk(0x1111, -60, 15), 100 + i);
  m.tick(1000);                    // закрыть окно [0,1000): 5 кадров
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 5.0f, m.fps());
}

void test_reset_clears_all() {
  Model m; m.reset();
  m.on_frame(mk(0x1111, -60, 15), 1000);
  m.reset();
  TEST_ASSERT_EQUAL_INT(0, m.device_count());
  TEST_ASSERT_EQUAL_INT(0, m.log_count());
  TEST_ASSERT_EQUAL_UINT32(0, m.total_frames());
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_first_frame_adds_device);
  RUN_TEST(test_repeat_src_increments_not_duplicates);
  RUN_TEST(test_unknown_src_not_added_as_device);
  RUN_TEST(test_log_is_ring_buffer);
  RUN_TEST(test_local_counters_without_summary);
  RUN_TEST(test_summary_overrides_counters);
  RUN_TEST(test_fps_over_one_second);
  RUN_TEST(test_reset_clears_all);
  return UNITY_END();
}
```

- [ ] **Step 3: Запустить — падает (нет реализации)**

Run: `cd ../app-sniffer && pio test -e native -f test_model`
Expected: FAIL (линковка/ассерты).

- [ ] **Step 4: Реализовать модель**

Заменить `../app-sniffer/src/sniffer_model.cpp`:
```cpp
#include "sniffer_model.h"
#include <cstring>

namespace sniffer {

void Model::reset() { *this = Model(); }

Device *Model::find_or_add(uint16_t addr, uint32_t now_ms) {
  for (int i = 0; i < device_count_; ++i)
    if (devices_[i].used && devices_[i].addr == addr) return &devices_[i];
  if (device_count_ < MAX_DEVICES) {
    Device &d = devices_[device_count_++];
    d = Device(); d.used = true; d.addr = addr; d.last_seen_ms = now_ms;
    return &d;
  }
  // Таблица полна: вытеснить самый старый по last_seen_ms.
  int oldest = 0;
  for (int i = 1; i < device_count_; ++i)
    if (devices_[i].last_seen_ms < devices_[oldest].last_seen_ms) oldest = i;
  Device &d = devices_[oldest];
  d = Device(); d.used = true; d.addr = addr; d.last_seen_ms = now_ms;
  return &d;
}

void Model::on_frame(const FrameMsg &f, uint32_t now_ms) {
  local_frames_++;
  fps_window_count_++;
  channel_ = f.ch;

  // лог (кольцевой)
  LogEntry &e = log_[log_head_];
  e = LogEntry();
  e.ch = f.ch; e.src = f.src; e.src_known = f.src_known;
  e.dst = f.dst; e.dst_known = f.dst_known; e.rssi = f.rssi;
  strncpy(e.type, f.type, sizeof(e.type) - 1);
  log_head_ = (log_head_ + 1) % LOG_CAP;
  if (log_size_ < LOG_CAP) log_size_++;

  // устройство (только по известному src)
  if (f.src_known) {
    Device *d = find_or_add(f.src, now_ms);
    d->frames++;
    d->last_rssi = f.rssi;
    d->last_ch = f.ch;
    d->last_seen_ms = now_ms;
  }
}

void Model::on_summary(const SummaryMsg &s) {
  has_summary_ = true;
  summary_total_ = s.total_frames;
  summary_uniq_ = s.unique_devices;
  channel_ = s.channel;
}

void Model::tick(uint32_t now_ms) {
  if (now_ms > fps_window_start_) {
    float secs = (now_ms - fps_window_start_) / 1000.0f;
    if (secs > 0) fps_last_ = fps_window_count_ / secs;
  }
  fps_window_start_ = now_ms;
  fps_window_count_ = 0;
}

uint32_t Model::total_frames() const {
  return has_summary_ ? summary_total_ : local_frames_;
}
uint16_t Model::unique_devices() const {
  return has_summary_ ? summary_uniq_ : (uint16_t)device_count_;
}
uint8_t Model::channel() const { return channel_; }
float Model::fps() const { return fps_last_; }

int Model::device_count() const { return device_count_; }
const Device &Model::device(int i) const { return devices_[i]; }

int Model::log_count() const { return log_size_; }
const LogEntry &Model::log_at(int i) const {
  int start = (log_size_ == LOG_CAP) ? log_head_ : 0;
  return log_[(start + i) % LOG_CAP];
}

}  // namespace sniffer
```

- [ ] **Step 5: Запустить — зелено**

Run: `cd ../app-sniffer && pio test -e native`
Expected: все тесты парсера И модели PASS.

- [ ] **Step 6: Commit**

```bash
cd ../app-sniffer && git add -A && git commit -m "feat(sniffer): in-memory model (devices, ring log, fps), host-tested

Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>" && cd -
```

---

## Task 4: `app_sniffer.cpp` glue + register in firmware (hardware)

Собирает приложение в прошивку: Serial1, аккумулятор строк, диспетч экранов
(скелет), минимальный рендер «raw последних строк». Проверка — появляется в
лаунчере и грузится.

**Files:**
- Create: `../app-sniffer/src/app_sniffer.cpp`
- Modify: `decker/platformio.ini` (добавить symlink)

**Interfaces:**
- Consumes: `sniffer::parse_line` (Task 2), `sniffer::Model` (Task 3),
  публичный `deck::` API (`deck_core.h`).
- Produces: зарегистрированное приложение `App sniffer_app` (order 40) с
  `enter/handle_key/render`; экранный enum `Screen{Overview,Devices,Live,
  Status}` и статик `Model g_model` — их дополняют Task 8–11.

- [ ] **Step 1: Написать склейку с минимальным рендером**

`../app-sniffer/src/app_sniffer.cpp`:
```cpp
#include <deck_core.h>
#include <Arduino.h>
#include "sniffer_parser.h"
#include "sniffer_model.h"

using namespace sniffer;

static const int PIN_RX = 44;   // S3 GP44 (U0RXD) <- C6 TX
static const int PIN_TX = 43;   // S3 GP43 (U0TXD) -> C6 RX

enum class Screen { Overview, Devices, Live, Status };

static Model    g_model;
static Screen   g_screen = Screen::Overview;
static bool     g_paused = false;
static char     g_line[160];
static int      g_len = 0;
static uint32_t g_last_render = 0;
static uint32_t g_last_rx_ms  = 0;
static bool     g_dirty = true;

// последние статус-строки '#'
static char     g_status[6][40];
static int      g_status_head = 0, g_status_size = 0;
static bool     g_serial_started = false;

static void push_status(const char *s) {
  strncpy(g_status[g_status_head], s, 39);
  g_status[g_status_head][39] = 0;
  g_status_head = (g_status_head + 1) % 6;
  if (g_status_size < 6) g_status_size++;
}

static void handle_line(const char *line) {
  g_last_rx_ms = millis();
  ParseResult r = parse_line(line);
  switch (r.kind) {
    case LineKind::Frame:   g_model.on_frame(r.frame, millis());
                            if (!g_paused) g_dirty = true; break;
    case LineKind::Summary: g_model.on_summary(r.summary); g_dirty = true;
                            break;
    case LineKind::Status:  push_status(line); g_dirty = true; break;
    case LineKind::Invalid: default: break;   // мусор молча игнор
  }
}

static void pump_serial() {
  while (Serial1.available()) {
    char c = (char)Serial1.read();
    if (c == '\n' || c == '\r') {
      if (g_len > 0) { g_line[g_len] = 0; handle_line(g_line); g_len = 0; }
    } else if (g_len < (int)sizeof(g_line) - 1) {
      g_line[g_len++] = c;
    } else {
      g_len = 0;   // переполнение -> дропнуть строку
    }
  }
}

static void sniffer_enter() {
  if (!g_serial_started) {
    Serial1.begin(115200, SERIAL_8N1, PIN_RX, PIN_TX);
    g_serial_started = true;
  }
  g_screen = Screen::Overview;
  g_dirty = true;
}

static bool sniffer_key(uint8_t k) {
  if (k == deck::K_ESC) return false;   // выход в лаунчер
  switch (k) {
    case '1': g_screen = Screen::Overview; break;
    case '2': g_screen = Screen::Devices;  break;
    case '3': g_screen = Screen::Live;     break;
    case '4': g_screen = Screen::Status;   break;
    case ' ': g_paused = !g_paused;        break;
    case 'r': g_model.reset(); g_status_size = 0; g_status_head = 0; break;
    default: break;
  }
  g_dirty = true;
  return true;
}

// Task 8–11 заменят это на реальные экраны.
static void render_placeholder() {
  deck::draw_status_bar();
  int y = deck::STATUS_H + deck::ROW_H;
  deck::u8g2->drawStr(deck::LEFT_PAD, y, "Sniffer: waiting for UART");
  y += deck::ROW_H;
  char buf[48];
  snprintf(buf, sizeof(buf), "frames=%lu dev=%u ch=%u",
           (unsigned long)g_model.total_frames(),
           (unsigned)g_model.unique_devices(),
           (unsigned)g_model.channel());
  deck::u8g2->drawStr(deck::LEFT_PAD, y, buf);
}

static void sniffer_render() {
  pump_serial();                       // читаем UART каждый кадр
  g_model.tick(millis());              // окно fps
  uint32_t now = millis();
  if (!g_dirty && (now - g_last_render) < 250) return;  // <=4 Гц
  g_last_render = now;
  g_dirty = false;

  deck::u8g2->clearBuffer();
  switch (g_screen) {
    default: render_placeholder(); break;   // Task 8–11: per-screen render
  }
  deck::u8g2->sendBuffer();
}

App sniffer_app = { "Sniffer", "802.15.4 air monitor", 0x0000, 40,
                    sniffer_enter, sniffer_key, sniffer_render };
REGISTER_APP(sniffer_app);
```

- [ ] **Step 2: Подключить приложение в прошивку**

В `decker/platformio.ini`, в блок `lib_deps` (после
`symlink://../app-audio-stt`), добавить строку:
```ini
    symlink://../app-sniffer
```

- [ ] **Step 3: Собрать прошивку**

Run: `cd /Users/kliuchnikovv/go/src/github.com/kliuchnikovv/decker && pio run`
Expected: сборка проходит без ошибок; в логе линковки нет варнингов про
отброшенный регистратор.

- [ ] **Step 4: Определить порт S3 и залить**

Run: `pio device list` — найти порт S3 (VID `303A:1001`, сейчас
`/dev/cu.usbmodem2101`; номер может смениться).
Run: `pio run -t upload --upload-port /dev/cu.usbmodemNNN`
Expected: заливка успешна.

- [ ] **Step 5: Проверка на устройстве (подтверждает пользователь)**

Спросить пользователя: в лаунчере появился пункт **Sniffer**? Внутри —
экран «Sniffer: waiting for UART» + строка счётчиков? Клавиши 1–4 не роняют?
Esc возвращает в лаунчер?
Если нет — диагностика по serial (`pio device monitor`), проверить
`lib_archive = no` (§ gotchas apps-architecture).

- [ ] **Step 6: Commit (оба репо)**

```bash
cd ../app-sniffer && git add -A && git commit -m "feat(sniffer): app glue — Serial1, line pump, screen dispatch, stub render

Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>" && cd -
cd /Users/kliuchnikovv/go/src/github.com/kliuchnikovv/decker && git add platformio.ini && git commit -m "build: register app-sniffer

Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>"
```

---

## Task 5: C6 project skeleton + toolchain spike (hardware)

Создаёт C6-проект и снимает главный риск §8: собирается ли под C6 с
компонентом `ieee802154` в PlatformIO. Минимальный `app_main` включает
радио и печатает `# sniffer started` в UART.

**Files:**
- Create: `c6-sniffer/platformio.ini`
- Create: `c6-sniffer/sdkconfig.defaults`
- Create: `c6-sniffer/CMakeLists.txt`
- Create: `c6-sniffer/src/CMakeLists.txt`
- Create: `c6-sniffer/src/main.c`

**Interfaces:**
- Produces: рабочий C6-бинарь, инициализирующий UART (TX=GPIO5, RX=GPIO4 —
  подтвердить по silk платы) и `esp_ieee802154`, печатающий `#`-строку.

- [ ] **Step 1: platformio.ini для C6**

`c6-sniffer/platformio.ini`:
```ini
[env:c6]
platform = espressif32
board = esp32-c6-devkitc-1
framework = espidf
monitor_speed = 115200
```

- [ ] **Step 2: sdkconfig.defaults — включить 802.15.4**

`c6-sniffer/sdkconfig.defaults`:
```
CONFIG_IEEE802154_ENABLED=y
CONFIG_ESP_CONSOLE_UART_DEFAULT=y
```

- [ ] **Step 3: CMake-файлы IDF**

`c6-sniffer/CMakeLists.txt`:
```cmake
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(c6_sniffer)
```
`c6-sniffer/src/CMakeLists.txt`:
```cmake
idf_component_register(SRCS "main.c" INCLUDE_DIRS ".")
```
> Примечание: PlatformIO+espidf ожидает исходники в `src/`; при первой
> сборке PlatformIO сам сгенерирует недостающую обвязку, но эти файлы
> задают компонент явно.

- [ ] **Step 4: Минимальный main.c (UART + радио + boot-строка)**

`c6-sniffer/src/main.c`:
```c
#include <stdio.h>
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_ieee802154.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define UART_PORT   UART_NUM_1
#define UART_TX_PIN 5     // -> S3 GP44 (RX)
#define UART_RX_PIN 4     // <- S3 GP43 (TX)
#define SNIFF_CHANNEL 15

static void uart_init(void) {
  uart_config_t cfg = {
      .baud_rate = 115200,
      .data_bits = UART_DATA_8_BITS,
      .parity = UART_PARITY_DISABLE,
      .stop_bits = UART_STOP_BITS_1,
      .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
      .source_clk = UART_SCLK_DEFAULT,
  };
  uart_driver_install(UART_PORT, 256, 0, 0, NULL, 0);
  uart_param_config(UART_PORT, &cfg);
  uart_set_pin(UART_PORT, UART_TX_PIN, UART_RX_PIN,
               UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
}

static void uart_line(const char *s) {
  uart_write_bytes(UART_PORT, s, strlen(s));
}

void app_main(void) {
  uart_init();
  esp_ieee802154_enable();
  esp_ieee802154_set_channel(SNIFF_CHANNEL);
  esp_ieee802154_set_promiscuous(true);
  esp_ieee802154_set_rx_when_idle(true);
  esp_ieee802154_receive();
  uart_line("# sniffer started\n");
  while (1) { vTaskDelay(pdMS_TO_TICKS(1000)); }
}
```
> `#include <string.h>` добавить в начало (для `strlen`).

- [ ] **Step 5: Собрать под C6 — снятие риска toolchain**

Run: `cd c6-sniffer && pio run`
Expected: сборка проходит; `esp_ieee802154.h` найден.
**Если НЕ собирается** (нет C6 в platform / нет ieee802154): зафиксировать
ошибку, эскалировать пользователю — обновить `platform = espressif32` до
версии с C6-поддержкой, либо fallback на нативный ESP-IDF 5.x (см. spec §8).
Не идти дальше, пока C6 не собирается.

- [ ] **Step 6: Залить и проверить boot-строку (подтверждает пользователь)**

Воткнуть C6 в USB. `pio device list` — найти порт C6 (второй `usbmodem`).
Run: `cd c6-sniffer && pio run -t upload --upload-port /dev/cu.usbmodemMMM`
Run: `pio device monitor -p /dev/cu.usbmodemMMM`
Спросить пользователя: видна ли `# sniffer started`? (Через USB-console C6.)

- [ ] **Step 7: Commit**

```bash
cd /Users/kliuchnikovv/go/src/github.com/kliuchnikovv/decker
git add c6-sniffer && git commit -m "feat(c6): sniffer skeleton — espidf project, 802.15.4 enable, UART boot line

Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>"
```

---

## Task 6: Loopback — C6 test sender + wire (hardware, spec step 1)

C6 шлёт тестовую строку 1Гц; соединяем платы проводом; на S3 в placeholder
видно счётчики/строки. Доказывает связь до реального сниффинга.

**Files:**
- Modify: `c6-sniffer/src/main.c`

**Interfaces:**
- Consumes: UART из Task 5, S3 pump/parser из Task 4.

- [ ] **Step 1: Добавить 1Гц тест-отправку в main.c**

Заменить тело `while(1)` в `app_main`:
```c
  uint32_t total = 0;
  while (1) {
    total++;
    uart_line("F,15,TEST,0x0001,0x0000,-50,200\n");
    char s[48];
    snprintf(s, sizeof(s), "S,%lu,1,15\n", (unsigned long)total);
    uart_line(s);
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
```
> Примечание: тип `TEST` парсер S3 примет (валиден по длине/формату,
> `parse_line` не ограничивает набор type). В лог/счётчики он попадёт.

- [ ] **Step 2: Собрать и залить C6**

Run: `cd c6-sniffer && pio run -t upload --upload-port /dev/cu.usbmodemMMM`

- [ ] **Step 3: Соединить платы проводом**

S3 GP43 → C6 GPIO4(RX); S3 GP44 ← C6 GPIO5(TX); GND↔GND. Питание — каждый
по своему USB.

- [ ] **Step 4: Проверка loopback (подтверждает пользователь)**

Открыть на S3 приложение Sniffer. Спросить пользователя: счётчик `frames`
растёт (~1/с)? `ch=15`? Если строки НЕ идут:
- проверить, не перепутаны ли TX/RX (перекрёст);
- проверить общий GND;
- на S3 `pio device monitor` — приходят ли байты в Serial1 (временно
  залогировать `pump_serial` в Serial0).

- [ ] **Step 5: Commit**

```bash
cd /Users/kliuchnikovv/go/src/github.com/kliuchnikovv/decker
git add c6-sniffer/src/main.c && git commit -m "feat(c6): 1Hz UART test emitter for loopback bring-up

Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>"
```

---

## Task 7: C6 real promiscuous RX → UART (hardware, spec step 2)

Заменяет тест-отправку реальным выводом кадров из колбэка приёма + 1Гц
сводкой. RX-only.

**Files:**
- Modify: `c6-sniffer/src/main.c`

**Interfaces:**
- Consumes: `esp_ieee802154` receive callback.
- Produces: реальные строки `F,...`/`S,...` по контракту §2.

- [ ] **Step 1: Реализовать колбэк приёма + счётчики + 1Гц-сводку**

Заменить в `main.c` тест-цикл на реальную логику. Добавить над `app_main`:
```c
#include <string.h>

static volatile uint32_t g_total = 0;

// Грубая классификация типа по frame-control (FCF & 0x7).
static const char *frame_type_str(uint16_t fcf) {
  switch (fcf & 0x7) {
    case 0: return "BEACON";
    case 1: return "DATA";
    case 2: return "ACK";
    case 3: return "CMD";
    default: return "MAC";
  }
}

// Колбэк IDF: data[0] = длина PSDU, далее сам PSDU. RX-only.
void esp_ieee802154_receive_done(uint8_t *data,
                                 esp_ieee802154_frame_info_t *info) {
  g_total++;
  int len = data[0];
  uint8_t *p = data + 1;
  uint16_t fcf = (len >= 2) ? (p[0] | (p[1] << 8)) : 0;
  const char *type = frame_type_str(fcf);

  // Извлечение short-адресов: только для типичного случая short/short.
  // Иначе '?'. (Полный разбор адресации — работа Wireshark, §0.)
  char src[8] = "?", dst[8] = "?";
  uint8_t dmode = (fcf >> 10) & 0x3;   // dest addr mode
  uint8_t smode = (fcf >> 14) & 0x3;   // src addr mode
  int off = 3;                         // FCF(2) + seq(1)
  if (dmode == 2 && len >= off + 4) {  // dst PAN(2)+short(2)
    uint16_t d = p[off + 2] | (p[off + 3] << 8);
    snprintf(dst, sizeof(dst), "0x%04x", d);
    off += 4;
    if (smode == 2 && len >= off + 2) {  // src short (PAN compressed)
      uint16_t s = p[off] | (p[off + 1] << 8);
      snprintf(src, sizeof(src), "0x%04x", s);
    }
  }

  char line[64];
  snprintf(line, sizeof(line), "F,%d,%s,%s,%s,%d,%u\n",
           esp_ieee802154_get_channel(), type, src, dst,
           info->rssi, info->lqi);
  uart_write_bytes(UART_PORT, line, strlen(line));

  esp_ieee802154_receive();   // снова слушать (RX-only, без TX)
}
```

- [ ] **Step 2: Заменить while-цикл в app_main на 1Гц сводку**

```c
  uint32_t last = 0;
  while (1) {
    (void)last;
    char s[48];
    snprintf(s, sizeof(s), "S,%lu,0,%d\n",
             (unsigned long)g_total, esp_ieee802154_get_channel());
    uart_write_bytes(UART_PORT, s, strlen(s));
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
```
> `unique_devices` C6 не считает (это делает S3 по таблице) — шлём `0`;
> S3 при `has_summary` возьмёт uniq из сводки, поэтому позже (опц.) можно
> заменить на подсчёт, но для §0 достаточно локального подсчёта на S3.
> ВАЖНО: чтобы S3 показывал реальное число устройств, в Task 8 учесть, что
> при `uniq==0` из сводки надёжнее локальный `device_count()` — см. Task 8.

- [ ] **Step 3: Собрать и залить C6**

Run: `cd c6-sniffer && pio run -t upload --upload-port /dev/cu.usbmodemMMM`

- [ ] **Step 4: Проверка реальных кадров (подтверждает пользователь)**

Рядом должна работать Zigbee-сеть пользователя (лампочка/хаб/датчик).
Спросить: на S3 счётчик `frames` растёт неравномерно (реальный трафик)?
В `pio device monitor` C6 видны строки `F,15,DATA,0x....`? RSSI осмысленный
(отрицательный, ~ -40..-90)?
Если кадров нет — проверить канал (Zigbee-сеть может быть на другом; в
Task 11 добавим hop; временно поменять `SNIFF_CHANNEL`).

- [ ] **Step 5: Commit**

```bash
cd /Users/kliuchnikovv/go/src/github.com/kliuchnikovv/decker
git add c6-sniffer/src/main.c && git commit -m "feat(c6): real promiscuous RX -> UART frame/summary lines (RX-only)

Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>"
```

---

## Task 8: S3 Overview screen (hardware, spec step 3)

Реальный экран Overview из модели.

**Files:**
- Modify: `../app-sniffer/src/app_sniffer.cpp`

**Interfaces:**
- Consumes: `Model` (Task 3), `deck::` API.

- [ ] **Step 1: Добавить render Overview + топ устройств**

В `app_sniffer.cpp` добавить функцию (над `sniffer_render`):
```cpp
static void render_overview() {
  deck::draw_status_bar();
  int y = deck::STATUS_H + deck::ROW_H;
  char buf[48];

  snprintf(buf, sizeof(buf), "CH %u   %.0f f/s",
           (unsigned)g_model.channel(), g_model.fps());
  deck::u8g2->drawStr(deck::LEFT_PAD, y, buf); y += deck::ROW_H;

  // uniq: если сводка дала 0 — берём локальный счёт устройств
  uint16_t uniq = g_model.unique_devices();
  if (uniq == 0) uniq = (uint16_t)g_model.device_count();
  snprintf(buf, sizeof(buf), "frames %lu  dev %u",
           (unsigned long)g_model.total_frames(), (unsigned)uniq);
  deck::u8g2->drawStr(deck::LEFT_PAD, y, buf); y += deck::ROW_H;

  deck::u8g2->drawStr(deck::LEFT_PAD, y, "top devices:"); y += deck::ROW_H;

  // топ-5 по frames: простой частичный выбор без сортировки массива
  int shown = 0;
  bool used[MAX_DEVICES] = {false};
  int cap = g_model.device_count();
  while (shown < 5) {
    int best = -1;
    for (int i = 0; i < cap; ++i) {
      if (used[i]) continue;
      if (best < 0 || g_model.device(i).frames > g_model.device(best).frames)
        best = i;
    }
    if (best < 0) break;
    used[best] = true; shown++;
    const Device &d = g_model.device(best);
    snprintf(buf, sizeof(buf), "0x%04x  %lu  %ddBm",
             d.addr, (unsigned long)d.frames, d.last_rssi);
    deck::u8g2->drawStr(deck::LEFT_PAD, y, buf); y += deck::ROW_H;
  }
}
```

- [ ] **Step 2: Подключить в диспетч рендера**

В `sniffer_render`, в `switch (g_screen)` заменить/дополнить:
```cpp
    case Screen::Overview: render_overview(); break;
    default: render_placeholder(); break;
```

- [ ] **Step 3: Собрать, залить S3**

Run: `cd /Users/kliuchnikovv/go/src/github.com/kliuchnikovv/decker && pio run -t upload --upload-port /dev/cu.usbmodemNNN`

- [ ] **Step 4: Проверка (подтверждает пользователь)**

Экран Overview: канал, f/s, frames, dev, топ устройств с RSSI обновляются?
Не мигает (обновление ≤4 Гц)?

- [ ] **Step 5: Commit**

```bash
cd ../app-sniffer && git add -A && git commit -m "feat(sniffer): Overview screen (channel, fps, counts, top devices)

Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>" && cd -
```

---

## Task 9: S3 Devices screen + details (hardware, spec step 4)

Список устройств со скроллом и экран деталей.

**Files:**
- Modify: `../app-sniffer/src/app_sniffer.cpp`

**Interfaces:**
- Consumes: `Model`, `deck::K_UP/K_DOWN/K_ENTER`.
- Produces: состояние `g_dev_sel` (выбранный индекс), `g_dev_detail` (флаг
  экрана деталей) — используются в `sniffer_key`/`render`.

- [ ] **Step 1: Добавить состояние выбора/скролла**

В начало файла (к остальным статикам) добавить:
```cpp
static int  g_dev_sel = 0;      // выбранное устройство
static int  g_dev_top = 0;      // верхняя видимая строка (скролл)
static bool g_dev_detail = false;
```

- [ ] **Step 2: Обработка клавиш для Devices**

В `sniffer_key`, ПЕРЕД `switch(k)` добавить ветку для экрана Devices:
```cpp
  if (g_screen == Screen::Devices) {
    int n = g_model.device_count();
    if (g_dev_detail) {
      if (k == deck::K_ESC) { g_dev_detail = false; g_dirty = true;
                              return true; }
    } else {
      if (k == deck::K_DOWN) { if (g_dev_sel < n - 1) g_dev_sel++;
                               g_dirty = true; return true; }
      if (k == deck::K_UP)   { if (g_dev_sel > 0) g_dev_sel--;
                               g_dirty = true; return true; }
      if (k == deck::K_ENTER && n > 0) { g_dev_detail = true;
                                         g_dirty = true; return true; }
    }
  }
```
> `K_ESC` в деталях гасится тут (возврат к списку); одиночный `K_ESC` вне
> деталей падает в общий `switch` и вернёт false (выход в лаунчер) — это
> ок.

- [ ] **Step 3: Рендер списка и деталей**

Добавить функции над `sniffer_render`:
```cpp
static void render_devices() {
  deck::draw_status_bar();
  int y0 = deck::STATUS_H + deck::ROW_H;
  int rows = (deck::SCREEN_H - deck::STATUS_H) / deck::ROW_H - 1;
  if (rows < 1) rows = 1;
  int n = g_model.device_count();

  if (g_dev_sel < g_dev_top) g_dev_top = g_dev_sel;
  if (g_dev_sel >= g_dev_top + rows) g_dev_top = g_dev_sel - rows + 1;

  char buf[48];
  int y = y0;
  for (int i = g_dev_top; i < n && i < g_dev_top + rows; ++i) {
    const Device &d = g_model.device(i);
    snprintf(buf, sizeof(buf), "%c0x%04x %lu %ddBm c%u",
             (i == g_dev_sel) ? '>' : ' ', d.addr,
             (unsigned long)d.frames, d.last_rssi, (unsigned)d.last_ch);
    deck::u8g2->drawStr(deck::LEFT_PAD, y, buf);
    y += deck::ROW_H;
  }
  if (n == 0)
    deck::u8g2->drawStr(deck::LEFT_PAD, y0, "no devices yet");
}

static void render_device_detail() {
  deck::draw_status_bar();
  int y = deck::STATUS_H + deck::ROW_H;
  char buf[48];
  if (g_dev_sel >= g_model.device_count()) { g_dev_detail = false; return; }
  const Device &d = g_model.device(g_dev_sel);
  snprintf(buf, sizeof(buf), "device 0x%04x", d.addr);
  deck::u8g2->drawStr(deck::LEFT_PAD, y, buf); y += deck::ROW_H;
  snprintf(buf, sizeof(buf), "frames: %lu", (unsigned long)d.frames);
  deck::u8g2->drawStr(deck::LEFT_PAD, y, buf); y += deck::ROW_H;
  snprintf(buf, sizeof(buf), "last RSSI: %d dBm", d.last_rssi);
  deck::u8g2->drawStr(deck::LEFT_PAD, y, buf); y += deck::ROW_H;
  snprintf(buf, sizeof(buf), "last chan: %u", (unsigned)d.last_ch);
  deck::u8g2->drawStr(deck::LEFT_PAD, y, buf); y += deck::ROW_H;
  deck::u8g2->drawStr(deck::LEFT_PAD, y, "[Esc] back");
}
```

- [ ] **Step 4: Диспетч**

В `switch (g_screen)` добавить:
```cpp
    case Screen::Devices:
      if (g_dev_detail) render_device_detail(); else render_devices();
      break;
```

- [ ] **Step 5: Собрать, залить, проверить (пользователь)**

Run: `pio run -t upload --upload-port /dev/cu.usbmodemNNN`
Спросить: экран Devices (клавиша 2) — список устройств, `↑/↓` двигают
курсор `>`, скролл при длинном списке; Enter → детали; Esc из деталей →
назад к списку, Esc из списка → лаунчер?

- [ ] **Step 6: Commit**

```bash
cd ../app-sniffer && git add -A && git commit -m "feat(sniffer): Devices list with scroll + device detail screen

Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>" && cd -
```

---

## Task 10: S3 Live log + pause/scroll (hardware, spec step 5) — ✅ DONE 2026-12-12

Поток последних кадров, пауза, скролл.

**Files:**
- Modify: `../app-sniffer/src/app_sniffer.cpp`

**Interfaces:**
- Consumes: `Model::log_count/log_at`, `g_paused` (Task 4), `deck::K_UP/DOWN`.

- [x] **Step 1: Состояние скролла лога**

Добавить к статикам:
```cpp
static int g_log_off = 0;   // 0 = прилипнуть к новейшим; >0 = прокрутка вверх
```

- [x] **Step 2: Клавиши Live (скролл; пауза уже в Task 4 через space)**

В `sniffer_key`, добавить ветку до общего `switch`:
```cpp
  if (g_screen == Screen::Live) {
    if (k == deck::K_UP)   { g_log_off++; g_dirty = true; return true; }
    if (k == deck::K_DOWN) { if (g_log_off > 0) g_log_off--;
                             g_dirty = true; return true; }
  }
```

- [x] **Step 3: Рендер live-лога**

Добавить функцию:
```cpp
static void render_live() {
  deck::draw_status_bar();
  int y0 = deck::STATUS_H + deck::ROW_H;
  int rows = (deck::SCREEN_H - deck::STATUS_H) / deck::ROW_H;
  if (rows < 1) rows = 1;
  int n = g_model.log_count();

  // окно [start, start+rows): новейшие снизу, g_log_off прокручивает вверх
  int max_off = (n > rows) ? (n - rows) : 0;
  if (g_log_off > max_off) g_log_off = max_off;
  int end = n - g_log_off;            // exclusive
  int start = end - rows; if (start < 0) start = 0;

  char buf[48];
  int y = y0;
  for (int i = start; i < end; ++i) {
    const LogEntry &e = g_model.log_at(i);
    char src[8], dst[8];
    if (e.src_known) snprintf(src, sizeof(src), "%04x", e.src);
    else             snprintf(src, sizeof(src), "?");
    if (e.dst_known) snprintf(dst, sizeof(dst), "%04x", e.dst);
    else             snprintf(dst, sizeof(dst), "?");
    snprintf(buf, sizeof(buf), "%u %s %s>%s %d",
             (unsigned)e.ch, e.type, src, dst, e.rssi);
    deck::u8g2->drawStr(deck::LEFT_PAD, y, buf);
    y += deck::ROW_H;
  }
  if (g_paused)
    deck::u8g2->drawStr(deck::LEFT_PAD, y0 - deck::ROW_H, "[PAUSED]");
}
```
> Пауза (`g_paused`, Task 4) останавливает пометку `g_dirty` на кадрах, но
> `pump_serial` продолжает набивать модель — по снятию паузы лог актуален.

- [x] **Step 4: Диспетч**

```cpp
    case Screen::Live: render_live(); break;
```

- [x] **Step 5: Собрать, залить, проверить (пользователь)**

Проверено на железе 2026-12-12: кадры идут (`frames=46 dev=5`), `# channel
hop -> N` строки доходят до деки, скролл и пауза реализованы (см. §7 плана
двухролевой прошивки).

- [ ] **Step 6: Commit**

```bash
cd ../app-sniffer && git add -A && git commit -m "feat(sniffer): Live log screen with pause and scroll

Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>" && cd -
```

---

## Task 11: C6 channel hop (BOOT) + S3 Status screen (hardware, spec step 6) — ✅ DONE 2026-12-12

Смена канала кнопкой BOOT на C6 с логом `#`; экран Status на S3.

**Files:**
- Modify: `c6-sniffer/src/main.c`
- Modify: `../app-sniffer/src/app_sniffer.cpp`

**Interfaces:**
- Consumes: статус-буфер `g_status` (Task 4), `g_last_rx_ms` (Task 4).

- [x] **Step 1: C6 — опрос BOOT (GPIO9) и hop 11..26**

В `main.c` добавить в начало `app_main` (после `uart_init`):
```c
  gpio_config_t io = {
      .pin_bit_mask = 1ULL << 9,     // BOOT button
      .mode = GPIO_MODE_INPUT,
      .pull_up_en = GPIO_PULLUP_ENABLE,
  };
  gpio_config(&io);
```
В 1Гц-цикле `while(1)` добавить опрос кнопки (debounce по фронту):
```c
    static int prev = 1;
    int cur = gpio_get_level(9);
    if (prev == 1 && cur == 0) {         // нажатие (active-low)
      int ch = esp_ieee802154_get_channel() + 1;
      if (ch > 26) ch = 11;
      esp_ieee802154_set_channel(ch);
      char h[32];
      snprintf(h, sizeof(h), "# channel hop -> %d\n", ch);
      uart_write_bytes(UART_PORT, h, strlen(h));
    }
    prev = cur;
```
> Кнопку опрашиваем раз в секунду в главном цикле — для ручного hop
> достаточно. (BOOT=GPIO9 — strapping, но как runtime-кнопка читается
> нормально после старта.)

- [x] **Step 2: S3 — рендер Status**

В `app_sniffer.cpp` добавить функцию:
```cpp
static void render_status() {
  deck::draw_status_bar();
  int y = deck::STATUS_H + deck::ROW_H;
  char buf[48];

  uint32_t since = millis() - g_last_rx_ms;
  const char *link = (g_last_rx_ms != 0 && since < 3000) ? "UART: up"
                                                         : "UART: no data";
  deck::u8g2->drawStr(deck::LEFT_PAD, y, link); y += deck::ROW_H;

  snprintf(buf, sizeof(buf), "uptime %lus", (unsigned long)(millis()/1000));
  deck::u8g2->drawStr(deck::LEFT_PAD, y, buf); y += deck::ROW_H;

  deck::u8g2->drawStr(deck::LEFT_PAD, y, "C6 log:"); y += deck::ROW_H;
  // статусы от старого к новому
  int cnt = g_status_size;
  int start = (g_status_size == 6) ? g_status_head : 0;
  for (int i = 0; i < cnt; ++i) {
    const char *s = g_status[(start + i) % 6];
    deck::u8g2->drawStr(deck::LEFT_PAD, y, s); y += deck::ROW_H;
  }
}
```

- [x] **Step 3: Диспетч**

```cpp
    case Screen::Status: render_status(); break;
```

- [ ] **Step 4: Собрать/залить обе платы**

Run: `cd c6-sniffer && pio run -t upload --upload-port /dev/cu.usbmodemMMM`
Run: `cd .. && pio run -t upload --upload-port /dev/cu.usbmodemNNN`

- [x] **Step 5: Проверка (пользователь)**

Проверено на железе 2026-12-12: `ch +` / `ch <n>` на C6 дают `# channel hop ->
21/22/20` на деке; после hop'а кадры продолжают идти (был баг — при смене
канала приём не перевзводился, радио «замыкалось»: ре-арм добавлен в
`switch_channel()`). «UART: up/no data» — по `g_last_rx_ms`.

- [x] **Step 6: Commit**

```bash
cd /Users/kliuchnikovv/go/src/github.com/kliuchnikovv/decker
git add c6-sniffer/src/main.c && git commit -m "feat(c6): channel hop on BOOT button with # log line

Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>"
cd ../app-sniffer && git add -A && git commit -m "feat(sniffer): Status screen (UART link, uptime, C6 # log)

Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>" && cd -
```

---

## Итоговая проверка (после всех задач)

- [ ] Host-тесты зелёные: `cd ../app-sniffer && pio test -e native`.
- [ ] Прошивка S3 собирается: `pio run` (из `decker`).
- [ ] C6 собирается: `pio run -d c6-sniffer`.
- [ ] Все 4 экрана работают, границы §0 соблюдены (grep по коду: нет
  `transmit`/`esp_ieee802154_transmit`/deauth/инъекции).
- [ ] Обновить `CLAUDE.md` §3/§4: добавить app-sniffer и c6-sniffer в список
  реализованного (отдельным коммитом).
