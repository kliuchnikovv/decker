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

## Hardware gates still open

- No `/dev/cu.usbmodem*` or `/dev/tty.usbmodem*` ports were visible during this
  session, so neither firmware was flashed or exercised on the soldered pair.
- The on-device launcher/settings UX, scan/connect, VPN status, LAN SSH, and
  tailnet SSH have not been rechecked after these final changes.
- Internal free heap on the deck was not remeasured; the Phase-1 estimate was
  about +157 KB over native WiFi, but that is not a Phase-3 on-device result.
- Tailnet Mosh UDP and MagicDNS are implemented in firmware, but have not yet
  been exercised on the soldered pair. The UDP proxy supports one active Mosh
  endpoint at a time.

Do not mark Phase 3 complete until the hardware checks pass, including tailnet
Mosh UDP and MagicDNS through the PPP link.
