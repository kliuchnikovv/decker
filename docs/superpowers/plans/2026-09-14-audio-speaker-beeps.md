# Audio Speaker Beeps — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Give the deck audible notifications — the terminal BEL (`0x07`) from an SSH session beeps the onboard speaker — on top of a new output-only audio HAL in `deck_core`.

**Architecture:** New `deck_core` module `audio.cpp` owns the ES8311 codec (I2C init, DAC path), a legacy-IDF I2S TX channel, a square-wave tone generator, and a single FreeRTOS task fed by a queue. Public API in `deck_core.h` (`audio_notify`/`audio_beep`/enabled/volume). `app-ssh` calls `deck::audio_notify(NOTIFY_BELL)` when it sees BEL. A `Sound` submenu in Settings toggles/volumes/tests it. Output-only — microphones/ES7210 are out of scope.

**Tech Stack:** Arduino-ESP32 **core 2.0.17** (espressif32@6.9.0, IDF 4.4) → **legacy `driver/i2s.h`** (NOT the 3.x `ESP_I2S`/`I2SClass`); `Wire` for I2C; `Preferences` (NVS); U8g2 for Settings UI; FreeRTOS task+queue.

**Spec:** `docs/superpowers/specs/2026-09-14-audio-speaker-beeps-design.md`

## Global Constraints

- **Board:** Waveshare ESP32-S3-RLCD-4.2. Audio pins (verbatim): I2S MCLK=16, BCLK=9, LRCLK/WS=45, DOUT=8, DIN=10 (unused here), PA enable=46 (high=on). I2C SDA=13/SCL=14 (already up). ES8311 @ 0x18. Format 16000 Hz / 16-bit / mono.
- **Arduino-ESP32 core = 2.0.17** — use legacy `driver/i2s.h` API only. Do NOT introduce `ESP_I2S.h`/`I2SClass` (that is core 3.x and will not compile here).
- **`lib_archive = no`** must stay in `platformio.ini` (registrars). Do not touch it.
- **NVS namespace `audio`**, keys `en` (bool), `vol` (uchar 0..100).
- **Apps include only `deck_core.h`.** `app-ssh` must reach audio through the public API, never internal headers.
- **PA (GPIO46) stays LOW when idle.** Raise only around playback, lower after a short tail.
- **Compile + flash verification runs in the USER's environment, not in this session.** The merged tree builds via the real `platformio.ini` with `lib_ldf_mode = chain` + MicroLink/wireguard_lwip local IDF-component libs; in this sandbox chain-mode LDF hangs on the external symlinked app repos' git, and LDF-off cannot do the local-lib include propagation MicroLink needs — so an in-sandbox build is not viable. Implementer/reviewer subagents WRITE and STATICALLY REVIEW code; they do not build. The controller feeds the whole change to the user, who runs `pio run -e rlcd-deck` (their working setup) to compile, then flashes. Each task's "build" step below = the command the USER runs; batch them.
- **Flashing requires the user's explicit go, every time** (project memory). On-device verification steps are gated on that; batch them and ask before flashing.
- Style: C++ in `deck_core` namespace conventions already in the repo; hints in footers as `[key] action`.

---

### Task 1: Audio pins, public API surface, no-op skeleton

Establishes the compile-time contract (pins, public API, internal externs) and a linking no-op module, so later tasks fill in behavior without touching signatures. No sound yet.

**Files:**
- Modify: `lib/deck_core/deck_core_internal.h` (add audio pins/addr + externs, near existing pins block ~line 22 and the per-module extern blocks)
- Modify: `lib/deck_core/deck_core.h` (add public audio API to `namespace deck`, after the BLE block ~line 87, just before the namespace's closing `}`)
- Create: `lib/deck_core/audio.cpp`
- Modify: `lib/deck_core/core_main.cpp` (call `audio_begin()` in `deck_setup()` after `Wire.setClock`, ~line 104)

**Interfaces:**
- Produces (public, `deck_core.h`):
  ```cpp
  namespace deck {
    enum Notify : uint8_t { NOTIFY_BELL = 0, NOTIFY_CONNECT = 1, NOTIFY_ERROR = 2 };
    void audio_notify(Notify n);       // enqueue a named notification (non-blocking)
    void audio_beep(int freq_hz, int ms); // enqueue an arbitrary tone (non-blocking)
    void audio_set_enabled(bool on);
    bool audio_enabled();
    void audio_set_volume(int pct);    // 0..100
    int  audio_volume();
    bool audio_available();            // ES8311 detected & inited
  }
  ```
- Produces (internal, `deck_core_internal.h`):
  ```cpp
  // audio.cpp
  void audio_begin();       // detect+init codec/I2S/task; called once from deck_setup
  void audio_cfg_load();    // NVS -> enabled/volume
  void audio_cfg_save();
  extern bool audio_ok;     // ES8311 detected & inited (backs deck::audio_available)
  ```
- Consumes: nothing (first task).

- [ ] **Step 1: Add audio pins + addr to `deck_core_internal.h`**

After the existing `#define PIN_WAKE_BTN 18` line, add:
```cpp
// Audio (Waveshare RLCD-4.2): ES8311 DAC on shared I2C, I2S TX to speaker via PA.
#define I2S_MCLK_PIN 16
#define I2S_BCLK_PIN 9
#define I2S_WS_PIN   45
#define I2S_DOUT_PIN 8    // -> ES8311 DAC (speaker)
#define I2S_DIN_PIN  10   // <- ES7210 (mics); unused in this phase
#define PA_EN_PIN    46   // amplifier enable, high = on
#define ES8311_ADDR  0x18
```
And near the other per-module extern blocks (e.g. after the sysmon block ~line 130), add:
```cpp
// audio.cpp
void audio_begin();
void audio_cfg_load();
void audio_cfg_save();
extern bool audio_ok;
```

- [ ] **Step 2: Add public API to `deck_core.h`**

After the BLE `extern const uint8_t BK_...;` block (~line 87, still inside `namespace deck`, before the closing `}`), add the `enum Notify` + six function declarations from the Interfaces block above.

- [ ] **Step 3: Create `lib/deck_core/audio.cpp` skeleton (no-ops that log)**

```cpp
#include "deck_core_internal.h"
#include <Preferences.h>

bool audio_ok = false;
static bool  a_enabled = true;
static int   a_volume  = 70;   // 0..100

void audio_cfg_load() {
  Preferences p; p.begin("audio", true);
  a_enabled = p.getBool("en", true);
  a_volume  = p.getUChar("vol", 70);
  p.end();
}
void audio_cfg_save() {
  Preferences p; p.begin("audio", false);
  p.putBool("en", a_enabled);
  p.putUChar("vol", (uint8_t)a_volume);
  p.end();
}

void audio_begin() {
  audio_cfg_load();
  Serial.println("[audio] begin (skeleton, no codec yet)");
  audio_ok = false;   // no hardware brought up yet
}

namespace deck {
  void audio_notify(Notify n) { Serial.printf("[audio] notify %d (noop)\r\n", n); }
  void audio_beep(int f, int ms) { Serial.printf("[audio] beep %dHz %dms (noop)\r\n", f, ms); }
  void audio_set_enabled(bool on) { a_enabled = on; audio_cfg_save(); }
  bool audio_enabled() { return a_enabled; }
  void audio_set_volume(int pct) { a_volume = pct < 0 ? 0 : (pct > 100 ? 100 : pct); audio_cfg_save(); }
  int  audio_volume() { return a_volume; }
  bool audio_available() { return audio_ok; }
}
```

- [ ] **Step 4: Wire `audio_begin()` into boot**

In `lib/deck_core/core_main.cpp`, inside `deck_setup()`, right after `Wire.setClock(100000);` (~line 104, before `battery_begin();`), add:
```cpp
  audio_begin();
```

- [ ] **Step 5: Build to verify it compiles and links**

Run (from main checkout or with the worktree LDF workaround):
```bash
pio run -e rlcd-deck
```
Expected: SUCCESS. Registrars intact (`lib_archive = no`), no missing-symbol errors, binary links. No behavior change on device.

- [ ] **Step 6: Commit**

```bash
git add lib/deck_core/deck_core_internal.h lib/deck_core/deck_core.h lib/deck_core/audio.cpp lib/deck_core/core_main.cpp
git commit -m "feat(audio): pins, public API, no-op HAL skeleton"
```

---

### Task 2: Settings `Sound` submenu (Enabled / Volume / Test beep)

Adds the UI + NVS so audio is controllable and testable before any sound exists. `Test beep` calls the (still no-op) API — this is the trigger we will make audible in later tasks. Mirrors the existing `SS_SLEEP` submenu pattern.

**Files:**
- Modify: `lib/deck_core/settings.cpp` (~959 lines, snapshot version with a `Screen` submenu). enum ~line 9; top-level item arrays ~line 121-123; enter switch ~line 711-720; new render fn near the other `ss_render_*` (e.g. after `ss_render_battery`); key handler in `settings_key` after the `SS_SLEEP` case ~line 764; render dispatch ~line 930-948)

**Interfaces:**
- Consumes: `deck::audio_notify`, `deck::audio_enabled/set_enabled`, `deck::audio_volume/set_volume`, `deck::audio_available` (Task 1).
- Produces: nothing for later tasks (UI leaf).

- [ ] **Step 1: Add `SS_SOUND` to the state enum**

In the `enum SettState { ... }` (line 9), append `SS_SOUND` before the closing brace:
```cpp
enum SettState { SS_MAIN, SS_WIFI, SS_VPN, SS_SENSORS, SS_BATTERY, SS_SCREEN, SS_SLEEP, SS_TZ, SS_FONT, SS_THEME, SS_SCAN, SS_PICK, SS_PASS, SS_CONNECT, SS_RESULT, SS_KNOWN, SS_BT, SS_BT_NAME, SS_TS_KEY, SS_SOUND };
```
(The actual enum ends `... SS_BT_NAME, SS_TS_KEY` — append `SS_SOUND` after it.)

- [ ] **Step 2: Add the menu item, icon, bump count, add field cursor**

The top-level menu (`SS_MAIN_ITEMS`, ~line 121) is `{ WiFi, Tailscale, Bluetooth, Sensors, Battery, Screen, Time zone, About }` (index 1 is `Tailscale`, not `VPN`; Sleep/Font/Theme live inside the `Screen` submenu). Insert `"Sound"` as a top-level item right after `"Screen"` (index 6), bump N to 9 — preserve whatever items 0-5 currently are, only insert Sound and renumber TZ/About:
```cpp
static const char *SS_MAIN_ITEMS[]    = { "WiFi", "Tailscale", "Bluetooth", "Sensors", "Battery", "Screen", "Sound",  "Time zone", "About" };
static const uint16_t SS_MAIN_ICONS[] = { 0xF1EB, 0xF023,     0xF293,      0xF2C9,    0xF244,    0xF108,   0xF028,   0xF017,      0xF05A };
static constexpr int SS_MAIN_N = 9;
```
(`0xF028` = fa-volume-up, within the F000..F2EB nerd range.) Near `static int screen_sel = 0;` add:
```cpp
static int sound_sel = 0;   // SS_SOUND field cursor: 0 = enabled, 1 = volume
```

- [ ] **Step 3: Fix the enter switch (Sound is now index 6, TZ 7, About 8)**

In `case SS_MAIN:` `KEY_ENTER` switch (~line 711-720), insert the `Sound` case after the `Screen` case and renumber TZ/About:
```cpp
          case 5: screen_sel = 0;  ss = SS_SCREEN;  return true;
          case 6: sound_sel = 0;   ss = SS_SOUND;   return true;
          case 7:                  ss = SS_TZ;      return true;
          case 8:                  ss = SS_MAIN;    return true; // "About" placeholder
```

- [ ] **Step 4: Add `ss_render_sound()` (next to the other `ss_render_*`, e.g. after `ss_render_battery`)**

```cpp
// --- Sound (SS_SOUND) ---
static void ss_render_sound()
{
  u8g2->clearBuffer(); u8g2->setDrawColor(1); draw_status_bar();
  u8g2->setFont(u8g2_font_10x20_tf);
  u8g2->drawStr(LEFT_PAD, 46, "Sound");
  u8g2->drawHLine(0, 54, SCREEN_W);

  auto row = [&](int ry, bool sel, const char *label, const char *val) {
    if (sel) { u8g2->drawBox(0, ry - 16, SCREEN_W, 22); u8g2->setDrawColor(0); }
    u8g2->setFont(u8g2_font_7x14_tf);
    u8g2->drawStr(LEFT_PAD + 6, ry, label);
    u8g2->drawStr(SCREEN_W - 6 - u8g2->getStrWidth(val), ry, val);
    if (sel) u8g2->setDrawColor(1);
  };
  char vb[16];
  row(90, sound_sel == 0, "Enabled", deck::audio_enabled() ? "on" : "off");
  snprintf(vb, sizeof(vb), "%d%%", deck::audio_volume());
  row(120, sound_sel == 1, "Volume", vb);

  u8g2->setFont(u8g2_font_6x13_tf);
  if (!deck::audio_available())
    u8g2->drawStr(LEFT_PAD, 160, "codec: not detected");
  u8g2->drawStr(LEFT_PAD, SCREEN_H - 8,
                "[up/dn] field [<]/[>] change [Tab] test [Esc] back");
  u8g2->sendBuffer();
}
```

- [ ] **Step 5: Add the `SS_SOUND` key handler (in `settings_key`, after the `SS_SLEEP` case ~line 764). Back-target is `SS_MAIN` (Sound is a top-level item, unlike Sleep which backs to SS_SCREEN).**

```cpp
    case SS_SOUND:
      if (k == KEY_UP || k == KEY_DOWN) { sound_sel ^= 1; return true; }
      if (sound_sel == 0) {                       // Enabled toggle
        if (k == KEY_LEFT || k == KEY_RIGHT) { deck::audio_set_enabled(!deck::audio_enabled()); return true; }
      } else {                                    // Volume +/- 10
        if (k == KEY_LEFT)  { deck::audio_set_volume(deck::audio_volume() - 10); return true; }
        if (k == KEY_RIGHT) { deck::audio_set_volume(deck::audio_volume() + 10); return true; }
      }
      if (k == 0x09) { deck::audio_notify(deck::NOTIFY_BELL); return true; }  // Tab = test beep
      if (k == CK_ESC) { ss = SS_MAIN; return true; }
      return true;
```
(`audio_set_enabled`/`audio_set_volume` already persist to NVS, so no separate save on Esc.)

- [ ] **Step 6: Add render dispatch (in the `settings_render` `switch`, ~line 930-948)**

```cpp
    case SS_SOUND:   ss_render_sound();   break;
```

- [ ] **Step 7: Build to verify it compiles**

Run: `pio run -e rlcd-deck`
Expected: SUCCESS.

- [ ] **Step 8: On-device check (needs flash — ask user first, may batch with Task 4)**

Flash, open Settings → `Sound`. Expected: submenu shows `Enabled on`, `Volume 70%`, `codec: not detected`. up/dn moves cursor; `<`/`>` toggles enabled and steps volume; values persist across reboot (NVS). `Tab` logs `[audio] notify 0` on serial (no sound yet).

- [ ] **Step 9: Commit**

```bash
git add lib/deck_core/settings.cpp
git commit -m "feat(audio): Sound settings submenu (enabled/volume/test)"
```

---

### Task 3: ES8311 codec init + I2C detect

Bring up the ES8311 over the shared I2C bus on the DAC (playback) path. Sets `audio_ok` so `deck::audio_available()` reflects reality. Still no I2S data, so no sound — this task's gate is a clean init log.

**Files:**
- Modify: `lib/deck_core/audio.cpp` (add ES8311 register helpers + `es8311_init_output`; call from `audio_begin`)

**Interfaces:**
- Consumes: `Wire` (already begun in `deck_setup` before `audio_begin`), `ES8311_ADDR`, pins from Task 1.
- Produces (internal, static to audio.cpp): `static bool es8311_init_output(uint32_t sample_rate);` used only within `audio_begin`.

- [ ] **Step 1: Add ES8311 I2C read/write helpers to `audio.cpp`**

```cpp
#include <Wire.h>

static bool es8311_w(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(ES8311_ADDR);
  Wire.write(reg); Wire.write(val);
  return Wire.endTransmission() == 0;
}
static int es8311_r(uint8_t reg) {
  Wire.beginTransmission(ES8311_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return -1;
  if (Wire.requestFrom((int)ES8311_ADDR, 1) != 1) return -1;
  return Wire.read();
}
```

- [ ] **Step 2: Port the ES8311 DAC init sequence**

Fetch the canonical driver to transcribe exact register values — do NOT invent them:
```bash
# Reference implementations (pick one, port the DAC/playback path):
#  - ESP-IDF managed component "espressif/es8311": https://components.espressif.com/components/espressif/es8311
#  - ESP-IDF example: examples/peripherals/i2s/i2s_codec/i2s_es8311 (i2s_es8311_example.c shows the call sequence)
```
Implement `es8311_init_output(uint32_t sample_rate)` in `audio.cpp` with this configuration (values come from the reference, these are the decisions):
- Clock source: **external MCLK** on GPIO16 (do NOT use SCLK-as-MCLK); MCLK/LRCK ratio = **256** (16000×256 = 4.096 MHz).
- Reset (REG00), power up analog/DAC, set clock manager registers (REG01/02/03/04/05/06/07/08) for 256× ratio at 16 kHz per the reference coefficient table.
- Format: 16-bit, I2S standard (REG09/0A SDP).
- Enable DAC path (REG12/13/31/32/37); leave ADC path disabled.
- DAC volume register (REG32) set to a fixed sane level (e.g. 0xBF ≈ 0 dB); per-notification loudness is handled by PCM amplitude in Task 4.
Return `true` only if the first and last register writes ACK.

- [ ] **Step 3: Call it from `audio_begin` and set `audio_ok`**

Replace the skeleton body of `audio_begin()`:
```cpp
void audio_begin() {
  audio_cfg_load();
  pinMode(PA_EN_PIN, OUTPUT);
  digitalWrite(PA_EN_PIN, LOW);          // amp off until we play
  if (es8311_r(0xFD) < 0 && es8311_r(0x00) < 0) {  // any ACK from 0x18?
    Serial.println("[audio] ES8311 not found on I2C 0x18");
    audio_ok = false; return;
  }
  audio_ok = es8311_init_output(16000);
  Serial.printf("[audio] ES8311 init %s\r\n", audio_ok ? "OK" : "FAILED");
}
```

- [ ] **Step 4: Build**

Run: `pio run -e rlcd-deck`
Expected: SUCCESS.

- [ ] **Step 5: On-device check (needs flash — ask user; batch with Task 4)**

Flash. Serial at boot shows `[audio] ES8311 init OK`. Settings → `Sound` no longer shows `codec: not detected`.

- [ ] **Step 6: Commit**

```bash
git add lib/deck_core/audio.cpp
git commit -m "feat(audio): ES8311 DAC init + I2C detect"
```

---

### Task 4: I2S TX + tone generator + PA control → first sound (blocking)

Bring up legacy-IDF I2S, synthesize a square wave, gate the amplifier, and make `audio_beep`/`audio_notify` produce sound synchronously. First audible output. (Non-blocking task/queue comes in Task 5.)

**Files:**
- Modify: `lib/deck_core/audio.cpp` (I2S init, `gen_square`, `play_tone`, wire the public API)

**Interfaces:**
- Consumes: `audio_ok`, pins, `a_volume` (Task 1/3).
- Produces (internal, static): `static void i2s_tx_begin();`, `static void play_tone(int freq_hz, int ms);`, notification preset table.

- [ ] **Step 1: Add legacy I2S TX init**

```cpp
#include "driver/i2s.h"   // core 2.0.17 / IDF 4.4 legacy API

#define AUDIO_SR 16000
static bool i2s_up = false;

static void i2s_tx_begin() {
  if (i2s_up) return;
  i2s_config_t cfg = {};
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  cfg.sample_rate = AUDIO_SR;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;      // mono
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  cfg.dma_buf_count = 4;
  cfg.dma_buf_len = 256;
  cfg.use_apll = true;                                 // clean MCLK for the codec
  cfg.tx_desc_auto_clear = true;
  if (i2s_driver_install(I2S_NUM_0, &cfg, 0, NULL) != ESP_OK) { Serial.println("[audio] i2s install fail"); return; }
  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_MCLK_PIN;
  pins.bck_io_num = I2S_BCLK_PIN;
  pins.ws_io_num  = I2S_WS_PIN;
  pins.data_out_num = I2S_DOUT_PIN;
  pins.data_in_num  = I2S_PIN_NO_CHANGE;
  i2s_set_pin(I2S_NUM_0, &pins);
  i2s_up = true;
}
```

- [ ] **Step 2: Add square-wave generator + blocking play with PA gating**

```cpp
#define PA_TAIL_MS 30

static void play_tone(int freq_hz, int ms) {
  if (!audio_ok || freq_hz <= 0 || ms <= 0) return;
  i2s_tx_begin();
  if (!i2s_up) return;
  digitalWrite(PA_EN_PIN, HIGH);                       // amp on
  delay(2);                                            // let PA settle (reduce pop)

  int16_t amp = (int16_t)(0x3FFF * (a_volume / 100.0f)); // volume via amplitude
  const int half = AUDIO_SR / (freq_hz * 2);          // samples per half-period
  int16_t buf[256];
  int total = (AUDIO_SR * ms) / 1000;                 // total samples
  int n = 0, phase = 0; bool high = true;
  while (n < total) {
    int c = 0;
    for (; c < 256 && n < total; c++, n++) {
      buf[c] = high ? amp : (int16_t)-amp;
      if (--phase <= 0) { high = !high; phase = half; }
    }
    size_t wrote = 0;
    i2s_write(I2S_NUM_0, buf, c * sizeof(int16_t), &wrote, portMAX_DELAY);
  }
  i2s_zero_dma_buffer(I2S_NUM_0);
  delay(PA_TAIL_MS);
  digitalWrite(PA_EN_PIN, LOW);                        // amp off
}
```

- [ ] **Step 3: Add the notification preset table and wire the public API**

```cpp
struct ToneSpec { int freq; int ms; };
static const ToneSpec NOTIFY_TONES[] = {
  { 1200, 90 },   // NOTIFY_BELL
  {  900, 70 },   // NOTIFY_CONNECT
  {  400, 160 },  // NOTIFY_ERROR
};

namespace deck {
  void audio_beep(int f, int ms) { if (a_enabled) play_tone(f, ms); }
  void audio_notify(Notify n) {
    if (!a_enabled) return;
    const ToneSpec &t = NOTIFY_TONES[(int)n];
    play_tone(t.freq, t.ms);
  }
  // audio_set_enabled/enabled/set_volume/volume/available unchanged from Task 1
}
```
Remove the Task-1 no-op `audio_beep`/`audio_notify` bodies.

- [ ] **Step 4: Build**

Run: `pio run -e rlcd-deck`
Expected: SUCCESS.

- [ ] **Step 5: On-device check (needs flash — ask user; good point to batch Tasks 2-4 flashes)**

Flash. Settings → `Sound` → `Tab` = audible beep from the speaker. Volume 0% → silent/very quiet; 100% → loud. Enabled `off` → `Tab` silent. No reboot/crash on repeated beeps; amp not left on (no idle hiss).

- [ ] **Step 6: Commit**

```bash
git add lib/deck_core/audio.cpp
git commit -m "feat(audio): I2S TX + square-wave tones + PA gating (first sound)"
```

---

### Task 5: Audio task + queue (non-blocking) + BEL debounce

Move playback off the caller's thread so a BEL arriving in the SSH task never stutters the terminal render. Add coalescing so a burst of notifications does not machine-gun.

**Files:**
- Modify: `lib/deck_core/audio.cpp` (queue + task; `audio_notify`/`audio_beep` enqueue instead of play; debounce)

**Interfaces:**
- Consumes: `play_tone` (Task 4).
- Produces: internal `static QueueHandle_t audio_q;` and `static void audio_task(void*)`. Public API signatures unchanged (now non-blocking).

- [ ] **Step 1: Add queue + task, started from `audio_begin`**

```cpp
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

struct ToneReq { int freq; int ms; };
static QueueHandle_t audio_q = nullptr;

static void audio_task(void *) {
  ToneReq r;
  for (;;) {
    if (xQueueReceive(audio_q, &r, portMAX_DELAY) == pdTRUE) {
      play_tone(r.freq, r.ms);
    }
  }
}
```
At the end of `audio_begin()` (only when `audio_ok`):
```cpp
  if (audio_ok) {
    audio_q = xQueueCreate(4, sizeof(ToneReq));
    xTaskCreate(audio_task, "audio", 4096, nullptr, 1, nullptr);
  }
```

- [ ] **Step 2: Make the public API enqueue (non-blocking) with debounce**

```cpp
#define BELL_MIN_INTERVAL_MS 150
static uint32_t last_enqueue_ms = 0;

static void enqueue(int freq, int ms) {
  if (!a_enabled || !audio_ok || !audio_q) return;
  uint32_t now = millis();
  if (now - last_enqueue_ms < BELL_MIN_INTERVAL_MS) return;  // coalesce bursts
  last_enqueue_ms = now;
  ToneReq r = { freq, ms };
  xQueueSend(audio_q, &r, 0);   // drop if full, never block caller
}

namespace deck {
  void audio_beep(int f, int ms) { enqueue(f, ms); }
  void audio_notify(Notify n) { const ToneSpec &t = NOTIFY_TONES[(int)n]; enqueue(t.freq, t.ms); }
}
```
(Replace the Task-4 blocking bodies. `play_tone` stays as the task's worker.)

- [ ] **Step 3: Build**

Run: `pio run -e rlcd-deck`
Expected: SUCCESS.

- [ ] **Step 4: On-device check (needs flash — ask user)**

Flash. `Tab` test beep still sounds. Rapidly pressing `Tab` many times → beeps coalesce (~1 per 150 ms), no pile-up, UI stays responsive during playback.

- [ ] **Step 5: Commit**

```bash
git add lib/deck_core/audio.cpp
git commit -m "feat(audio): non-blocking audio task + queue + debounce"
```

---

### Task 6: SSH BEL → beep

Wire the terminal bell to the speaker. `app-ssh` currently swallows BEL at `app_ssh.cpp:400`; make it notify instead. This is a separate git repo (symlinked).

**Files:**
- Modify: `/Users/kliuchnikovv/Desktop/app-ssh/src/app_ssh.cpp` (line ~400: the `if (c == 0x07) continue; // bell` in the normal-state parser)

**Interfaces:**
- Consumes: `deck::audio_notify`, `deck::NOTIFY_BELL` (public API). `app_ssh.cpp` already includes `deck_core.h`.
- Produces: nothing.

- [ ] **Step 1: Confirm the include and the exact line**

`app_ssh.cpp` includes `deck_core.h` (it uses `deck::` throughout). The target is the normal-state handler (NOT the OSC terminator at ~line 334, which must keep using BEL to end the OSC string).

- [ ] **Step 2: Replace the swallow with a notify**

At `app_ssh.cpp:400`, change:
```cpp
    if (c == 0x07) continue;                                   // bell
```
to:
```cpp
    if (c == 0x07) { deck::audio_notify(deck::NOTIFY_BELL); continue; }  // bell
```

- [ ] **Step 3: Build**

Run: `pio run -e rlcd-deck`
Expected: SUCCESS (symlinked app recompiles).

- [ ] **Step 4: On-device check (needs flash — ask user)**

Flash. Connect an SSH session from the deck to the Mac. On the Mac in that session:
- `printf '\a'` → single beep.
- `sleep 3; printf '\a'` → beep on completion (the user's original notification scenario).
- `for i in 1 2 3 4 5; do printf '\a'; done` → coalesced to ~1-2 beeps (debounce).
- Settings → `Sound` → `Enabled off`, repeat `printf '\a'` → silent.

- [ ] **Step 5: Commit (in the app-ssh repo)**

```bash
cd /Users/kliuchnikovv/Desktop/app-ssh
git add src/app_ssh.cpp
git commit -m "feat(ssh): ring the speaker on terminal BEL (0x07)"
```

---

## Notes on verification & flashing

- Tasks 1-3, 5 have a **compile gate** that needs no hardware. Tasks 2-6 have **on-device gates that require flashing** — batch them and ask the user for an explicit "go" before each flash (project rule). A natural batch point is after Task 4 (first sound), verifying Tasks 2-4 together.
- If a flash hangs (known USB-port flakiness), ask the user to move the USB to another Mac port; the `usbmodemNNN` number will change.

## Self-review

- **Spec coverage:** HAL/output-only → Tasks 1,3,4. Audio task+queue → Task 5. ES8311 DAC init → Task 3. Square-wave tones + presets → Task 4. PA idle-low + tail → Tasks 3,4. Public API → Task 1. BEL from SSH → Task 6. Debounce/coalesce → Task 5. Settings `Sound` (on/off, volume, test) + NVS `audio` → Tasks 1,2. Error handling (no ACK → no-op, `not detected`) → Tasks 2,3. Legacy I2S (core 2.0.17) → Task 4. Out-of-scope (mic/playback/STT) → untouched. All spec sections mapped.
- **Placeholder scan:** ES8311 register values are intentionally sourced from a cited canonical driver in Task 3 (a port step, not a vague placeholder) with exact config decisions given; everything else is concrete code.
- **Type consistency:** `audio_ok`/`audio_available`, `a_enabled`/`a_volume`, `play_tone`/`enqueue`, `NOTIFY_TONES`/`ToneSpec`, `NOTIFY_BELL` used consistently across tasks; `audio_notify(Notify)` and `audio_beep(int,int)` signatures stable from Task 1.
