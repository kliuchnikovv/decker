#pragma once
// deck_core — public API. This is the ONLY header apps should include.
// Everything except App/REGISTER_APP lives in namespace `deck`.

#include <Arduino.h>
#include <U8g2lib.h>
#include <Preferences.h>

// ---- app interface ----
enum class AppCategory : uint8_t {
  Apps   = 0,
  NetRF  = 1,
  Games  = 2,
  System = 3,
};

struct App {
  const char *name;
  const char *tagline;
  uint16_t    icon;      // nerd-font codepoint, 0 = none
  int         order;     // launcher sort key (ascending, ties broken by name)
  void (*enter)();
  bool (*handle_key)(uint8_t k);   // return false from an Esc handler to exit the app
  void (*render)();
  // Optional: called when the app is left (the user exits to the launcher).
  // Use it to release hardware the app claimed, so the next app (and the
  // status bar) see a clean machine. nullptr = nothing to undo. Existing
  // apps may omit it (the trailing field defaults to nullptr).
  void (*exit)();
  // Optional launcher category tab; existing apps default to Apps.
  AppCategory category = AppCategory::Apps;
  // Optional App Switcher hooks (Suspend/Resume in RAM/PSRAM). When null,
  // suspended apps simply skip enter() on resume, preserving static state.
  void (*suspend)() = nullptr;
  void (*resume)()  = nullptr;
};

void deck_register_app(App *a);

// Self-registers an App global at static-init time. Place right after the
// App's initializer.
#define REGISTER_APP(appvar) \
  namespace { struct appvar##_Registrar { \
    appvar##_Registrar() { deck_register_app(&appvar); } \
  } appvar##_registrar_instance; }

namespace deck {
  // ---- screen ----
  extern U8G2 *u8g2;
  constexpr int SCREEN_W = 400, SCREEN_H = 300, STATUS_H = 18;
  constexpr int COL_W = 7, ROW_H = 14, LEFT_PAD = 6;
  void draw_status_bar();

  // ---- raw panel path (1bpp full-screen frames) ----
  // The u8g2 path draws tile-by-tile (38x50 tiles), which suits UI chrome but
  // is wasteful for a full-screen monochrome frame (e.g. a game). An app that
  // owns the whole screen writes its frame straight into the controller's GRAM
  // instead, as one packed 1bpp buffer.
  //
  // Panel geometry in the controller's NATIVE orientation: 300 wide, 400 tall.
  // Each byte holds a 4(x) x 2(y) block of pixels; the buffer is row-major
  // over those blocks:
  //
  //     index = (y / 2) * 75 + (x / 4)
  //     bit   = 7 - ((x % 4) * 2 + (y % 2))
  //
  // (300/4) * (400/2) = 75 * 200 = 15000 bytes = 300*400/8, as 1bpp must be.
  //
  // A bit of 0 is background (white) and 1 is ink (black) -- the panel's
  // inversion is off by default.
  //
  // A landscape 400x300 source is written by transposing: panel (px,py) =
  // (dy,dx). The `mapping` argument selects the pixel mapping:
  //   bit0 = mirror X, bit1 = invert Y.
  // Mapping 1 (mirror X, no Y flip) is what a transposed landscape image
  // needs -- a transpose alone yields a MIRRORED image.
  namespace panel_raw {
    constexpr int W = 300, H = 400;
    constexpr int ROW_BYTES = W / 4;                 // 75
    constexpr int ROWS      = H / 2;                 // 200
    constexpr int FB_BYTES  = ROW_BYTES * ROWS;      // 15000
    constexpr int MAPPING_TRANSPOSE = 1;             // landscape source

    // Write a packed FB_BYTES frame to the panel. Blocks until the transfer
    // completes.
    //
    // `x_off`/`y_off` shift the write window in native (portrait) pixel
    // coordinates; 0,0 writes the whole panel.
    void flush(const uint8_t *packed, int x_off = 0, int y_off = 0,
               int mapping = MAPPING_TRANSPOSE);

    // Set one pixel in a packed buffer, in NATIVE PORTRAIT coordinates
    // (x 0..299, y 0..399). `black` selects ink rather than background.
    inline void set_pixel(uint8_t *packed, int x, int y, bool black,
                          int mapping = MAPPING_TRANSPOSE)
    {
      if ((unsigned)x >= W || (unsigned)y >= H) return;
      if (mapping & 1) x = W - 1 - x;
      if (mapping & 2) y = H - 1 - y;

      uint32_t index = (uint32_t)(y >> 1) * ROW_BYTES + (uint32_t)(x >> 2);
      uint8_t  bit   = 7u - (uint8_t)(((x & 3) << 1) + (y & 1));
      if (black) packed[index] |= (uint8_t)(1u << bit);
      else       packed[index] &= (uint8_t)~(1u << bit);
    }

    // Fill a packed buffer with background (all 0 bits).
    inline void clear(uint8_t *packed) { memset(packed, 0x00, FB_BYTES); }
  }
  // Cyberdeck OS shared page chrome for apps & Settings:
  // header below status bar (title left, optional pill right, 16px divider at y=54),
  // bottom hint bar (16px divider at y=272, 6x10 hint at y=289), and rounded row bg.
  void draw_page_header(const char *title, const char *pill = nullptr);
  void draw_hint_bar(const char *hint, const char *right = nullptr);
  void draw_rounded_row_bg(int y_top, int h);
  // Thread-safe floating Toast notification rendered on top of any screen.
  void toast(const char *msg, uint32_t duration_ms = 2500, bool beep = false);
  // Ask core to repaint on its next loop tick (~5ms) instead of waiting for the
  // periodic 200ms refresh. Apps with a live, network-driven grid (e.g. app-ssh
  // over mosh/SSH) call this when new output arrives so the screen tracks input
  // without visible lag. Safe to call from another task — just sets a flag.
  void request_render();

  // ---- fonts ----
  struct TermFont { const uint8_t *font; int w; int h; const char *name; };
  const TermFont &term_font();                 // current Settings-selected mono font
  // Apps that own a live terminal grid (e.g. app-ssh) register a callback here;
  // core fires it whenever the Settings font picker changes the selection, so the
  // app can reflow its grid without core calling into an app symbol directly.
  void set_term_font_cb(void (*cb)());

  // Dim/grey text dither density (Settings -> Screen -> Dim level). Terminal
  // renderers thin "dim" cells by erasing 1 pixel in N. Returns N; 0 = off
  // (dim text drawn solid). Read per-frame — no callback needed.
  int term_dim_shade();

  // ---- keyboard ----
  enum Key : uint8_t { K_ENTER=0x0D, K_BKSP=0x08, K_ESC=0x1B,
                       K_LEFT=0xB4, K_UP=0xB5, K_DOWN=0xB6, K_RIGHT=0xB7, K_TAB=0x09,
                       // Synthesised by the scroll-wheel driver (wheel.cpp).
                       // Apps that don't care about the source treat them as
                       // K_UP/K_DOWN — a single `case` line does the alias.
                       // Apps that want distinct scroll behaviour (e.g. app-ssh
                       // scrolls its history instead of sending arrows) handle
                       // them separately.
                       K_WHEEL_UP=0xB8, K_WHEEL_DOWN=0xB9,
                       K_DICTATE=0x8D };  // synthetic: KEY button press (in-session voice)
  bool ctrl_armed();
  bool shift_armed();
  void ctrl_arm(bool v);    // apps outside the sticky-modifier owner (input.cpp)
  void shift_arm(bool v);   // still need to arm/disarm Ctrl/Shift on key events

  // ---- network (SSH) ----
  bool   wifi_connected();
  int    wifi_rssi();
  String wifi_ssid();

  // ---- C6 link role ----
  // The C6 runs one role at a time: gateway (WiFi/NAPT/tailnet over an eppp
  // PPP link) XOR sniffer (802.15.4 capture as plain text over UART). The role
  // is persisted in the deck's NVS and survives a reboot; both boards must
  // agree, and the C6 is switched first (the control channel rides on eppp,
  // so it is gone once the C6 is in sniffer mode).
  enum class C6Role : uint8_t {
    Gateway = 0,  // eppp PPP over SPI on GPIO43/44
    Sniffer = 1,  // plain-text UART on the same GPIO43/44 pads
  };
  // The role the deck is configured for (read from NVS).
  C6Role c6_role();

  // Ask the C6 to switch to sniffer role. Works only from gateway role: the
  // control channel that carries the request rides on the PPP link, which
  // does not exist while the C6 is in sniffer role.
  //
  // The C6 acks, persists its flag and reboots; the deck then listens on
  // GPIO44 for the C6's "# role=sniffer" announcement and follows it
  // automatically (tearing the eppp link down and handing GPIO43/44 to the
  // UART). Returns true when the request was delivered.
  bool net_link_request_sniffer(bool start_listener = true);

  // Ask the C6 to switch back to the gateway role (from sniffer role, where
  // the control channel does not exist — the request goes over the UART).
  bool net_link_request_gateway();

  // True once the C6 has announced (over the wire) that it is in sniffer role.
  bool net_link_c6_is_sniffer();

  // Report a "# role=..." line that arrived on the wire. The sniffer app
  // parses the line (it owns the UART) and calls this; the core then follows
  // the C6 into sniffer role if it had asked for the switch.
  void net_link_notify_c6_role(bool is_sniffer);

  // Open a TCP socket to a Tailscale peer THROUGH the WG tunnel and return its
  // fd (or -1). Unlike a cold connect(), this triggers the WG handshake to the
  // peer and waits for the tunnel, so the SYN actually reaches a 100.x host over
  // DERP. Hand the fd to libssh via SSH_OPTIONS_FD; libssh then owns and closes
  // it. `ip` is host byte order (e.g. build from IPAddress octets). Returns -1
  // if Tailscale is not connected or the tunnel/connect failed.
  int    vpn_tcp_connect(uint32_t ip, uint16_t port, uint32_t timeout_ms);
  bool   vpn_is_up();                    // connected to the tailnet right now
  bool   vpn_is_tailnet_ip(uint32_t ip); // ip in 100.64.0.0/10 (host byte order)
  bool   vpn_resolve_tailnet(const char *hostname, uint32_t *ip_host_order);

  // Serialize an esp-sha-heavy SSH/TLS handshake against the DERP TLS handshake
  // (one hardware SHA; concurrent handshakes exhaust its DMA scratch). Wrap the
  // handshake phase only. Safe/no-op when the VPN was never started.
  void   crypto_handshake_lock();
  void   crypto_handshake_unlock();

  // ---- NVS — each app opens its own namespace ----
  Preferences nvs_open(const char *ns, bool readonly);

  // ---- BLE (core owns the device) ----
  bool   ble_begin();          // start advertising, honouring the Settings master toggle
  void   ble_session_begin();  // start regardless of the master toggle (app-scoped session)
  void   ble_end();
  size_t ble_write(uint8_t c);
  bool   ble_connected();       // a phone is connected
  void   ble_press(uint8_t k);
  void   ble_release(uint8_t k);
  bool   ble_enabled();         // Settings master toggle state
  bool   ble_active();          // radio is actually up right now
  const char *ble_name();       // advertised device name (Settings > Bluetooth)
  // HID key codes re-exported from BleKeyboard.h (authoritative values, no
  // drift — ble.cpp is the only TU that includes BleKeyboard.h).
  extern const uint8_t BK_LCTRL, BK_LSHIFT, BK_ESC, BK_TAB, BK_RETURN,
                       BK_BACKSPACE, BK_UP, BK_DOWN, BK_LEFT, BK_RIGHT;

  // ---- BLE passive scanner (shares radio with BleKeyboard; stops kbd while scanning) ----
  struct BleScanDev {
    uint8_t  mac[6];        // big-endian display order
    uint8_t  addr_type;     // 0=public, 1=random
    int8_t   rssi;
    char     name[24];
    uint16_t company_id;    // 0xFFFF if none
    uint16_t svc_uuid16;    // 0 if none / non-16bit
    uint8_t  mfg_sub[4];    // first 4 bytes of manufacturer payload after company_id
    uint8_t  mfg_sub_len;
    uint32_t adv_count;
    uint32_t first_seen_ms;
    uint32_t last_seen_ms;
    bool     has_name;
    bool     has_company;
    bool     has_svc16;
  };
  bool        ble_scan_start();
  void        ble_scan_stop();
  bool        ble_scan_active();
  void        ble_scan_clear();
  int         ble_scan_snapshot(BleScanDev *out, int max_out);
  const char *ble_company_name(uint16_t company_id);

  // ---- audio ----
  enum Notify : uint8_t { NOTIFY_BELL = 0, NOTIFY_CONNECT = 1, NOTIFY_ERROR = 2 };
  void audio_notify(Notify n);       // enqueue a named notification (non-blocking)
  void audio_beep(int freq_hz, int ms); // enqueue an arbitrary tone (non-blocking)
  void audio_set_enabled(bool on);
  bool audio_enabled();
  void audio_set_volume(int pct);    // 0..100
  int  audio_volume();
  bool audio_available();            // ES8311 detected & inited
  bool audio_capture_available();    // ES7210 mic ADC detected
  // Mic capture (mono 16 kHz / 16-bit into a PSRAM buffer). Non-blocking start;
  // a task drains I2S RX until stop or the 30 s cap. Beep output is suppressed
  // while capturing (shared I2S port).
  bool   audio_capture_start();
  bool   audio_capture_active();
  size_t audio_capture_stop();       // stop; returns #samples captured
  size_t audio_captured_samples();
  const int16_t* audio_capture_data();

  // ---- device control / diagnostics (for the Terminal console app) ----
  // Battery snapshot (uncalibrated; see battery.cpp).
  int  bat_percent();                // 0..100, -1 before first sample
  int  bat_millivolts();
  bool bat_is_charging();            // best-effort heuristic
  // Environment (SHTC3). Triggers a fresh blocking read (~15ms). Returns false
  // if the sensor did not answer; *tempC / *rh are set on success.
  bool env_read(float *tempC, float *rh);
  // Theme (panel inversion). dark = default look.
  bool theme_is_dark();
  void set_theme_dark(bool dark);    // applies live + persists
  // Terminal font selection (shared with Settings -> Screen -> Font).
  int  term_font_count();
  int  term_font_index();
  void set_term_font(int idx);       // clamps, persists, fires the reflow cb
  // VPN (Tailscale) master toggle. Mirrors Settings -> Network -> Tailscale.
  void vpn_set_enabled(bool on);

  // ---- SSH session bridge (opaque; deck_core stays libssh-agnostic) ----
  // app-ssh publishes its live ssh_session here so other apps (e.g. app-audio-stt
  // opening a second exec channel) can reach it without touching app-ssh's
  // internals. The pointer is an ssh_session cast to void*; nullptr = no session.
  void  ssh_set_active_session(void *s);
  void *ssh_active_session();
  // Write bytes to the live interactive shell channel (keystroke injection).
  // app-ssh installs the writer; other apps call ssh_send_input.
  void  ssh_register_input_writer(void (*fn)(const char *, size_t));
  void  ssh_send_input(const char *s, size_t n);

  // Transport-agnostic "is a shell live" flag (true for both raw-SSH and mosh),
  // for apps that need to know a session exists (ssh_active_session() is null on
  // mosh). app-ssh maintains it.
  void  ssh_set_shell_active(bool on);
  bool  ssh_shell_active();

  // Run a one-shot command on the connected host with stdin/stdout capture
  // (e.g. deck-stt for speech-to-text). app-ssh implements it by opening a fresh
  // short-lived SSH connection using the active connection's creds + routing
  // (tunnel for tailnet), so it works over mosh too. Blocks for the round-trip —
  // call it from a dedicated big-stack task, not the render loop. Writes at most
  // out_cap-1 bytes + NUL to `out`; returns true on a non-empty result.
  void  ssh_register_exec_capture(bool (*fn)(const char *cmd, const uint8_t *in,
                                             size_t in_len, char *out, size_t out_cap));
  bool  ssh_exec_capture(const char *cmd, const uint8_t *in, size_t in_len,
                         char *out, size_t out_cap);
}

extern "C" const uint8_t u8g2_font_nerd15_tf[];
