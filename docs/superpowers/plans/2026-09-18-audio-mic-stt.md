# Audio Phase 3 — Mic → STT Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Voice input on the deck — record from the microphone, transcribe on the Mac via whisper.cpp over the SSH connection, preview the text on-screen, and insert it into the SSH shell.

**Architecture:** Extend `deck_core/audio.cpp` with an input path (ES7210 ADC + I2S RX, full-duplex on `I2S_NUM_0`) and a capture API. A new self-registering app `app-audio-stt` drives a toggle-record UI, opens a second `exec` channel on the active `ssh_session`, streams a WAV to a Mac helper `deck-stt` (wraps whisper.cpp), then previews the returned text and inserts it into the shell. The active SSH session is bridged app→app through `deck_core` as an opaque `void*` so `deck_core` stays libssh-agnostic.

**Tech Stack:** Arduino-ESP32 core 2.0.17 / IDF 4.4 legacy I2S (`driver/i2s.h`), U8g2, LibSSH-ESP32, PlatformIO env `rlcd-deck`; whisper.cpp on macOS (Apple Silicon).

**Spec:** `docs/superpowers/specs/2026-09-18-audio-mic-stt-design.md`

## Global Constraints

- Hardware pins (from `lib/deck_core/deck_core_internal.h`): I2S MCLK=16, BCLK=9, WS=45, DOUT=8, `I2S_DIN_PIN`=10, `PA_EN_PIN`=46; I2C SDA=13/SCL=14; ES8311=`0x18`, ES7210 expected at `0x40` (fallback `0x42`).
- Audio format: mono, 16000 Hz, 16-bit signed PCM. (`AUDIO_SR` in audio.cpp.)
- I2S RX must share `I2S_NUM_0` with TX (clock pins are physical and shared) — full-duplex `MASTER|TX|RX`, not a second port.
- `deck_core.h` must NOT include libssh; the SSH session crosses the app boundary as `void*`.
- Build MUST keep `lib_archive = no` in `platformio.ini` (else `REGISTER_APP` registrars are stripped and the app vanishes from the launcher).
- No unit-test framework on ESP32 — each on-device task ends with a manual verification via serial log and/or observed behavior. Mac-side tasks are verified with real commands.
- Apps talk to the core only through `deck_core.h`; apps never reach into another app's statics.
- Flashing the deck happens ONLY with explicit user permission and the current `--upload-port /dev/cu.usbmodemNNN` (the number changes across reconnects).
- Register sequences for ES7210 are copied verbatim from a cited vendor reference (Waveshare `esp_codec_dev`), never invented.

---

## Phase 3a — HAL input + Mac helper (no SSH integration yet)

### Task 1: Mac `deck-stt` helper + whisper.cpp install

**Files:**
- Create: `~/.local/bin/deck-stt` (Mac; outside the repo)
- Create (repo, for reference/versioning): `tools/deck-stt` (committed copy of the helper)

**Interfaces:**
- Produces: a CLI `deck-stt` that reads a WAV (mono/16k/16-bit) on **stdin** and prints the transcript to **stdout** (one line, trailing newline). Non-zero exit + stderr message on failure.

- [ ] **Step 1: Install whisper.cpp and a model**

Run:
```bash
brew install whisper-cpp
mkdir -p ~/.local/share/whisper
curl -L -o ~/.local/share/whisper/ggml-base.bin \
  https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-base.bin
```
Expected: `whisper-cli --help` works; the model file is ~148 MB.

- [ ] **Step 2: Write the helper**

Create `tools/deck-stt` in the repo:
```bash
#!/usr/bin/env bash
# deck-stt — read a mono/16k/16-bit WAV on stdin, print transcript on stdout.
set -euo pipefail
MODEL="${DECK_STT_MODEL:-$HOME/.local/share/whisper/ggml-base.bin}"
TMP="$(mktemp -t deckstt).wav"
trap 'rm -f "$TMP"' EXIT
cat > "$TMP"                       # buffer stdin (whisper-cli wants a seekable file)
whisper-cli -m "$MODEL" -f "$TMP" -otxt -nt -np 2>/dev/null \
  | tr -d '\r' | sed '/^[[:space:]]*$/d' | paste -sd' ' -
```
Notes: `-nt` no timestamps, `-np` no progress; the pipeline collapses whisper's multi-line output into one line.

- [ ] **Step 3: Install and make executable**

Run:
```bash
mkdir -p ~/.local/bin
install -m 0755 tools/deck-stt ~/.local/bin/deck-stt
```
Expected: `command -v deck-stt` prints the path. Ensure `~/.local/bin` is on the login `PATH` used by the SSH exec channel (add to `~/.zshrc`/`~/.zprofile` if missing) — the exec channel runs a non-interactive shell.

- [ ] **Step 4: Verify offline with a real recording**

Run (records 3 s from the Mac mic, resamples to the deck format, transcribes):
```bash
say -o /tmp/say.aiff "hello deck this is a transcription test"
ffmpeg -y -i /tmp/say.aiff -ar 16000 -ac 1 -sample_fmt s16 /tmp/deck.wav
deck-stt < /tmp/deck.wav
```
Expected: prints text close to "hello deck this is a transcription test". (If `ffmpeg` is absent: `brew install ffmpeg`.)

- [ ] **Step 5: Commit**

```bash
git add tools/deck-stt
git commit -m "feat(audio): deck-stt mac helper (stdin WAV -> whisper.cpp -> text)"
```

---

### Task 2: ES7210 detection + I2C init

**Files:**
- Modify: `lib/deck_core/audio.cpp` (add ES7210 I2C helpers + init; near the ES8311 block ~line 41)
- Modify: `lib/deck_core/deck_core_internal.h:39` (add `#define ES7210_ADDR 0x40` next to `ES8311_ADDR`)
- Modify: `lib/deck_core/deck_core.h` (declare `bool audio_capture_available();` in the audio section ~line 109)

**Interfaces:**
- Produces: `bool deck::audio_capture_available()` — true iff ES7210 answered on I2C. `static bool es7210_init_input(uint32_t sr)` inside audio.cpp.

- [ ] **Step 1: Add the address + declarations**

In `deck_core_internal.h`, after `#define ES8311_ADDR  0x18`:
```cpp
#define ES7210_ADDR  0x40   // 4-ch ADC (mics); fallback 0x42
```
In `deck_core.h` audio section:
```cpp
bool audio_capture_available();    // ES7210 detected & inited
```

- [ ] **Step 2: Add I2C register helpers + a detect probe**

In `audio.cpp`, mirroring the existing `es8311_w/es8311_r`:
```cpp
static uint8_t es7210_addr = ES7210_ADDR;
static bool es7210_w(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(es7210_addr);
  Wire.write(reg); Wire.write(val);
  return Wire.endTransmission() == 0;
}
static bool es7210_present() {
  Wire.beginTransmission(ES7210_ADDR);
  if (Wire.endTransmission() == 0) { es7210_addr = ES7210_ADDR; return true; }
  Wire.beginTransmission(0x42);
  if (Wire.endTransmission() == 0) { es7210_addr = 0x42; return true; }
  return false;
}
```

- [ ] **Step 3: Port the ES7210 init sequence from the vendor reference**

Write `static bool es7210_init_input(uint32_t sr)`. Copy the exact register table from Waveshare's `esp_codec_dev` es7210 driver (repo `waveshareteam/ESP32-S3-RLCD-4.2`, component `esp_codec_dev/device/es7210`), configured for: I2S slave, 16 kHz, 16-bit, 2 mics active (MIC1+MIC2), mixed to the TDM/I2S data the ESP reads on DIN. Keep the writes in the reference's order; do not reorder. Gate every write through `es7210_w(...)` and AND the results into `ok`. Return `ok`. Do NOT invent values — if the reference is unavailable at implementation time, stop and fetch it.

- [ ] **Step 4: Wire detect into the public API**

Add a file-scope `static bool cap_available = false;` and set it where audio initializes (in the existing `audio_begin`/first-use path, alongside the ES8311 detect):
```cpp
bool deck::audio_capture_available() { return cap_available; }
```
Set `cap_available = es7210_present();` during audio init and log it:
```cpp
Serial.printf("[audio] ES7210 %s\n", cap_available ? "detected" : "not found");
```

- [ ] **Step 5: Build**

Run: `pio run -e rlcd-deck`
Expected: `[SUCCESS]`.

- [ ] **Step 6: On-device verify (needs user permission to flash)**

Ask the user to flash, then read serial:
```bash
pio run -e rlcd-deck -t upload --upload-port /dev/cu.usbmodemNNN
stty -f /dev/cu.usbmodemNNN 115200 raw -echo && cat /dev/cu.usbmodemNNN
```
Expected: `[audio] ES7210 detected`. (Close `cat`/`screen` before any later flash.)

- [ ] **Step 7: Commit**

```bash
git add lib/deck_core/audio.cpp lib/deck_core/deck_core.h lib/deck_core/deck_core_internal.h
git commit -m "feat(audio): detect + init ES7210 mic ADC (I2C 0x40)"
```

---

### Task 3: I2S RX (full-duplex) + capture API

**Files:**
- Modify: `lib/deck_core/audio.cpp` (extend I2S config to TX|RX; add capture buffer + API)
- Modify: `lib/deck_core/deck_core.h` (declare capture API)

**Interfaces:**
- Consumes: `es7210_init_input`, `cap_available` (Task 2); existing `i2s_tx_begin`, `AUDIO_SR`, `I2S_NUM_0`.
- Produces:
  ```cpp
  bool   deck::audio_capture_start();               // begin recording into PSRAM
  bool   deck::audio_capture_active();
  size_t deck::audio_capture_stop();                // stop; returns #samples captured
  size_t deck::audio_captured_samples();            // samples currently held
  const int16_t* deck::audio_capture_data();        // pointer to captured PCM (mono)
  ```

- [ ] **Step 1: Declare the API in deck_core.h**

In the audio section:
```cpp
bool   audio_capture_start();
bool   audio_capture_active();
size_t audio_capture_stop();
size_t audio_captured_samples();
const int16_t* audio_capture_data();
```

- [ ] **Step 2: Switch I2S to full-duplex + set DIN pin**

In `i2s_tx_begin()` (audio.cpp ~line 152/169) change the mode and pin:
```cpp
cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX | I2S_MODE_RX);
...
pins.data_in_num  = I2S_DIN_PIN;   // was I2S_PIN_NO_CHANGE
```
Leave MCLK/BCLK/WS/DOUT unchanged. This keeps TX (beep) working and adds RX.

- [ ] **Step 3: Add the capture buffer + task**

Add a PSRAM ring/linear buffer (cap 30 s → `CAP_MAX = 16000*30` samples). Allocate lazily with `ps_malloc`/`heap_caps_malloc(..., MALLOC_CAP_SPIRAM)`. Add a FreeRTOS reader task (or reuse the audio task) that, while `capturing`, calls `i2s_read(I2S_NUM_0, ...)`, extracts the mono channel, and appends `int16_t` samples until stop or `CAP_MAX`:
```cpp
static int16_t* cap_buf = nullptr;
static volatile size_t cap_len = 0;
static volatile bool capturing = false;
static const size_t CAP_MAX = 16000 * 30;
// i2s_read yields interleaved frames; take channel 0 (mic mix). Convert the
// 32-bit slot to int16 if the RX slot width is 32-bit (ES7210 TDM); verify slot
// width against es7210_init_input and adjust the shift.
```
On first `audio_capture_start()`: lazy `es7210_init_input(AUDIO_SR)`, ensure I2S is up, allocate `cap_buf`, `cap_len=0`, `capturing=true`. Suppress beep output while `capturing` (guard the TX path: if `capturing`, drop `audio_notify/beep`). `audio_capture_stop()` sets `capturing=false` and returns `cap_len`.

- [ ] **Step 4: Add a serial RMS diagnostic (temporary, for this task's test)**

In `audio_capture_stop()`, compute and log RMS so we can confirm the mic produces signal:
```cpp
double sum = 0; for (size_t i=0;i<cap_len;i++){ double s=cap_buf[i]; sum+=s*s; }
Serial.printf("[audio] captured %u samples, rms=%.1f\n",
              (unsigned)cap_len, cap_len? sqrt(sum/cap_len):0.0);
```

- [ ] **Step 5: Build**

Run: `pio run -e rlcd-deck`
Expected: `[SUCCESS]`.

- [ ] **Step 6: On-device verify (temporary trigger)**

Temporarily wire a key or reuse Settings→Sound→Test to call `audio_capture_start()`, wait ~3 s, `audio_capture_stop()`. Flash (with permission) and read serial while speaking/tapping the mic:
Expected: `captured ~48000 samples, rms=<high while speaking, low in silence>`. Silence → low RMS; speech/tap → clearly higher RMS. Remove the temporary trigger before commit (or keep behind a debug flag).

- [ ] **Step 7: Commit**

```bash
git add lib/deck_core/audio.cpp lib/deck_core/deck_core.h
git commit -m "feat(audio): I2S RX full-duplex + mic capture API (PSRAM buffer)"
```

---

## Phase 3b — App + transport + shell integration

### Task 4: deck_core SSH bridge (opaque session + shell input)

**Files:**
- Modify: `lib/deck_core/deck_core.h` (declare bridge API)
- Create: `lib/deck_core/ssh_bridge.cpp` (tiny holder; no libssh include)
- Modify: `lib/deck_core/core_main.cpp` if a registration hook is needed (else none)
- Modify: `../app-ssh/src/app_ssh.cpp` (publish/clear the session; implement shell input)
- Modify: `docs/apps-architecture.md` (document the new border)

**Interfaces:**
- Produces:
  ```cpp
  void  deck::ssh_set_active_session(void* s);  // app-ssh calls on connect/disconnect (nullptr clears)
  void* deck::ssh_active_session();             // app-audio-stt reads (nullptr = no session)
  void  deck::ssh_send_input(const char* s, size_t n); // write to the live shell channel
  ```
- Consumes: app-ssh's `cur_session` / `cur_channel` (Task references [app_ssh.cpp:478](../app-ssh/src/app_ssh.cpp:478)).

- [ ] **Step 1: Declare the bridge in deck_core.h**

In `namespace deck`:
```cpp
// ---- ssh bridge (opaque; deck_core stays libssh-agnostic) ----
void  ssh_set_active_session(void* s);
void* ssh_active_session();
void  ssh_send_input(const char* s, size_t n);
```

- [ ] **Step 2: Implement the holder in deck_core**

Create `lib/deck_core/ssh_bridge.cpp`:
```cpp
#include "deck_core.h"
namespace {
  void* g_ssh_session = nullptr;
  void (*g_send_input)(const char*, size_t) = nullptr;
}
namespace deck {
  void  ssh_set_active_session(void* s) { g_ssh_session = s; }
  void* ssh_active_session() { return g_ssh_session; }
  void  ssh_send_input(const char* s, size_t n) { if (g_send_input) g_send_input(s, n); }
  // app-ssh installs the writer at startup:
  void  ssh_register_input_writer(void (*fn)(const char*, size_t)) { g_send_input = fn; }
}
```
Add `void ssh_register_input_writer(void (*)(const char*, size_t));` to `deck_core.h` (in `namespace deck`).

- [ ] **Step 3: Publish the session + writer from app-ssh**

In `app_ssh.cpp`, where `cur_session`/`cur_channel` are set/cleared (session task around [app_ssh.cpp:528-618](../app-ssh/src/app_ssh.cpp:528)):
- After a successful connect: `deck::ssh_set_active_session((void*)cur_session);`
- On disconnect/cleanup: `deck::ssh_set_active_session(nullptr);`
- Add and register a writer:
```cpp
static void ssh_write_shell(const char* s, size_t n) {
  if (cur_channel) ssh_channel_write(cur_channel, s, n);
}
```
Register it once at app enter/init: `deck::ssh_register_input_writer(ssh_write_shell);`

- [ ] **Step 4: Build**

Run: `pio run -e rlcd-deck`
Expected: `[SUCCESS]` (deck_core.h has no libssh include; app-ssh unchanged behavior).

- [ ] **Step 5: On-device verify**

Flash (with permission). Connect an SSH session; add a temporary `Serial.printf("[ssh] active=%p\n", deck::ssh_active_session());` on connect. Expected: non-null after connect, null after exit. Remove the temp log before commit.

- [ ] **Step 6: Document the border + commit**

Add a short section to `docs/apps-architecture.md` describing `ssh_active_session/ssh_send_input` as the sanctioned way for other apps to reach the live SSH session.
```bash
git add lib/deck_core/ssh_bridge.cpp lib/deck_core/deck_core.h docs/apps-architecture.md
git -C ../app-ssh add src/app_ssh.cpp
git commit -m "feat(core): opaque SSH-session bridge for cross-app access"
git -C ../app-ssh commit -m "feat(ssh): publish active session + shell-input writer to deck_core"
```

---

### Task 5: `app-audio-stt` skeleton + toggle-record UI

**Files:**
- Create: new git repo `../app-audio-stt/` with `src/app_audio_stt.cpp`, `library.json` (mirror `../app-ssh` layout)
- Modify: `platformio.ini:49` (add `symlink://../app-audio-stt`)

**Interfaces:**
- Consumes: `deck::audio_capture_start/stop/active/captured_samples` (Task 3), `deck::ssh_active_session` (Task 4), `App`/`REGISTER_APP`, `deck::u8g2`, `deck::request_render`, `deck::draw_status_bar`.
- Produces: a launcher entry "Voice" that records on toggle.

- [ ] **Step 1: Scaffold the repo**

Copy the structure of `../app-btkbd` (smallest app) into `../app-audio-stt`: `library.json`, `src/`. `git init`, first commit the empty scaffold.

- [ ] **Step 2: Write the app with a toggle-record state machine**

`src/app_audio_stt.cpp`:
```cpp
#include <deck_core.h>
#include <Arduino.h>
namespace {
enum St { IDLE, REC, WORKING, PREVIEW };
St st = IDLE;
uint32_t rec_start = 0;
char status[64] = "";

void enter() { st = IDLE; status[0]=0; }

bool handle_key(uint8_t k) {
  if (k == deck::CK_ESC || k == 0x1B) {           // see key codes in deck_core
    if (st == REC) { deck::audio_capture_stop(); st = IDLE; return true; }
    return false;                                  // exit app
  }
  if (k == deck::KEY_ENTER) {
    if (st == IDLE) {
      if (!deck::audio_capture_available()) { snprintf(status,sizeof status,"mic not detected"); return true; }
      if (!deck::ssh_active_session())      { snprintf(status,sizeof status,"no session, connect first"); return true; }
      deck::audio_capture_start(); st = REC; rec_start = millis(); return true;
    }
    if (st == REC) { size_t n = deck::audio_capture_stop(); st = WORKING;
                     snprintf(status,sizeof status,"captured %us", (unsigned)(n/16000)); return true; }
  }
  return true;
}

void render() {
  deck::draw_status_bar();
  auto* u = deck::u8g2;
  u->setFont(u8g2_font_7x14_tf);
  if (st == REC) { char t[32]; snprintf(t,sizeof t,"REC %us  [Enter]=stop",(millis()-rec_start)/1000); u->drawStr(deck::LEFT_PAD, 40, t); }
  else           { u->drawStr(deck::LEFT_PAD, 40, "[Enter]=record"); }
  if (status[0]) u->drawStr(deck::LEFT_PAD, 60, status);
}
}
App app_audio_stt = { "Voice", "speech to text", 0xf130 /* mic glyph */, 40,
                      enter, handle_key, render };
REGISTER_APP(app_audio_stt)
```
(Confirm `CK_ESC`/`KEY_ENTER` names and a valid mic nerd glyph in `deck_core.h`/`nerd_font_15`; pick a codepoint present in the font's E0A0..E0BE / F000..F2EB ranges.)

- [ ] **Step 3: Register in the build**

Add to `platformio.ini` `lib_deps`:
```
    symlink://../app-audio-stt
```
Confirm `lib_archive = no` is present.

- [ ] **Step 4: Build**

Run: `pio run -e rlcd-deck`
Expected: `[SUCCESS]`.

- [ ] **Step 5: On-device verify**

Flash (with permission). Expected: "Voice" appears in the launcher; entering it shows `[Enter]=record`; with no session → Enter shows "no session, connect first"; with a session → Enter starts `REC Ns` counting, Enter again → "captured Ns"; Esc exits.

- [ ] **Step 6: Commit**

```bash
git -C ../app-audio-stt add -A && git -C ../app-audio-stt commit -m "feat: app-audio-stt skeleton with toggle-record UI"
git add platformio.ini && git commit -m "build: register app-audio-stt"
```

---

### Task 6: WAV assembly + exec-channel transport to deck-stt

**Files:**
- Modify: `../app-audio-stt/src/app_audio_stt.cpp` (WAV builder + exec channel)
- Modify: `../app-audio-stt/library.json` if a libssh dep declaration is needed (mirror app-ssh)

**Interfaces:**
- Consumes: `deck::audio_capture_data()`, `deck::audio_captured_samples()` (Task 3); `deck::ssh_active_session()` (Task 4); libssh `ssh_channel_*`.
- Produces: `static bool stt_transcribe(char* out, size_t out_cap)` — opens a 2nd channel, execs `deck-stt`, streams the WAV, fills `out` with the transcript; returns success.

- [ ] **Step 1: WAV header builder**

Add:
```cpp
// 44-byte canonical WAV header for mono/16k/16-bit, data_len bytes of PCM.
static void wav_header(uint8_t h[44], uint32_t data_len) {
  uint32_t sr=16000, br=sr*2; uint16_t ch=1, bps=16, ba=2;
  memcpy(h,"RIFF",4); uint32_t rl=36+data_len; memcpy(h+4,&rl,4); memcpy(h+8,"WAVE",4);
  memcpy(h+12,"fmt ",4); uint32_t f16=16; memcpy(h+16,&f16,4); uint16_t pcm=1;
  memcpy(h+20,&pcm,2); memcpy(h+22,&ch,2); memcpy(h+24,&sr,4); memcpy(h+28,&br,4);
  memcpy(h+34,&ba,2); memcpy(h+32,&bps,2)/*wrong-order guard*/;
  memcpy(h+36,"data",4); memcpy(h+40,&data_len,4);
}
```
(Fix byte offsets per the WAV spec: fmt block at 16, num_channels@22, sample_rate@24, byte_rate@28, block_align@32, bits_per_sample@34, "data"@36, data_len@40. Verify the produced 44 bytes against a known-good WAV with `xxd`.)

- [ ] **Step 2: Exec-channel transcription**

Add:
```cpp
#include <libssh/libssh.h>
static bool stt_transcribe(char* out, size_t out_cap) {
  ssh_session s = (ssh_session)deck::ssh_active_session();
  if (!s) return false;
  ssh_channel c = ssh_channel_new(s);
  if (!c || ssh_channel_open_session(c) != SSH_OK) { if(c) ssh_channel_free(c); return false; }
  if (ssh_channel_request_exec(c, "deck-stt") != SSH_OK) { ssh_channel_close(c); ssh_channel_free(c); return false; }
  const int16_t* pcm = deck::audio_capture_data();
  uint32_t n = deck::audio_captured_samples();
  uint32_t data_len = n * 2;
  uint8_t hdr[44]; wav_header(hdr, data_len);
  ssh_channel_write(c, hdr, 44);
  // stream PCM in chunks
  const uint8_t* p = (const uint8_t*)pcm; uint32_t left = data_len;
  while (left) { uint32_t k = left > 4096 ? 4096 : left; ssh_channel_write(c, p, k); p += k; left -= k; }
  ssh_channel_send_eof(c);                       // signal end of stdin so deck-stt's `cat` returns
  // read transcript
  size_t o = 0; char buf[256];
  for (;;) {
    int r = ssh_channel_read_timeout(c, buf, sizeof buf, 0, 15000);
    if (r <= 0) break;
    for (int i=0;i<r && o<out_cap-1;i++) out[o++] = buf[i];
  }
  out[o] = 0;
  // trim trailing newline
  while (o && (out[o-1]=='\n'||out[o-1]=='\r')) out[--o]=0;
  ssh_channel_close(c); ssh_channel_free(c);
  return o > 0;
}
```
Wire it into `handle_key`: after `audio_capture_stop()` in the REC→WORKING transition, call `stt_transcribe`; on success set `st = PREVIEW` and store the text; on failure set status to the error.

- [ ] **Step 3: Build**

Run: `pio run -e rlcd-deck`
Expected: `[SUCCESS]`.

- [ ] **Step 4: On-device verify**

Flash (with permission). Connect SSH. Enter Voice → record a sentence → stop. Expected: after a short delay the recognized text appears on screen (PREVIEW). Verify against what was spoken. If empty: check `~/.local/bin/deck-stt` is on the non-interactive `PATH` (Task 1 Step 3) and test `echo | ssh <host> deck-stt` from the Mac.

- [ ] **Step 5: Commit**

```bash
git -C ../app-audio-stt add -A
git -C ../app-audio-stt commit -m "feat: stream WAV over exec channel to deck-stt, receive transcript"
```

---

### Task 7: Preview + insert into shell

**Files:**
- Modify: `../app-audio-stt/src/app_audio_stt.cpp` (PREVIEW state: Enter inserts, Esc cancels)

**Interfaces:**
- Consumes: `deck::ssh_send_input(const char*, size_t)` (Task 4); the stored transcript from Task 6.

- [ ] **Step 1: Render the preview**

In `render()`, add the `PREVIEW` case: word-wrap the transcript across the screen width (use `deck::COL_W`/`deck::SCREEN_W`), and a hint line `[Enter]=insert  [Esc]=cancel`.

- [ ] **Step 2: Handle preview keys**

In `handle_key`, add:
```cpp
if (st == PREVIEW) {
  if (k == deck::KEY_ENTER) { deck::ssh_send_input(transcript, strlen(transcript)); st = IDLE; status[0]=0; return true; }
  if (k == deck::CK_ESC || k == 0x1B) { st = IDLE; status[0]=0; return true; }
  return true;
}
```
(Do not append a newline — let the user press Enter in the shell themselves, so the inserted text is reviewable in the shell/`claude` prompt before submit. If the user prefers auto-submit, append `"\n"` — decide during verify.)

- [ ] **Step 3: Build**

Run: `pio run -e rlcd-deck`
Expected: `[SUCCESS]`.

- [ ] **Step 4: On-device verify (full cycle)**

Flash (with permission). Connect SSH to a shell (or `claude`). Voice → record "list files in the current directory" → stop → preview shows text → Enter → the text appears at the shell prompt. Esc on preview → discards, back to IDLE. Enter with a live `claude` prompt → text lands in the prompt input.

- [ ] **Step 5: Commit**

```bash
git -C ../app-audio-stt add -A
git -C ../app-audio-stt commit -m "feat: preview transcript and insert into SSH shell on confirm"
```

---

## Self-Review notes (author)

- **Spec coverage:** input HAL (Tasks 2–3), STT-on-Mac helper (Task 1), exec-channel transport (Task 6), toggle trigger (Task 5), both destinations = screen preview + shell insert (Task 7), session dependency guard (Task 5 Step 2), error handling: mic-not-detected (Task 5), no-session (Task 5), deck-stt failure (Task 6 Step 2 return false → status). Phasing 3a/3b preserved. Power/idle: mic only during REC (Task 5 state machine) — covered by capture lazy-init (Task 3).
- **Known verify-time decisions (not placeholders):** exact ES7210 register table (copied from cited vendor ref — Task 2 Step 3); I2S RX slot width int32→int16 shift (Task 3 Step 3); WAV byte offsets validated with `xxd` (Task 6 Step 1); auto-submit newline or not (Task 7 Step 2). Each names the concrete check.
- **Type consistency:** capture API names identical across Task 3 (def) and Tasks 5/6 (use): `audio_capture_start/stop/active/available/captured_samples/capture_data`. Bridge names identical across Task 4 (def) and Tasks 5/6 (use): `ssh_active_session/ssh_send_input`.
