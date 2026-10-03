#include "deck_core_internal.h"
#include <Preferences.h>
#include <Wire.h>
#include "driver/i2s.h"   // core 2.0.17 / IDF 4.4 legacy API
#include <esp_heap_caps.h> // PSRAM alloc for the mic capture buffer
#include <math.h>          // sinf/expf for the marimba-pluck voice
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

bool audio_ok = false;
static bool  a_enabled = true;
static int   a_volume  = 70;   // 0..100

// --- Playback queue + dedicated task (keeps callers non-blocking) ---
struct ToneReq { int freq; int ms; };
static QueueHandle_t audio_q = nullptr;
static void play_tone(int freq_hz, int ms);   // fwd decl: defined below, run only from audio_task
static void i2s_tx_begin();                    // fwd decl: MCLK must run before ES8311 clock config

// Boot-time mic self-test streaming RMS (kept behind a flag for future RX
// debugging). Confirmed the ES7210 RX path on hardware; off in normal builds.
#define AUDIO_MIC_SELFTEST 0
#if AUDIO_MIC_SELFTEST
static void mic_selftest();
#endif

static void audio_task(void *) {
  ToneReq r;
  for (;;) {
    if (xQueueReceive(audio_q, &r, portMAX_DELAY) == pdTRUE) {
      play_tone(r.freq, r.ms);
    }
  }
}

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

// --- ES8311 I2C register helpers ---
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

// --- ES7210 mic ADC (input path) ---
static uint8_t es7210_addr  = ES7210_ADDR;   // resolved by es7210_present()
static bool    cap_available = false;         // ES7210 answered on I2C

static bool es7210_w(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(es7210_addr);
  Wire.write(reg); Wire.write(val);
  return Wire.endTransmission() == 0;
}
// Probe the I2C bus for the ES7210 at its two possible addresses (0x40, 0x42).
static bool es7210_present() {
  for (uint8_t a : { (uint8_t)ES7210_ADDR, (uint8_t)0x42 }) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { es7210_addr = a; return true; }
  }
  return false;
}

// ES7210 input init for 16 kHz / 16-bit, MIC1+MIC2 -> 2-channel I2S. Register
// values ported verbatim from Espressif's esp-bsp es7210 driver
// (es7210_config_codec), specialized to our fixed clocking: MCLK = 256*fs =
// 4.096 MHz (coeff row {4096000,16000: osr=0x20, adc_div=1, dll=1, doubler=1,
// lrck_h=1, lrck_l=0} -> REG02 = adc_div | doubler<<6 | dll<<7 = 0xC1). Format is
// LEFT-JUSTIFIED (0x01) to match the ESP I2S port's STAND_MSB framing shared with
// the ES8311 TX path; SDP1 = fmt(0x01) | 16-bit(0x60) = 0x61.
static bool es7210_init_input(uint32_t sr) {
  bool ok = true;
  ok &= es7210_w(0x00, 0xFF);   // reset
  ok &= es7210_w(0x00, 0x32);
  ok &= es7210_w(0x09, 0x30);   // init-time / power-up periods
  ok &= es7210_w(0x0A, 0x30);
  ok &= es7210_w(0x23, 0x2A);   // ADC12/34 HPF
  ok &= es7210_w(0x22, 0x0A);
  ok &= es7210_w(0x21, 0x2A);
  ok &= es7210_w(0x20, 0x0A);
  ok &= es7210_w(0x11, 0x61);   // SDP1: left-justified + 16-bit
  ok &= es7210_w(0x12, 0x00);   // SDP2: non-TDM
  ok &= es7210_w(0x40, 0xC3);   // analog power / VMID
  ok &= es7210_w(0x41, 0x70);   // MIC12 bias 2.87V
  ok &= es7210_w(0x42, 0x70);   // MIC34 bias
  ok &= es7210_w(0x43, 0x1A);   // MIC1 gain 30dB (0x0A | 0x10)
  ok &= es7210_w(0x44, 0x1A);   // MIC2 gain
  ok &= es7210_w(0x45, 0x1A);   // MIC3 gain
  ok &= es7210_w(0x46, 0x1A);   // MIC4 gain
  ok &= es7210_w(0x47, 0x08);   // MIC1 power on
  ok &= es7210_w(0x48, 0x08);   // MIC2
  ok &= es7210_w(0x49, 0x08);   // MIC3
  ok &= es7210_w(0x4A, 0x08);   // MIC4
  ok &= es7210_w(0x07, 0x20);   // OSR
  ok &= es7210_w(0x02, 0xC1);   // adc_div=1 | doubler | dll (16k @ 4.096MHz)
  ok &= es7210_w(0x04, 0x01);   // LRCK divh
  ok &= es7210_w(0x05, 0x00);   // LRCK divl
  ok &= es7210_w(0x06, 0x04);   // power down DLL
  ok &= es7210_w(0x4B, 0x0F);   // MIC12 bias & ADC & PGA power
  ok &= es7210_w(0x4C, 0x0F);   // MIC34
  ok &= es7210_w(0x00, 0x71);   // enable
  ok &= es7210_w(0x00, 0x41);
  (void)sr;                     // fixed 16 kHz clocking above
  return ok;
}

// --- Mic capture buffer (mono 16-bit into PSRAM) ---
static const size_t CAP_MAX   = 16000 * 30;   // 30 s cap
static int16_t*     cap_buf   = nullptr;
static volatile size_t cap_len = 0;
static volatile bool capturing = false;       // also gates beep output (shared I2S)
static bool         es7210_inited = false;
static TaskHandle_t cap_task_h = nullptr;

// ES8311 DAC-output init — external MCLK on GPIO16, MCLK = 256 x fs, 16-bit
// standard I2S. Register VALUES from Waveshare's esp_codec_dev es8311 driver,
// but ORDERED to match ESPHome's working es8311 component: assert reset FIRST,
// configure clock/format/enable, and write REG00 power-on (0x80) LAST. Earlier
// the codec was powered on (0x80) mid-sequence before clocks were set, which
// left it unlocked -> silence.
static bool es8311_init_output(uint32_t sample_rate) {
  (void)sample_rate;
  bool ok = true;

  // --- es8311_open(): slave, use_mclk=true, no_dac_ref=false ---
  ok &= es8311_w(0x44, 0x08);   // I2C noise immunity
  ok &= es8311_w(0x44, 0x08);   // written twice for reliability (per driver)
  ok &= es8311_w(0x01, 0x30);
  ok &= es8311_w(0x02, 0x00);
  ok &= es8311_w(0x03, 0x10);
  ok &= es8311_w(0x16, 0x24);
  ok &= es8311_w(0x04, 0x10);
  ok &= es8311_w(0x05, 0x00);
  ok &= es8311_w(0x0B, 0x00);
  ok &= es8311_w(0x0C, 0x00);
  ok &= es8311_w(0x10, 0x1F);
  ok &= es8311_w(0x11, 0x7F);
  ok &= es8311_w(0x00, 0x80);   // power up (slave: bit6=0)
  ok &= es8311_w(0x01, 0x3F);   // KEY: use_mclk clock source = 0x3F (was 0x30)
  ok &= es8311_w(0x06, 0x00);   // sclk not inverted (clear bit5)
  ok &= es8311_w(0x13, 0x10);
  ok &= es8311_w(0x1B, 0x0A);
  ok &= es8311_w(0x1C, 0x6A);
  ok &= es8311_w(0x44, 0x58);   // internal reference (ADCL + DACR)

  // --- set_fs(): set_bits(16) + config_fmt(NORMAL) + config_sample(16k) ---
  ok &= es8311_w(0x09, 0x0C);   // SDPIN: 16-bit, I2S normal
  ok &= es8311_w(0x0A, 0x0C);   // SDPOUT: 16-bit, I2S normal
  // coeff {mclk=4.096M, rate=16k}: pre_div1 pre_multi1 adc/dac_div1 fs0 lrck 0/0xff bclk_div4 adc_osr10 dac_osr20
  ok &= es8311_w(0x02, 0x00);
  ok &= es8311_w(0x05, 0x00);
  ok &= es8311_w(0x03, 0x10);
  ok &= es8311_w(0x04, 0x20);
  ok &= es8311_w(0x07, 0x00);
  ok &= es8311_w(0x08, 0xFF);
  ok &= es8311_w(0x06, 0x03);   // bclk_div=4

  // --- es8311_start() (DAC mode): unmute DAC SDP, enable output path ---
  ok &= es8311_w(0x00, 0x80);   // slave
  ok &= es8311_w(0x01, 0x3F);   // KEY: use_mclk again
  ok &= es8311_w(0x09, 0x0C);   // DAC SDP bit6=0 (unmuted)
  ok &= es8311_w(0x0A, 0x4C);   // ADC SDP bit6=1 (adc muted, DAC-only)
  ok &= es8311_w(0x17, 0xBF);
  ok &= es8311_w(0x0E, 0x02);
  ok &= es8311_w(0x12, 0x00);
  ok &= es8311_w(0x14, 0x1A);
  ok &= es8311_w(0x0D, 0x01);
  ok &= es8311_w(0x15, 0x40);
  ok &= es8311_w(0x37, 0x08);
  ok &= es8311_w(0x45, 0x00);

  // --- unmute DAC (set_mute false: REG31 bits[6:5]=0) + volume ---
  ok &= es8311_w(0x31, 0x00);   // DAC unmuted
  ok &= es8311_w(0x32, 0xBF);   // ~0 dB

  return ok;
}

void audio_begin() {
  audio_cfg_load();
  pinMode(PA_EN_PIN, OUTPUT);
  digitalWrite(PA_EN_PIN, LOW);          // amp off until we play
  // ES8311's clock manager must see MCLK while its clock registers are written,
  // so bring up I2S (MCLK on GPIO16) BEFORE configuring the codec. Keeping I2S
  // running continuously also avoids re-lock glitches on each beep.
  i2s_tx_begin();
  delay(50);                             // let MCLK/APLL settle before codec config
  if (es8311_r(0xFD) < 0 && es8311_r(0x00) < 0) {  // any ACK from 0x18?
    Serial.println("[audio] ES8311 not found on I2C 0x18");
    audio_ok = false;
    return;
  }
  audio_ok = es8311_init_output(16000);
  Serial.printf("[audio] ES8311 init %s\r\n", audio_ok ? "OK" : "FAILED");
  cap_available = es7210_present();
  Serial.printf("[audio] ES7210 %s\r\n",
                cap_available ? "detected" : "not found");
  if (audio_ok) {
    audio_q = xQueueCreate(4, sizeof(ToneReq));
    xTaskCreate(audio_task, "audio", 4096, nullptr, 1, nullptr);
  }
#if AUDIO_MIC_SELFTEST
  mic_selftest();
#endif
}

// --- I2S TX (legacy IDF driver, matches ES8311 external-MCLK config above) ---
#define AUDIO_SR 16000
static bool i2s_up = false;

static void i2s_tx_begin() {
  if (i2s_up) return;
  i2s_config_t cfg = {};
  // Matches the PROVEN factory firmware (ESP-IDF/i2s_std): 32-bit slots, STEREO,
  // MSB/left-justified, APLL, MCLK 256x -> BCLK = 32*2*16k = 1.024 MHz = MCLK/4
  // (ES8311 coeff bclk_div=4). Codec stays ES_I2S_NORMAL (REG09=0x0C), as the
  // factory does. 16-bit audio rides MSB-justified in the 32-bit slots.
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX | I2S_MODE_RX);  // full-duplex: TX=ES8311, RX=ES7210
  cfg.sample_rate = AUDIO_SR;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;      // 32-bit slots
  cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;     // STEREO (2 slots)
  cfg.communication_format = I2S_COMM_FORMAT_STAND_MSB; // MSB / left-justified
  cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  cfg.dma_buf_count = 4;
  cfg.dma_buf_len = 256;
  cfg.use_apll = true;                                 // clean MCLK (factory uses APLL)
  cfg.tx_desc_auto_clear = true;
  cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;            // 256 x fs = 4.096 MHz @ 16kHz
  if (i2s_driver_install(I2S_NUM_0, &cfg, 0, NULL) != ESP_OK) { Serial.println("[audio] i2s install fail"); return; }
  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_MCLK_PIN;
  pins.bck_io_num = I2S_BCLK_PIN;
  pins.ws_io_num  = I2S_WS_PIN;
  pins.data_out_num = I2S_DOUT_PIN;
  pins.data_in_num  = I2S_DIN_PIN;   // <- ES7210 (mics), full-duplex
  i2s_set_pin(I2S_NUM_0, &pins);
  i2s_up = true;
}

// --- Square-wave tone generator, blocking, with PA gating + PCM-amplitude volume ---
#define PA_TAIL_MS 30

// Marimba-pluck voice: a sine fundamental with a touch of the 4th harmonic
// (two octaves up — the timbre that reads as "wooden mallet"), shaped by a
// short attack (kills the on-click) and an exponential decay (percussive, so
// the note plucks and rings down instead of buzzing at full level). Replaces
// the old full-amplitude square wave.
static void play_tone(int freq_hz, int ms) {
  if (!audio_ok || freq_hz <= 0 || ms <= 0) return;
  i2s_tx_begin();
  if (!i2s_up) return;
  digitalWrite(PA_EN_PIN, HIGH);                       // amp on
  delay(2);                                            // let PA settle (reduce pop)

  const float amp0   = 0x3FFF * (a_volume / 100.0f);   // peak amplitude (volume)
  const float w      = 2.0f * (float)M_PI * freq_hz / AUDIO_SR;  // rad/frame
  const int   total  = (AUDIO_SR * ms) / 1000;         // total frames
  const float attack = AUDIO_SR * 0.003f;              // 3ms attack ramp
  const float tau    = (float)total / 4.0f;            // ~4 time-constants over the note
  int32_t buf[128 * 2];                                // 128 stereo frames: L,R, 32-bit slots
  int n = 0;
  while (n < total) {
    int f = 0;
    for (; f < 128 && n < total; f++, n++) {
      float s   = sinf(w * n) + 0.12f * sinf(4.0f * w * n);   // fundamental + 4th harmonic
      s        *= (1.0f / 1.12f);                             // normalize back to <= 1
      float env = expf(-(float)n / tau);                      // percussive decay
      if (n < attack) env *= (float)n / attack;               // short attack (anti-click)
      int16_t v = (int16_t)(amp0 * env * s);
      int32_t sample = (int32_t)v << 16;                      // 16-bit MSB-justified
      buf[f * 2] = sample; buf[f * 2 + 1] = sample;           // same sample to L + R
    }
    size_t wrote = 0;
    i2s_write(I2S_NUM_0, buf, f * 2 * sizeof(int32_t), &wrote, portMAX_DELAY);
  }
  // i2s_write returns once samples are queued to DMA, but the DMA is still
  // clocking them out. Wait for that buffered tail (dma_buf_count*dma_buf_len
  // frames) to actually play BEFORE zeroing/muting — otherwise a short tone is
  // wiped while still in the DMA buffers and nothing reaches the speaker.
  delay(80);   // ~64ms DMA tail (4 x 256 frames @ 16kHz) + margin
  i2s_zero_dma_buffer(I2S_NUM_0);
  delay(PA_TAIL_MS);
  digitalWrite(PA_EN_PIN, LOW);                        // amp off
}

struct ToneSpec { int freq; int ms; };
// Marimba plucks: ms is the ring-down length (the exp envelope makes the tail
// fade, so longer = more resonant, not louder). Pitched so the three notes
// read distinctly: BELL mid, CONNECT bright/high, ERROR low.
static const ToneSpec NOTIFY_TONES[] = {
  { 1175, 260 },  // NOTIFY_BELL    — D6
  { 1568, 240 },  // NOTIFY_CONNECT — G6, brighter
  {  440, 320 },  // NOTIFY_ERROR   — A4, low + longer
};

// --- Non-blocking enqueue with BEL debounce/coalescing ---
#define BELL_MIN_INTERVAL_MS 150
static uint32_t last_enqueue_ms = 0;

static void enqueue(int freq, int ms) {
  if (!a_enabled || !audio_ok || !audio_q) return;
  if (capturing) return;                    // don't drive TX while capturing on the shared port
  uint32_t now = millis();
  if (now - last_enqueue_ms < BELL_MIN_INTERVAL_MS) return;  // coalesce bursts
  last_enqueue_ms = now;
  ToneReq r = { freq, ms };
  xQueueSend(audio_q, &r, 0);   // timeout 0: never block caller, drop if full
}

// --- Mic capture task: drain I2S RX (32-bit stereo slots) -> mono int16 PSRAM ---
// Left slot (MIC1) is taken as the mono source; sample rides MSB-justified in the
// 32-bit slot (same arrangement as the TX path), so >>16 recovers the int16.
static void capture_task(void *) {
  static int32_t rbuf[256 * 2];   // 256 stereo frames
  while (capturing && cap_len < CAP_MAX) {
    size_t got = 0;
    if (i2s_read(I2S_NUM_0, rbuf, sizeof rbuf, &got, pdMS_TO_TICKS(100)) == ESP_OK) {
      size_t frames = got / (2 * sizeof(int32_t));
      for (size_t i = 0; i < frames && cap_len < CAP_MAX; i++)
        cap_buf[cap_len++] = (int16_t)(rbuf[i * 2] >> 16);
    }
  }
  capturing = false;
  cap_task_h = nullptr;
  vTaskDelete(nullptr);
}

#if AUDIO_MIC_SELFTEST
// Boot-time RX verification: init ES7210, then stream per-500ms RMS/min/max for
// ~8 s so a human can tap/speak into the mics and watch the level rise on serial.
static void mic_selftest() {
  if (!cap_available) { Serial.println("[mic] selftest skip (no ES7210)"); return; }
  bool ok = es7210_init_input(AUDIO_SR);
  es7210_inited = ok;
  Serial.printf("[mic] ES7210 init %s; streaming RMS ~8s — TAP/SPEAK into the mics\r\n",
                ok ? "OK" : "FAIL");
  static int32_t rbuf[256 * 2];
  for (int iter = 0; iter < 16; iter++) {
    double sum = 0; long n = 0; int32_t mn = 0, mx = 0;
    uint32_t t0 = millis();
    while (millis() - t0 < 500) {
      size_t got = 0;
      if (i2s_read(I2S_NUM_0, rbuf, sizeof rbuf, &got, pdMS_TO_TICKS(100)) == ESP_OK) {
        size_t frames = got / (2 * sizeof(int32_t));
        for (size_t i = 0; i < frames; i++) {
          int32_t s = rbuf[i * 2] >> 16;
          sum += (double)s * s; n++;
          if (s < mn) mn = s; if (s > mx) mx = s;
        }
      }
    }
    Serial.printf("[mic] rms=%.1f min=%ld max=%ld n=%ld\r\n",
                  n ? sqrt(sum / n) : 0.0, (long)mn, (long)mx, n);
  }
  Serial.println("[mic] selftest done");
}
#endif

namespace deck {
  void audio_beep(int f, int ms) { enqueue(f, ms); }
  void audio_notify(Notify n) {
    const ToneSpec &t = NOTIFY_TONES[(int)n];
    enqueue(t.freq, t.ms);
  }
  void audio_set_enabled(bool on) { a_enabled = on; audio_cfg_save(); }
  bool audio_enabled() { return a_enabled; }
  void audio_set_volume(int pct) { a_volume = pct < 0 ? 0 : (pct > 100 ? 100 : pct); audio_cfg_save(); }
  int  audio_volume() { return a_volume; }
  bool audio_available() { return audio_ok; }
  bool audio_capture_available() { return cap_available; }

  bool audio_capture_start() {
    if (!cap_available || capturing) return false;
    if (!cap_buf) {
      cap_buf = (int16_t *)heap_caps_malloc(CAP_MAX * sizeof(int16_t), MALLOC_CAP_SPIRAM);
      if (!cap_buf) { Serial.println("[audio] mic buffer alloc failed"); return false; }
    }
    if (!es7210_inited) {
      es7210_inited = es7210_init_input(AUDIO_SR);
      Serial.printf("[audio] ES7210 init %s\r\n", es7210_inited ? "OK" : "FAILED");
      if (!es7210_inited) return false;
    }
    i2s_zero_dma_buffer(I2S_NUM_0);          // drop stale RX
    cap_len = 0; capturing = true;
    xTaskCreate(capture_task, "mic", 4096, nullptr, 2, &cap_task_h);
    return true;
  }
  bool audio_capture_active() { return capturing; }
  size_t audio_capture_stop() {
    capturing = false;
    for (int i = 0; i < 40 && cap_task_h; i++) delay(5);   // let the task drain & exit
    double sum = 0; for (size_t i = 0; i < cap_len; i++) { double s = cap_buf[i]; sum += s * s; }
    Serial.printf("[audio] captured %u samples rms=%.1f\r\n",
                  (unsigned)cap_len, cap_len ? sqrt(sum / cap_len) : 0.0);
    return cap_len;
  }
  size_t audio_captured_samples() { return cap_len; }
  const int16_t *audio_capture_data() { return cap_buf; }
}
