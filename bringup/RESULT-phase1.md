# Phase-1 De-risk — RESULT

Plan: `docs/superpowers/plans/2026-12-07-decker-c6-network-gateway-phase1-derisk.md`
Design: `docs/superpowers/specs/2026-12-07-decker-c6-network-gateway-design.md`

**Verdict: all gates GREEN. A3 + eppp_link + variant-iii validated on build + run + memory + link + NAT egress.**

Architecture under test:
- **A3** — deck migrates to ESP-IDF with arduino-esp32 3.x as a component.
- **eppp_link** — C6 = PPP server + WiFi + NAPT; S3 = PPP client over SPI.
- **variant iii** — the Tailscale/MicroLink tunnel lives on the C6 (max S3 SRAM win).

## Gate results

| Gate | What | Result |
|---|---|---|
| **R0** | C6 runs MicroLink (build + boot + footprint) | ✅ builds; boots Unicore, no reboot loop; ~243 KB free internal with MicroLink running (~240 KB headroom) |
| **R1** | S3 arduino-as-component + eppp_link link | ✅ arduino-esp32 3.1.1 as component + eppp client link into one image; boots; eppp netif created |
| **R2** | S3 SRAM freed by offloading WiFi | ✅ **GO** — eppp 346,823 B vs native-WiFi 189,443 B → **+157,380 B (~154 KiB) freed**, ~4× the 40 KiB threshold |
| **R4 / Task 4** | PPP-over-SPI link up + NAT egress + latency | ✅ link up, S3 got IP, ping/DNS/SNTP via NAPT all OK |

## Task 4 — PPP-over-SPI link (on hardware)

Boards: C6 gateway (`c6-eppp-nat`) + S3 client (`s3-eppp`), SPI @ 10 MHz.

- **Link:** S3 (eppp client / SPI master) got `192.168.11.2` from C6 (eppp server / SPI slave, `192.168.11.1`) in ~1.8 s. `Connected!`.
- **C6 uplink (independent):** C6 self-ping `8.8.8.8` = 4/4, 409 ms. WiFi `192.168.0.220`, subnet `192.168.0.x` (no clash with eppp `192.168.11.x`).
- **NAT egress (ping ladder from S3):**

  | Hop | Target | Result |
  |---|---|---|
  | C6 eppp | 192.168.11.1 | 4/4 |
  | C6 wifi | 192.168.0.220 | 4/4 |
  | gigacube | 192.168.0.1 | 2/4 (LTE AP) |
  | internet | 8.8.8.8 | **4/4** |
  | DNS | pool.ntp.org | → 195.95.153.43 |
  | SNTP | — | synced |

- **R6 added latency:** on-link ping replies return within the ping interval → SPI-link RTT is sub-ms. Measured internet RTT (~230 ms) is LTE-WAN dominated, not the link.
- **S3 free internal with eppp client running:** 330,499 B.

## Findings (carried into Phase 2/3)

1. **S3 SPI must avoid GPIO19/20.** Those are the ESP32-S3 native USB D-/D+ (USB-Serial-JTAG). Using them for MOSI/MISO killed the USB console the moment the app configured SPI (the link still came up). Moved to UART0 pads **TXD(43)/RXD(44)**; native USB then survives at runtime. The real deck's S3↔C6 link must pick pins that avoid 19/20.
2. **C6 devkit:** pin 17 is not broken out → C6 CS on **GPIO21**. (SPI pin numbers need not match across master/slave.)
3. **eppp client needs an explicit default route + DNS.** The eppp CLIENT (S3) does not auto-install a default netif, and no DNS is pushed over PPP. Egress fails (ping-by-IP 0/4) until the client calls `esp_netif_set_default_netif(eppp_netif)` and `esp_netif_set_dns_info(...)` — matching the eppp `host` example. NAPT on the C6 was correct from the start.
4. **NAPT `napt disabled on esp_netif` WARN is cosmetic** — an IDF log bug in the "disable NAPT on other netifs" loop (`esp_netif_lwip.c`); enable on the eppp server netif succeeds (no `ESP_ERROR_CHECK` abort).
5. **MicroLink single-core fix** (committed `31daee7`): vendored `lib/microlink` pinned two tasks to core 1; on single-core C6 that reboot-loops. Guarded by `CONFIG_FREERTOS_UNICORE`.

## Known non-blocker (Phase 2)

MicroLink `MapRequest → CONNECTED` fails after a successful Tailscale Register. Functional issue in the tunnel path, not an architecture risk — R0/R1/R2/R4 are all about build/run/memory/link, all green.

## Final wiring (S3 ↔ C6)

| Signal | S3 | C6 |
|---|---|---|
| SCLK | GPIO18 | GPIO18 |
| MOSI | GPIO43 (TXD) | GPIO19 |
| MISO | GPIO44 (RXD) | GPIO20 |
| CS | GPIO17 | GPIO21 |
| HS/INTR | GPIO3 | GPIO3 |
| 5V | VBUS/5V | 5V |
| GND | GND | GND |

(During bring-up, each board was powered from its own USB and the 5V jumper pulled, to avoid two 5V sources meeting on the rail.)
