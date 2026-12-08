// C6 control channel: a line-framed JSON server over the eppp PPP link, so the
// S3 deck can drive WiFi (scan/connect/forget/list), read/toggle VPN, and
// switch the C6 boot mode — the deck-side of design variant b.
//
// Wire protocol: docs/superpowers/specs/2026-12-08-c6-control-channel-protocol.md
// (the authoritative contract; the Phase-3 S3 client implements the same grammar).
#pragma once

#include "esp_netif.h"

#ifdef __cplusplus
extern "C" {
#endif

// Start the TCP/JSON control server bound to the eppp server netif's IP
// (default 192.168.11.1) port 7777. Call after the eppp link is up. Spawns a
// listener task; non-blocking.
void c6_control_start(esp_netif_t *eppp_netif);

#ifdef __cplusplus
}
#endif
