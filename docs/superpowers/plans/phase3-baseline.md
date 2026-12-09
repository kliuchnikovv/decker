# Phase 3 baseline — A3 toolchain (not arduino-2.0.17)

User chose "straight to A3" (the frozen arduino-2.0.17 baseline is not
reproducible on this machine — `platform = espressif32` resolves to the
pioarduino fork; A3 is the FIXED target anyway). So the baseline recorded here
is the **A3 build**, which is both the reference and the Phase-3 migration goal.

## Toolchain (resolved)
- platform: `espressif32` → **pioarduino 53.3.11**
- framework-arduinoespressif32 **3.1.1**
- framework-arduinoespressif32-libs **5.3.0** (ESP-IDF 5.3, mbed TLS 3.x)
- toolchain xtensa-esp-elf 13.2.0

## Build (`pio run -e rlcd-deck`) — **[SUCCESS]**
- Firmware **1,651,152 B** — 52.5% of the 3 MB huge_app partition.
- Static RAM **96,404 B** (29.4% of 320 KB).
- All apps link in (lib_archive=no keeps REGISTER_APP registrars):
  app-terminal, app-btkbd, app-ssh, app-sniffer (+ Settings in deck_core),
  MosheSP32, MicroLink, wireguard_lwip.

## Changes needed to build under A3 (vs the lost arduino-2.0.17 tree)
1. `platformio.ini`: `symlink://../app-*` → `../decker-*` (repos live under the
   decker-* dir names; library.json ids stay app-*). MosheSP32 unchanged;
   decker-audio-stt stays commented (mic off).
2. `lib/mbedtls_chachapoly_compat/src/common_compat.h` — the compat shim is
   STILL required (arduino-3.1.1's prebuilt mbedtls also omits ChaCha/Poly) but
   its vendored 2.28 sources had to be reconciled with mbed TLS 3.x headers:
   - `#define MBEDTLS_ALLOW_PRIVATE_ACCESS` — 3.x wraps context members in
     MBEDTLS_PRIVATE(); the 2.28 sources read `ctx->queue` etc. directly.
   - no-op `MBEDTLS_INTERNAL_VALIDATE` / `MBEDTLS_INTERNAL_VALIDATE_RET` — 3.x
     removed the parameter-validation feature the 2.28 sources reference.

## What this does NOT yet prove (deferred hardware gates — chips not on PC)
- Boot without crash on the S3 deck under A3.
- Full launcher on-screen (Terminal / SSH / BT Keyboard / Settings / Sniffer).
- BLE HID at runtime (NimBLE 1.4.x compiled under A3; runtime unverified — this
  is Phase-3 Task 2's concern; no move to NimBLE 2.x was needed to build).
- WiFi / SSH / MicroLink tunnel behaviour under A3.

## Effect on the Phase-3 plan
The A3 migration was far smaller than the plan feared: the platform already
resolves to A3 and only the mbedtls shim needed reconciling. Tasks 1 and 3 are
satisfied at the BUILD level by this green build; their on-hardware halves (boot,
launcher, BLE) remain the deferred human gates. Next substantive code work:
Task 4 (replace the S3 native WiFi stack with the eppp client).
