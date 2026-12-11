# Phase 3 migration status

## Build gates

| Target | Toolchain | Result | Static RAM | App image |
|---|---|---:|---:|---:|
| S3 deck | arduino-esp32 3.1.1 as IDF component, IDF 5.3.2 | PASS | 96,136 B | 1,604,800 B |
| C6 gateway | ESP-IDF 5.3.2 | PASS | 44,368 B | 1,148,973 B |

The S3 uses eppp over SPI, with the C6 as its WiFi/NAPT gateway. WiFi scan,
connect, known-network removal/status and VPN settings use the link-local TCP
control channel. Scan and status work run outside the UI loop. The C6 stores WiFi
credentials and the Tailscale auth key in NVS; the key is never logged. If the
deck saves a key while the PPP link is down, its background status worker retries
provisioning when the link returns.

Tailnet TCP is proxied through MicroLink on the C6. The C6 accepts proxy targets
only in `100.64.0.0/10`, and checks that the caller is the PPP peer. Tailnet Mosh
UDP uses the C6's MicroLink UDP API through a separate link-local UDP endpoint;
MagicDNS names are resolved against MicroLink's peer table. Direct LAN and
Internet TCP use the S3's PPP default route.

## Hardware gates

Exercised on the soldered pair (C6 on `/dev/cu.usbmodem1101`, S3 on
`/dev/cu.usbmodem2101`), cold boot of both boards:

- **Tailnet Mosh UDP: PASS.** From a cold boot the deck resolves `pi5.local`
  through the C6's peer table, opens the TCP tunnel through the C6's WireGuard
  proxy, bootstraps `mosh-server` over SSH (port 60006, key parsed), and the
  mosh session comes up: `frames=N connected=1` with the frames flowing
  through the C6's UDP proxy (`:7778` → MicroLink UDP → tailnet → back).
  Reconnecting works; the session survives.
- **MagicDNS: PASS.** `pi5.local` resolves to the peer's tailnet IP via the
  C6's peer table (with a `.local` → short-name fallback). The deck's SSH form
  keeps working with the mDNS name users actually type.
- **Tailnet TCP proxy: PASS.** `WG peer UP: pi5.tail4dbf63.ts.net KEY_OK`,
  `TCP connected to 100.66.209.119:22`, SSH banner `SSH-2.0-OpenSSH_10.0p2`
  received through the proxy.
- **LAN SSH: PASS** (the LAN IP path, over the PPP default route).
- **Launcher / settings UX, WiFi scan/connect, VPN status: not rechecked.**

### Fixes found by the hardware gate

The tailnet path had never been run; the hardware gate exposed four defects,
all fixed and re-verified:

1. NVS-cached peers were never registered with wireguard-lwip, so after a
   reboot no peer had a WireGuard peer at all (`d080520`).
2. `add_peer()` re-added the peer on every update, wiping the live session
   (`d080520`).
3. The MapResponse buffers were sized for a PSRAM target; the C6 has none, and
   the failures were silent (`d080520`, `1199ff4`).
4. The DERPMap is ~90% of the MapResponse body; cJSON materialising it
   exhausted the C6's internal heap, so the parse failed and the tunnel never
   left "reconnecting" (`1199ff4`).
5. The mosh UDP RX callback was never registered with the MicroLink UDP
   socket, so the server's replies were dropped on the C6 (`b5415ee`).

## Still open

- The on-device launcher/settings UX, scan/connect, and VPN status have not
  been rechecked.
- Internal free heap on the deck was not remeasured.
- The UDP proxy supports one active Mosh endpoint at a time.
- The `LWIP_HOOK_IP4_CANFORWARD` deny-hook for the WG netif (required by the
  Phase-2 security ruling) is still not implemented.

