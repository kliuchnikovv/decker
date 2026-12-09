# Phase 2 result — C6 network gateway

C6 is an autonomous network co-processor for the deck: WiFi provisioned from
the deck over the control channel, NAPT egress, Tailscale tunnel on the C6,
mode switch via NVS + reboot.

## Tasks (all code + build gates PASS)

| Task | Deliverable | Commit |
|---|---|---|
| 1 | Gateway fw + NVS boot-mode dispatch | `98211a8` |
| 2 | WiFi NVS store + autoconnect (variant-b radio side) | `4ed64f5` |
| 3 | Control channel (line-framed JSON over PPP) + protocol spec + hardening | `f1fcafd`, `8eb7cff` |
| 4 | MicroLink `MapRequest → CONNECTED` fix (PSRAM-less buffer sizing) | `540284e` |
| 5 | MicroLink tunnel in gateway fw + `status`/`vpn` live | (this commit) |

## Build / footprint (Task 5, full gateway)
- `pio run -e c6-gateway` → **[SUCCESS]**.
- Firmware **1,138,509 B** (~1.14 MB) — fits the 3 MB factory partition with room.
- Static RAM 44,280 B. Free internal heap at runtime ~195 KB after MicroLink
  CONNECTED (measured on the c6-microlink stand, Task 4) — budget OK.

## On-hardware state
- Tunnel (MicroLink over WiFi) verified to reach **`ML_STATE_CONNECTED`** on the
  c6-microlink stand (Task 4, C6 @ `/dev/cu.usbmodem1101`): register OK →
  MapResponse parsed → long-poll → DERP connected, 6 peers.
- The gateway binary integrates the same MicroLink with the Task-4 buffer fix;
  its end-to-end run is the deferred **human hardware gate** (Task 5 Step 5).

## Deferred (needs the soldered C6↔S3 link on the bench)
- **100.x data-path** (Task 5 Step 2): MicroLink's WG is a raw lwIP netif with a
  socket-only public API (no `esp_netif` handle for `esp_netif_napt_enable`), so
  the data-path is a **socket proxy over PPP**, co-designed with **Phase 3
  Task 6** (S3's `vpn_tcp_connect`). Not shippable/validatable C6-side alone —
  see the ruling block in `src/c6_vpn.c`.
- End-to-end acceptance (SSH from S3 to a `100.x` host through C6; `vpn` down
  while `ping 8.8.8.8` from S3 still 4/4) runs once both chips are on the PC.

## Provisioning note
- Tailscale auth-key is read from NVS namespace `c6cfg` key `tskey` (never
  committed, never logged). With no key the tunnel stays `idle` and plain NAPT
  egress is unaffected. Provision via serial console or a future control cmd.

## Open item (not a blocker)
- Sniffer image unification (spec §8): the `sniffer` boot branch is still a stub;
  the sniffer fw now lives at `decker-sniffer/`.
