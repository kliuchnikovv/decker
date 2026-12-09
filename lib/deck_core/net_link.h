// net_link — S3 network uplink over the eppp (PPP-over-SPI) link to the C6
// gateway. Replaces the S3-side native WiFi driver (Task 4): the C6 owns the
// radio + NAPT, the S3 is a thin PPP client and reaches the LAN/internet through
// the link's default route. See docs/apps-architecture.md / phase3 plan Task 4.
#pragma once

// Bring the eppp SPI client up to the C6, NON-BLOCKING: spawns a background task
// that runs eppp_connect() (which blocks until the link is up or retries while
// the C6 is absent), then installs the default route + DNS. Returns true once the
// task is spawned — NOT once the link is up (use net_link_up for that), so
// deck_setup never stalls on a missing/powered-down C6. Idempotent: a second call
// while a link task is already running is a no-op.
bool net_link_start(void);

// True once the PPP link to the C6 is up and carrying the default route; false
// before that and whenever the C6/link is down.
bool net_link_up(void);
