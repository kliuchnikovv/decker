# Firmware / Apps Split — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Split the monolithic `src/main.cpp` firmware into a reusable `deck_core` framework (in the firmware repo) plus three independent, symlink-linked git-repo apps (SSH, Terminal, BT Keyboard), so new apps register themselves without touching core or the status bar.

**Architecture:** `deck_core` becomes a PlatformIO library under `lib/` exposing a narrow public API (`deck_core.h`). Apps `#include <deck_core.h>`, define an `App`, and call `REGISTER_APP(...)` to self-register into a Meyers-singleton list the launcher sorts by an `order` field. Apps are extracted one at a time into sibling git repos, linked via `symlink://`. On ESP32 everything still compiles into one binary; the split is source-level isolation.

**Tech Stack:** ESP32-S3, Arduino framework, PlatformIO, U8g2, LibSSH-ESP32, ESP32 BLE Keyboard (NimBLE), WireGuard-ESP32.

**Spec:** `docs/superpowers/specs/2026-09-13-firmware-apps-split-design.md`

## Global Constraints

- **No host unit tests.** This is embedded firmware with hardware I²C/SPI/BLE deps. Per-task verification = **clean PlatformIO compile** (`pio run`), which the implementer runs. Functional verification = **flash + manual smoke test**.
- **NEVER flash the deck without explicit user permission.** Each task that reaches a flashable state ends at a "FLASH-SMOKE GATE" — STOP and ask the user; do not run `pio run -t upload` until they say yes. (See memory `no-flash-without-permission`.)
- **Build times:** clean build ~7-8 min, incremental ~1-3 min (CLAUDE.md §6). A `TimeoutError` reading U8g2 files is transient — retry.
- **Worktree path caveat:** work happens in `.claude/worktrees/firmware-apps-split`, so `../` is NOT `~/Desktop/`. Sibling app repos are created at the **real project root** `/Users/kliuchnikovv/Desktop/rlcddeck/../` → i.e. `/Users/kliuchnikovv/Desktop/app-*`, and `symlink://` entries use **absolute paths** to avoid worktree-relative breakage.
- **PlatformIO env:** `[env:rlcd-deck]`, board `esp32-s3-devkitc-1`, `huge_app.csv` partitions. Do not change these.
- **Flash port:** `/dev/cu.usbmodemNNN` (number varies). Close any open `screen` before flashing; if upload hangs >1 min, ask user to replug USB.
- **Preserve behavior exactly** at every step — relocations are verbatim moves plus the specific symbol transformations named per task. No feature changes.

---

## File structure (end state)

```
rlcddeck/                          (firmware repo — this repo)
  platformio.ini                   lib_deps += symlink://<abs>/app-ssh, app-terminal, app-btkbd
  src/main.cpp                     ~40 lines: setup()->deck_setup(); loop()->deck_loop();
  lib/deck_core/
    library.json                   name=deck_core, deps: U8g2, LibSSH-ESP32, BLE Keyboard, NimBLE, WireGuard
    deck_core.h                    PUBLIC API (only header apps include)
    deck_core_internal.h           private shared decls between core .cpp files
    screen.cpp                     lcd + u8g2 init, geometry
    fonts.cpp                      TERM_FONTS table, term_apply_font, nerd font extern
    input.cpp                      key codes, sticky Ctrl/Shift state + accessors
    status_bar.cpp                 draw_status_bar()
    launcher.cpp                   app list (Meyers singleton), register, launcher render/key
    core_main.cpp                  deck_setup()/deck_loop() (the old setup/loop body)
    wifi.cpp                       wifi list NVS, WiFiMulti, wifi_* helpers + status accessors
    vpn.cpp                        WireGuard (wg_*)
    ble.cpp                        ble_kbd + bt cfg NVS + ble_begin/end/write/connected
    settings.cpp                   Settings app (menu, wifi UI, sensors, tz, font, bt, vpn) + deck_settings_busy()
    ST7305_U8g2.{h,cpp}            (moved verbatim from src/)
    nerd_font_15.c                 (moved verbatim from src/)

app-ssh/        (sibling repo)  library.json  src/app_ssh.cpp  src/vt_emulator.{h,cpp}
app-terminal/   (sibling repo)  library.json  src/app_terminal.cpp
app-btkbd/      (sibling repo)  library.json  src/app_btkbd.cpp
```

**Public API (`deck_core.h`) — the entire surface apps may use:**

```cpp
#pragma once
#include <Arduino.h>
#include <U8g2lib.h>
#include <Preferences.h>

// ---- app interface ----
struct App {
  const char *name;
  const char *tagline;
  uint16_t    icon;      // nerd-font codepoint, 0 = none
  int         order;     // launcher sort key (small = top; core Settings = 100)
  void (*enter)();
  bool (*handle_key)(uint8_t k);   // return false from an Esc handler to exit the app
  void (*render)();
};
void deck_register_app(App *a);
#define REGISTER_APP(appvar)                                        \
  namespace {                                                       \
    struct appvar##_registrar {                                     \
      appvar##_registrar() { deck_register_app(&appvar); }          \
    } appvar##_registrar_instance;                                  \
  }

namespace deck {
  // screen
  extern U8G2 *u8g2;
  constexpr int SCREEN_W = 400, SCREEN_H = 300, STATUS_H = 18;
  constexpr int COL_W = 7, ROW_H = 14, LEFT_PAD = 6;
  void draw_status_bar();

  // fonts
  struct TermFont { const uint8_t *font; int w; int h; const char *name; };
  const TermFont &term_font();                 // current Settings-selected mono font

  // keyboard
  enum Key : uint8_t { K_ENTER=0x0D, K_BKSP=0x08, K_ESC=0x1B,
                       K_LEFT=0xB4, K_UP=0xB5, K_DOWN=0xB6, K_RIGHT=0xB7, K_TAB=0x09 };
  bool ctrl_armed();
  bool shift_armed();

  // network (SSH)
  bool   wifi_connected();
  int    wifi_rssi();
  String wifi_ssid();

  // NVS — each app opens its own namespace
  Preferences nvs_open(const char *ns, bool readonly);

  // BLE (core owns the device)
  bool   ble_begin();
  void   ble_end();
  size_t ble_write(uint8_t c);
  bool   ble_connected();
}

extern "C" const uint8_t u8g2_font_nerd15_tf[];
```

---

## Task 0: Baseline compile

**Files:** none (verification only).

- [ ] **Step 1: Confirm the tree is the committed baseline**

Run: `git -C /Users/kliuchnikovv/Desktop/rlcddeck/.claude/worktrees/firmware-apps-split status -s`
Expected: clean (only untracked plan/spec if any). If dirty, stop and ask.

- [ ] **Step 2: Clean compile the baseline**

Run: `pio run -e rlcd-deck`
Expected: `SUCCESS`. This proves the starting point builds before any refactor. (~7-8 min first time.)

- [ ] **Step 3: FLASH-SMOKE GATE (baseline) — ask permission**

Do NOT flash automatically. Message the user: "Baseline compiles. May I flash to confirm the current firmware still boots before I start? (`pio run -t upload --upload-port /dev/cu.usbmodemNNN`)" — and only run it if they say yes. If they decline, proceed; the committed baseline is their known-good daily build.

---

## Task 1: Create `deck_core` library skeleton (relocate shared code, keep old `apps[]`)

Goal: move ALL code out of `src/main.cpp` into `lib/deck_core/`, split by responsibility, but keep the existing static `apps[]` array and launcher wiring **unchanged** for now (registration switch is Task 2). End state compiles and behaves identically.

**Files:**
- Create: `lib/deck_core/library.json`, `deck_core.h`, `deck_core_internal.h`, and the `.cpp` files listed in the file-structure map.
- Move (git mv): `src/ST7305_U8g2.h`, `src/ST7305_U8g2.cpp`, `src/nerd_font_15.c` → `lib/deck_core/`.
- Modify → shrink: `src/main.cpp` to a thin shell.

**Interfaces:**
- Produces: everything in the `deck_core.h` public API block above, PLUS a private `deck_core_internal.h` declaring cross-file core symbols (e.g. `void deck_setup(); void deck_loop(); bool deck_settings_busy(); extern App settings_app;` and the wifi/vpn/ble/settings prototypes the core `.cpp` files share).

- [ ] **Step 1: Add `library.json`**

Create `lib/deck_core/library.json`:
```json
{
  "name": "deck_core",
  "version": "0.1.0",
  "build": { "flags": ["-I."] },
  "dependencies": {
    "olikraus/U8g2": "*",
    "ewpa/LibSSH-ESP32": "*",
    "ciniml/WireGuard-ESP32": "*",
    "t-vk/ESP32 BLE Keyboard": "^0.3.2",
    "h2zero/NimBLE-Arduino": "^1.4.3"
  }
}
```

- [ ] **Step 2: Move vendor + font files**

Run:
```bash
git mv src/ST7305_U8g2.h  lib/deck_core/ST7305_U8g2.h
git mv src/ST7305_U8g2.cpp lib/deck_core/ST7305_U8g2.cpp
git mv src/nerd_font_15.c  lib/deck_core/nerd_font_15.c
```

- [ ] **Step 3: Write `deck_core.h`**

Create `lib/deck_core/deck_core.h` with EXACTLY the public API block shown in the "File structure" section above.

- [ ] **Step 4: Write `deck_core_internal.h`**

Create `lib/deck_core/deck_core_internal.h` declaring the symbols core `.cpp` files share but apps must not see. Minimum:
```cpp
#pragma once
#include "deck_core.h"
// lifecycle
void deck_setup();
void deck_loop();
// launcher (Task 2 fills these in; Task 1 keeps the old apps[] instead)
// settings
extern App settings_app;
bool deck_settings_busy();
// wifi internals shared by settings.cpp + core_main.cpp
void wifi_load_all(); void wifi_rebuild_multi(); extern int known_count;
extern bool wifi_multi_dirty; // ... (add the exact wifi/vpn/ble/font/tz/ssh-load protos referenced across files)
```
When splitting, any `static` symbol in the original that is now referenced from a *different* file must lose `static` and gain a declaration here. Keep truly file-local symbols `static`.

- [ ] **Step 5: Relocate shared modules into their `.cpp` files (verbatim + de-static as needed)**

Move these original `src/main.cpp` line ranges into the named files, unchanged except: (a) add `#include "deck_core_internal.h"`; (b) remove `static` from symbols now used cross-file (declare them in the internal header); (c) leave symbol names as-is for internal core code.
- `screen.cpp` ← pins + geometry + `lcd`/`u8g2` (lines ~18-40).
- `input.cpp` ← key-binding constants (56-63) + `ctrl_sticky`/`shift_sticky` (44-45). Add the public accessors: `namespace deck { bool ctrl_armed(){return ctrl_sticky;} bool shift_armed(){return shift_sticky;} }`.
- `fonts.cpp` ← `TermFont`/`TERM_FONTS`/`term_apply_font`/`term_font_*` (48-53 + the term_apply_font body at ~1610) + `deck::term_font()` accessor returning `TERM_FONTS[term_font_sel]`.
- `wifi.cpp` ← `WifiEntry`/`known[]`/`prefs`/`wifi_multi` + all `wifi_*` (77-190) + accessors `namespace deck { bool wifi_connected(){return WiFi.status()==WL_CONNECTED;} int wifi_rssi(){return WiFi.RSSI();} String wifi_ssid(){return WiFi.SSID();} }`.
- `vpn.cpp` ← `WgConf`/`wg_*` (219-354 + wg poll/ensure).
- `ble.cpp` ← `ble_kbd`, `bt_devname`/`bt_enabled`/`ble_inited`, `bt_cfg_load/save`, and the existing internal `ble_begin()`/`ble_end()` (84-118) — keep their current names/bodies as file-local core. Then add public wrappers that delegate to them (distinct namespace, no collision): `namespace deck { bool ble_begin(){ ::ble_begin(); return ble_inited; } void ble_end(){ ::ble_end(); } size_t ble_write(uint8_t c){ return ble_kbd.write(c); } bool ble_connected(){ return ble_kbd.isConnected(); } }`. The internal `ble_begin()`/`ble_end()` are also called from `settings.cpp` (BT on/off UI), so they are cross-file: drop `static` and declare `void ble_begin(); void ble_end();` in `deck_core_internal.h`.
- `status_bar.cpp` ← `draw_status_bar()` (2357-2415); rename its definition to `deck::draw_status_bar` (declare in header). Replace bare `u8g2`→`deck::u8g2` inside via a scoped `using deck::u8g2;` at top of file (one line, avoids per-line churn).
- `settings.cpp` ← the whole Settings app: `SettState`/`ss` (455-500), `tz_*` (458-547), `draw_menu_row` (548), all `ss_render_*` (564-1166), `settings_render` (1167), `settings_enter` (539), `settings_key` (987), and `App settings_app` def (de-static, declared in internal header). Add `bool deck_settings_busy(){ return ss==SS_SCAN||ss==SS_PICK||ss==SS_PASS||ss==SS_CONNECT||ss==SS_RESULT; }`.
- `nvs_open`: add `namespace deck { Preferences nvs_open(const char* ns, bool ro){ Preferences p; p.begin(ns, ro); return p; } }` in `wifi.cpp` (or a small `nvs.cpp`).

Keep the Terminal / SSH / BT app code in `src/main.cpp` FOR NOW (they move in Task 2/4/5/6).

- [ ] **Step 6: Relocate launcher + main loop into `core_main.cpp` + `launcher.cpp`**

- `launcher.cpp` ← `apps[]`/`N_APPS` (2350-2351, keep as-is for now), `launcher_sel`/`current_app` (2353-2354), `launcher_render` (2417-2452), `launcher_key` (2454-2462).
- `core_main.cpp` ← the `setup()` body (2471-2497) renamed `void deck_setup()`, and the `loop()` body (2499-2574) renamed `void deck_loop()`. Change the `wifi_busy` check (2552-2554) from `apps[current_app]==&settings_app && (ss==...)` to `apps[current_app]==&settings_app && deck_settings_busy()`.

- [ ] **Step 7: Reduce `src/main.cpp` to a thin shell (apps still defined here temporarily)**

`src/main.cpp` keeps ONLY: the Terminal/SSH/BT app code (their `*_enter/_key/_render` + `App` defs + `apps[]` reference), plus:
```cpp
#include "deck_core.h"
#include "deck_core_internal.h"
void setup() { deck_setup(); }
void loop()  { deck_loop(); }
```
(The `apps[]` array in `launcher.cpp` still references `terminal_app`/`sha_app`/`btkbd_app`/`settings_app`; declare those four as `extern App ...;` in `deck_core_internal.h` so `launcher.cpp` links against the ones still defined in `main.cpp` + `settings.cpp`.)

- [ ] **Step 8: Compile**

Run: `pio run -e rlcd-deck`
Expected: `SUCCESS`. Fix link errors by moving the offending `static` symbol's declaration into `deck_core_internal.h` and de-static-ing its definition. Iterate compile until clean.

- [ ] **Step 9: Commit**

```bash
git add -A
git commit -m "refactor: extract deck_core library, thin main.cpp (behavior unchanged)"
```

- [ ] **Step 10: FLASH-SMOKE GATE — ask permission**

STOP. Ask the user to flash + smoke test: launcher shows Terminal/SSH/BT/Settings; each opens; keys/render work; status bar (wifi bars, clock, battery, CTRL/SHFT badge) intact; Settings→WiFi/Sensors/TZ/Font/BT/VPN all work. Do not upload until they confirm.

---

## Task 2: Switch to `REGISTER_APP` auto-registration

Goal: replace the static `apps[]` array with the self-registering list.

**Files:** Modify `lib/deck_core/launcher.cpp`; modify `src/main.cpp` (app defs) and `lib/deck_core/settings.cpp` (settings_app) to call `REGISTER_APP`; edit `deck_core_internal.h`.

**Interfaces:**
- Consumes: `App`, `deck_register_app`, `REGISTER_APP` from `deck_core.h`.
- Produces: `std::vector<App*> &deck_app_list();` (declared in `deck_core_internal.h`).

- [ ] **Step 1: Implement the registry in `launcher.cpp`**

Add at top (replacing the `apps[]`/`N_APPS` statics):
```cpp
#include <vector>
#include <algorithm>
std::vector<App*> &deck_app_list() { static std::vector<App*> v; return v; }
void deck_register_app(App *a) { deck_app_list().push_back(a); }
static void launcher_sort() {
  auto &v = deck_app_list();
  std::sort(v.begin(), v.end(), [](App *x, App *y){
    if (x->order != y->order) return x->order < y->order;
    return strcmp(x->name, y->name) < 0;
  });
}
```
Call `launcher_sort()` once at the start of `deck_setup()` (in `core_main.cpp`), after all static registrars have run.

- [ ] **Step 2: Rewrite `launcher_render` / `launcher_key` to use the list**

Replace `N_APPS`→`(int)deck_app_list().size()` and `apps[i]`→`deck_app_list()[i]` throughout `launcher_render` and `launcher_key`. In `core_main.cpp` dispatch, replace `apps[current_app]`→`deck_app_list()[current_app]` (3 sites: enter, esc handler, handle_key) and the `settings_app` comparison stays (`deck_app_list()[current_app] == &settings_app`).

- [ ] **Step 3: Add the `order` field to every `App` initializer + REGISTER_APP each**

Update the 4 `App` structs to the new 7-field form and add registration:
```cpp
// settings.cpp
App settings_app = { "Settings", "wifi + sensors + uptime", 0xF013, 100,
                     settings_enter, settings_key, settings_render };
REGISTER_APP(settings_app);
// main.cpp (temporary home)
static App terminal_app = { "Terminal", "type + Enter + scroll", 0xF120, 30,
                            terminal_enter, terminal_key, terminal_render };
REGISTER_APP(terminal_app);
static App sha_app = { "SSH", "connect to a host", 0xF233, 10,
                       sha_enter, sha_key, sha_render };
REGISTER_APP(sha_app);
static App btkbd_app = { "BT Keyboard", "type to your phone", 0xF293, 20,
                         bt_enter, bt_key, bt_render };
REGISTER_APP(btkbd_app);
```
(Order: SSH 10, BT 20, Terminal 30, Settings 100 — preserves current top-to-bottom feel with Settings last.)

- [ ] **Step 4: Remove obsolete decls**

Delete the `extern App terminal_app/sha_app/btkbd_app;` decls from `deck_core_internal.h` (no longer referenced by name in launcher). Keep `extern App settings_app;` (still compared in dispatch).

- [ ] **Step 5: Compile**

Run: `pio run -e rlcd-deck` → `SUCCESS`.

- [ ] **Step 6: Commit**

```bash
git add -A
git commit -m "feat: self-registering apps via REGISTER_APP + order-sorted launcher"
```

- [ ] **Step 7: FLASH-SMOKE GATE — ask permission**

STOP. Ask user to flash + verify launcher order is SSH, BT Keyboard, Terminal, Settings, and all four still open/work.

---

## Task 3: Extract Terminal into `app-terminal` sibling repo

Goal: move the local Terminal app out of `src/main.cpp` into its own git repo, linked via `symlink://`.

**Files:** Create sibling repo `app-terminal/` (`library.json`, `src/app_terminal.cpp`); modify `platformio.ini`; remove Terminal code from `src/main.cpp`.

**Interfaces:**
- Consumes: `deck_core.h` public API only (`deck::u8g2`, `deck::draw_status_bar`, `deck::term_font`, key enums, `REGISTER_APP`).

- [ ] **Step 1: Create the repo**

```bash
mkdir -p /Users/kliuchnikovv/Desktop/app-terminal/src
cd /Users/kliuchnikovv/Desktop/app-terminal && git init -q
```

- [ ] **Step 2: Add `library.json`**

`/Users/kliuchnikovv/Desktop/app-terminal/library.json`:
```json
{ "name": "app-terminal", "version": "0.1.0", "dependencies": { "deck_core": "*" } }
```

- [ ] **Step 3: Move Terminal code**

Cut from `src/main.cpp` the Terminal section — the simple-terminal statics + `terminal_enter` (383), `terminal_key` (392), `terminal_render` (411) and the `terminal_app` def + its `REGISTER_APP` — into `app-terminal/src/app_terminal.cpp`. Prepend `#include <deck_core.h>`. Transform references to the public API: `u8g2`→`deck::u8g2`, `draw_status_bar()`→`deck::draw_status_bar()`, `SCREEN_W/H`,`STATUS_H`,`COL_W`,`ROW_H`,`LEFT_PAD`→`deck::…`, key constants `KEY_*`/`CK_ESC`→`deck::K_*`. If it reads the current font, use `deck::term_font()`.

- [ ] **Step 4: Link it into the build**

In `platformio.ini` `lib_deps`, add:
```ini
    symlink:///Users/kliuchnikovv/Desktop/app-terminal
```

- [ ] **Step 5: Compile**

Run: `pio run -e rlcd-deck` → `SUCCESS`. (LDF will pick up the symlinked lib; if it doesn't compile the app, confirm `app_terminal.cpp` includes `<deck_core.h>` and the lib name matches.)

- [ ] **Step 6: Commit (both repos)**

```bash
cd /Users/kliuchnikovv/Desktop/app-terminal && git add -A && git commit -q -m "Initial app-terminal (extracted from firmware)"
cd -  # back to worktree
git add -A && git commit -m "refactor: extract Terminal into app-terminal (symlink dep)"
```

- [ ] **Step 7: FLASH-SMOKE GATE — ask permission**

STOP. Ask user to flash + verify Terminal opens, echoes typed input, scrolls, Esc returns to launcher.

---

## Task 4: Extract BT Keyboard into `app-btkbd` sibling repo (thin BLE consumer)

Goal: move the BT keyboard app out; it must use only `deck::ble_*` (core owns the device; Settings keeps the name/pairing UI).

**Files:** Create `app-btkbd/` repo; modify `platformio.ini`; remove BT app code from `src/main.cpp`.

**Interfaces:**
- Consumes: `deck::ble_begin/ble_end/ble_write/ble_connected`, `deck::u8g2`, `deck::draw_status_bar`, key enums.

- [ ] **Step 1: Create repo + `library.json`**

```bash
mkdir -p /Users/kliuchnikovv/Desktop/app-btkbd/src
cd /Users/kliuchnikovv/Desktop/app-btkbd && git init -q
```
`library.json`: `{ "name": "app-btkbd", "version": "0.1.0", "dependencies": { "deck_core": "*" } }`

- [ ] **Step 2: Move BT app code**

Cut the BT app from `src/main.cpp` — `BT_MAX_COLS` (2192), `bt_enter` (2218), `bt_key` (2229), `bt_render` (2298), `btkbd_app` def + `REGISTER_APP` — into `app-btkbd/src/app_btkbd.cpp`. Prepend `#include <deck_core.h>`.

- [ ] **Step 3: Rewire to core BLE API**

Replace any direct `ble_kbd.*` / `ble_inited` / `ble_begin()` / `ble_end()` calls with `deck::ble_begin()`, `deck::ble_end()`, `deck::ble_write(c)`, `deck::ble_connected()`. The app must NOT reference `BleKeyboard`, `bt_devname`, `bt_enabled`, or NimBLE directly (those stay in core `ble.cpp` + Settings). Confirm `app_btkbd.cpp` has no `#include <BleKeyboard.h>`.

- [ ] **Step 4: Link + compile**

Add `symlink:///Users/kliuchnikovv/Desktop/app-btkbd` to `platformio.ini` `lib_deps`. Run `pio run -e rlcd-deck` → `SUCCESS`.

- [ ] **Step 5: Commit (both repos)**

```bash
cd /Users/kliuchnikovv/Desktop/app-btkbd && git add -A && git commit -q -m "Initial app-btkbd (thin deck::ble_* consumer)"
cd - && git add -A && git commit -m "refactor: extract BT Keyboard into app-btkbd; core owns BLE device"
```

- [ ] **Step 6: FLASH-SMOKE GATE — ask permission**

STOP. Ask user to flash + verify: BT Keyboard app types to a paired phone; Settings→Bluetooth still shows/edits device name and "Clear pairings" works; the status bar is unaffected.

---

## Task 5: Extract SSH (+ VT emulator) into `app-ssh` sibling repo

Goal: move the largest app last — SSH client plus the VT100-lite emulator/grid.

**Files:** Create `app-ssh/` repo (`library.json`, `src/app_ssh.cpp`, `src/vt_emulator.{h,cpp}`); modify `platformio.ini`; remove SSH+VT code from `src/main.cpp` (leaving it essentially empty apart from `setup()`/`loop()`).

**Interfaces:**
- Consumes: `deck::u8g2`, `deck::draw_status_bar`, `deck::term_font`, `deck::wifi_connected/rssi/ssid`, `deck::nvs_open("ssh", …)`, `deck::ctrl_armed/shift_armed`, key enums, `u8g2_font_nerd15_tf`.

- [ ] **Step 1: Create repo + `library.json`**

```bash
mkdir -p /Users/kliuchnikovv/Desktop/app-ssh/src
cd /Users/kliuchnikovv/Desktop/app-ssh && git init -q
```
`library.json`:
```json
{ "name": "app-ssh", "version": "0.1.0",
  "dependencies": { "deck_core": "*", "ewpa/LibSSH-ESP32": "*" } }
```

- [ ] **Step 2: Move the VT emulator**

Cut the terminal grid + VT parser — `TERM_MAX_COLS`/`TERM_*` (355-358), grid arrays + `term_grid` macro (1296-1322), `TermSt`/parser state + all parser/putc/feed/scroll functions and `term_apply_font`'s SSH-side usage (1326-1776 region, excluding anything that belongs to Settings/fonts already moved) — into `app-ssh/src/vt_emulator.cpp` with a matching `vt_emulator.h`. Prepend `#include <deck_core.h>`. Use `deck::term_font()` for cell dimensions and `deck::u8g2` for drawing.

- [ ] **Step 3: Move the SSH app**

Cut `SshConn` (1196), `SshState` (1259), `SshField` (1266), SSH NVS load/save (`sha_load_all` etc.), the FreeRTOS session task, `sha_enter` (1770), `sha_key` (2021), `sha_render`/`sh_render_*` (1777-2170), and `sha_app` def + `REGISTER_APP` into `app-ssh/src/app_ssh.cpp` (`#include "vt_emulator.h"` + `#include <deck_core.h>`).

- [ ] **Step 4: Rewire to public API**

Transform: `u8g2`→`deck::u8g2`; `draw_status_bar`→`deck::draw_status_bar`; geometry consts→`deck::…`; key consts→`deck::K_*`; `ctrl_sticky`/`shift_sticky` reads→`deck::ctrl_armed()`/`deck::shift_armed()`; SSH-connection NVS: replace direct `prefs.begin("ssh",…)` with `deck::nvs_open("ssh", ro)`. `libssh_begin()` — decide owner: keep the one-time `libssh_begin()` call in core `deck_setup()` (it's a global init), so the app does not call it. Confirm `deck_core_internal.h`/`core_main.cpp` still call `libssh_begin()` (moved there in Task 1 Step 6).

- [ ] **Step 5: Link + compile**

Add `symlink:///Users/kliuchnikovv/Desktop/app-ssh` to `lib_deps`. Run `pio run -e rlcd-deck` → `SUCCESS`. (SSH pulls a large stack; watch for the 51KB task stack still being allocated in the app.)

- [ ] **Step 6: Commit (both repos)**

```bash
cd /Users/kliuchnikovv/Desktop/app-ssh && git add -A && git commit -q -m "Initial app-ssh + VT100-lite emulator (extracted from firmware)"
cd - && git add -A && git commit -m "refactor: extract SSH + VT emulator into app-ssh; main.cpp now setup/loop only"
```

- [ ] **Step 7: FLASH-SMOKE GATE — ask permission**

STOP. Ask user to flash + verify: SSH list CRUD (add/edit/delete/connect), connect to a host, run a TUI (Claude Code) with correct redraw, sticky Ctrl / Fn+Tab Ctrl-C, font change reflow, double-Esc exit.

---

## Task 6: Documentation + app template

**Files:** Modify `CLAUDE.md`; add `README.md` to each app repo; add a `templates/app-skeleton/` (optional) or a "How to add an app" section.

- [ ] **Step 1: Update `CLAUDE.md`**

Rewrite §5 (Организация кода) to describe the new layout: `deck_core` library, the public `deck_core.h` API, `REGISTER_APP`, symlink deps, and the sibling app repos. Update §6 guidelines: builds still via `pio run -t upload` from the firmware repo; app code edited in its sibling repo (symlink → no re-link needed). Add a "How to add a new app" recipe:
  1. `mkdir ../app-foo/src && cd ../app-foo && git init`
  2. add `library.json` depending on `deck_core`
  3. write `app_foo.cpp`: define `App` (with `order`), `REGISTER_APP(foo_app)`, use only `deck::*`
  4. add `symlink://<abs>/app-foo` to `platformio.ini`
  5. `pio run` → it appears in the launcher

- [ ] **Step 2: Add a `README.md` to each app repo**

One-paragraph README per app-ssh / app-terminal / app-btkbd: what it is, that it depends on `deck_core`, and how it's linked (symlink from the firmware repo).

- [ ] **Step 3: Commit**

```bash
cd /Users/kliuchnikovv/Desktop/app-ssh && git add README.md && git commit -q -m "docs: README"
cd /Users/kliuchnikovv/Desktop/app-terminal && git add README.md && git commit -q -m "docs: README"
cd /Users/kliuchnikovv/Desktop/app-btkbd && git add README.md && git commit -q -m "docs: README"
cd - && git add -A && git commit -m "docs: update CLAUDE.md for deck_core + apps split"
```

- [ ] **Step 4: FLASH-SMOKE GATE (final, optional) — ask permission**

STOP. Offer a final full smoke of all four apps end-to-end before we consider the split done.

---

## Notes on merging back

After all tasks pass and are flashed-verified, the firmware branch (`worktree-firmware-apps-split`) merges to `main` via the finishing-a-development-branch skill. The three app repos are independent and stay where they are; only the firmware repo's history merges. Confirm the `symlink://` absolute paths are acceptable to the user, or switch to a documented relative convention, before merge.
```
