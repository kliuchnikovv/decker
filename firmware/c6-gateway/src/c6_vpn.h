#pragma once
#include <stdint.h>
#include <stdbool.h>

// MicroLink (Tailscale) tunnel on the C6 gateway — variant iii: the tunnel
// lives on the C6, over its WiFi STA netif, so the S3 deck rides behind it.
//
// Lifecycle is non-blocking (like c6_wifi_start): c6_vpn_start spawns a task
// that waits for WiFi, then microlink_init+start. The gateway (eppp server +
// NAPT) never waits on the tunnel, and NAPT egress works with the tunnel down.

// Bring the tunnel up. auth_key: if non-NULL/non-empty it is used directly;
// otherwise the key is read from NVS namespace "c6cfg" key "tskey" (never
// committed, provisioned via serial console or the control channel). With no
// key available the tunnel stays down (state "idle") and plain NAPT egress is
// unaffected. Safe to call once from gateway_run.
void c6_vpn_start(const char *auth_key);

// vpn.state string for the control-channel `status` reply, per
// docs/superpowers/specs/2026-12-08-c6-control-channel-protocol.md:
//   idle | wifi_wait | connecting | registering | connected | reconnecting | error
const char *c6_vpn_state_str(void);

// Our tailnet (100.x) IP in host byte order; 0 until connected.
uint32_t c6_vpn_ip(void);

// Runtime enable/disable for the control-channel `vpn` command.
void c6_vpn_set_enabled(bool on);
