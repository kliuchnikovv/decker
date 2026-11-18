# Decker

A pocket-sized **SSH terminal** — a DIY cyberdeck firmware for the
Waveshare ESP32-S3-RLCD-4.2. Type on a tiny I²C keyboard, read the output
on a 400×300 reflective monochrome screen, and SSH into your real machine.
The deck is a thin client: the work runs on your laptop, the deck shows it.

> **Status:** working firmware, actively developed. The SSH app, settings,
> scrollback, scroll-wheel navigation and an 802.15.4 (Zigbee/Thread) sniffer
> companion are all functional. See [Roadmap](#roadmap) for what's next.

---

## Highlights

- **SSH client** over [LibSSH-ESP32](https://github.com/ewpa/LibSSH-ESP32),
  with saved connections (host/port/user/password in NVS) and an optional
  [mosh](https://mosh.org/) transport for flaky links.
- **2D VT terminal emulator** — alt-screen/main-screen dual buffer, a broad
  set of CSI/ESC sequences, and a 200-line scrollback ring in PSRAM, so
  `less`, `vim` and `tmux` behave.
- **Nerd Font rendering** — a custom 767-glyph bitmap font (Powerline +
  Font Awesome ranges) built from FiraCode Nerd Font, so your Starship prompt
  shows its icons.
- **Scroll-wheel navigation** — an I²C scroll wheel drives menus, scrollback,
  and Page-Up/Down inside remote TUIs.
- **CardKB keyboard with sticky modifiers** — double-tap Tab for Ctrl,
  double-tap Space for Shift, `Fn+Tab` for an instant Ctrl-C, plus software
  auto-repeat.
- **Settings UI** — WiFi (scan/connect, up to 8 saved networks, autoconnect),
  WireGuard VPN, BLE keyboard, sensors, battery, theme (hardware panel invert),
  font, sleep timeouts and time zone — all persisted in NVS.
- **Modular app architecture** — a shared `deck_core` framework plus
  self-registering apps kept in separate repositories.

---

## Hardware

| Component | Detail |
|---|---|
| Board | Waveshare ESP32-S3-RLCD-4.2 (ESP32-S3, 16 MB flash / 8 MB PSRAM) |
| Display | ST7305, 400×300 reflective monochrome, `U8G2_R1` landscape |
| Keyboard | M5Stack CardKB v1.1 (I²C `0x5F`, powered from VBUS/5V) |
| Scroll wheel | carotoe M5-Scroll clone (I²C `0x40` on a second bus, 3.3 V only) |
| Onboard I²C | ES8311 / ES7210 (audio), PCF85063 (RTC), SHTC3 (temp/humidity) |
| Sniffer companion | ESP32-C6 for 802.15.4 (Zigbee/Thread) passive capture |

Full pinout, wiring quirks and the scroll-wheel register protocol are
documented in [`CLAUDE.md`](CLAUDE.md).

---

## Repository layout

The firmware is split into a shared core and independently-versioned apps:

```
decker/
├── platformio.ini          # build config; env rlcd-deck
├── src/main.cpp            # deck_setup() / deck_loop() entry point
├── lib/deck_core/          # shared framework (screen, input, fonts,
│                           #   WiFi, VPN, BLE, status bar, launcher, settings)
├── c6-sniffer/            # ESP32-C6 802.15.4 sniffer (separate ESP-IDF project)
└── docs/                  # architecture notes and design journal
```

Apps (`app-ssh`, `app-terminal`, `app-btkbd`, `app-sniffer`, …) live in their
own repositories and are linked into the build via PlatformIO
`symlink://`. Each app is a self-registering `App` (`REGISTER_APP(...)`) that
talks only to the public `deck_core.h` API — new apps are added without
touching the core. See [`docs/apps-architecture.md`](docs/apps-architecture.md).

> **Build note:** `platformio.ini` sets `lib_archive = no` on purpose — the
> `REGISTER_APP` static registrars would otherwise be stripped by the linker
> and apps would silently vanish from the launcher.

---

## Build & flash

Requires [PlatformIO](https://platformio.org/).

```bash
# build
pio run

# flash + open serial monitor (replace NNN with your /dev/cu.usbmodemNNN)
pio run -t upload --upload-port /dev/cu.usbmodemNNN && pio device monitor
```

First clean build takes ~7–8 min (large U8g2 + LibSSH + BLE); incremental
builds are ~1–3 min.

### Host-side shell tweak (optional)

The deck exports `LC_DECK=1` and `LC_DECK_NERD=1`, so you can branch your
prompt for the small screen. Append to `~/.zshrc`:

```zsh
if [[ -n $LC_DECK ]]; then
  if [[ -z $LC_DECK_NERD ]]; then   # no nerd glyphs -> compact prompt
    precmd_functions=(); preexec_functions=()
    unset RPS1 RPROMPT
    PROMPT='%~ $ '
  fi
  PROMPT_EOL_MARK=""
  export DECK=1
fi
```

---

## Roadmap

- Battery gauge calibration (GPIO4 ADC, divider ratio unknown)
- Tailscale / WireGuard mesh (currently local network only)
- OTA update over WiFi
- PCF85063 RTC (currently relying on NTP)
- Audio (ES8311 / ES7210 mics) — hardware present, not yet wired up

---

## Design journal

This started as a "what is a cyberdeck" question and turned into a hands-on
electronics project. The reasoning behind the hardware choices, the
clamshell-vs-modular detours and the split into terminal / player / RF-sniffer
projects is captured in [`docs/cyberdeck.md`](docs/cyberdeck.md).

---

## License

Built for learning and for the joy of making. The 802.15.4 sniffer is
strictly **passive capture on your own network** — no attacks, no injection.

> _A license file has not been added yet._
