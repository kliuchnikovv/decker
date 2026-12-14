// net_link — S3 network uplink over the eppp (PPP-over-SPI) link to the C6
// gateway. Replaces the S3-side native WiFi driver (Task 4): the C6 owns the
// radio + NAPT, the S3 is a thin PPP client and reaches the LAN/internet through
// the link's default route. See docs/apps-architecture.md / phase3 plan Task 4.
//
// The C6 runs one role at a time: gateway (WiFi + NAPT + tailnet) XOR sniffer
// (802.15.4 promiscuous RX). The deck selects which transport to use on the
// shared GPIO43/44 wires with net_link_mode_t.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <Arduino.h>

// Which role the C6 is expected to be running. Persisted in the deck's NVS
// (namespace "decklink", key "mode") and read at boot.
//
// The C6's own flag lives on the C6 (firmware/c6-gateway, namespace "c6cfg",
// key "mode"). Both must be set consistently; the C6 is switched FIRST,
// because the control channel that could carry the request rides on eppp and
// is therefore gone once the C6 is in sniffer mode.
typedef enum {
  NET_LINK_MODE_GATEWAY = 0,  // eppp PPP over SPI (default; the deck's network)
  NET_LINK_MODE_SNIFFER = 1,  // plain-text UART on the same GPIO43/44 pads
} net_link_mode_t;

// Why the link is (not) up. The status bar shows this so the user can tell
// "the C6 is unplugged" from "the C6 is in sniffer mode" from "the C6 is up
// but has no WiFi" — a bare "no link" hides all three.
typedef enum {
  NET_LINK_STATE_DOWN = 0,      // link task not started / link not up yet
  NET_LINK_STATE_CONNECTING,    // eppp client is talking to the C6
  NET_LINK_STATE_UP,            // PPP up, default route installed
  NET_LINK_STATE_SNIFFER_ROLE,  // deck is in sniffer role: no eppp by design
} net_link_state_t;

// Current link state (for the status bar).
net_link_state_t net_link_state(void);

// ---- auto role-switch ----

// Ask the C6 to switch to sniffer role. Works only from gateway role: the
// control channel that carries the request rides on the PPP link, which does
// not exist while the C6 is in sniffer role.
//
// The C6 acks, persists its flag and reboots; the deck then listens on GPIO44
// for the C6's "# role=sniffer" announcement and follows it automatically
// (tearing the eppp link down and handing GPIO43/44 to the UART).
//
// Returns true when the request was delivered; false when it could not be
// (no PPP link, or the deck is already in sniffer role).
bool net_link_request_sniffer(bool start_listener = true);

// Ask the C6 to switch back to the gateway role. Used from sniffer role,
// where the control channel is unavailable (it rides on the PPP link, and in
// sniffer role there is no PPP server): the request goes out over the UART,
// which is bidirectional.
bool net_link_request_gateway(void);

// True once the C6 has announced (over the wire) that it is in sniffer role.
bool net_link_c6_is_sniffer(void);

// Report a "# role=..." line that arrived on the wire. The sniffer app parses
// the line (it owns the UART) and calls this; the core then follows the C6
// into sniffer role if it had asked for the switch.
//
// Exposed so an app that drains the link can hand the announcement over
// instead of racing a second reader for the same bytes.
void net_link_notify_c6_role(bool is_sniffer);

// Bring the eppp SPI client up to the C6, NON-BLOCKING: spawns a background task
// that runs eppp_connect() (which blocks until the link is up or retries while
// the C6 is absent), then installs the default route + DNS. Returns true once the
// task is spawned — NOT once the link is up (use net_link_up for that), so
// deck_setup never stalls on a missing/powered-down C6. Idempotent: a second call
// while a link task is already running is a no-op.
//
// In NET_LINK_MODE_SNIFFER this does NOT start eppp: the GPIO43/44 pads are left
// to the sniffer app's UART. Returns true (nothing to start).
bool net_link_start(void);

// True once the PPP link to the C6 is up and carrying the default route; false
// before that and whenever the C6/link is down. Always false in sniffer mode.
bool net_link_up(void);

// ---- role flag ----

// The role the deck is currently configured for (read from NVS on first call,
// then cached). Defaults to gateway.
net_link_mode_t net_link_mode_get(void);

// Persist the role. Takes effect after a reboot (the transport is chosen at
// boot, and the C6 must be switched to match).
bool net_link_mode_set(net_link_mode_t m);

// USB-serial console command handler: "mode gateway" | "mode sniffer" | "mode"
// (query). Wired into the deck's Serial REPL in core_main.cpp.
void net_link_serial_exec_line(const String &line);
