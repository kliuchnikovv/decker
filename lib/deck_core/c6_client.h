// c6_client — deck-side client of the C6 control-channel protocol
// (docs/superpowers/specs/2026-12-08-c6-control-channel-protocol.md). The C6
// gateway owns the WiFi radio + tailnet tunnel; the deck drives them over TCP to
// 192.168.11.1:7777 across the eppp link (Task 5). \n-framed JSON, one request →
// one response, ≤2048 B. Every call returns false (offline) when net_link_up() is
// false. Single-threaded: call only from the deck_loop/UI task.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// One scan result row (scan): no passwords are ever carried by the protocol.
struct c6_net_t {
  char ssid[33];
  int  rssi;
  bool known;   // already saved on the C6
};

// Live network status (status). Strings are NUL-terminated and may be empty.
struct c6_status_t {
  bool wifi_up;
  char ssid[33];
  int  rssi;
  char ip[16];
  char vpn_state[16];   // idle|wifi_wait|connecting|registering|connected|reconnecting|error
  char vpn_ip[20];      // 100.x.y.z or empty
  bool vpn_enabled;
  bool vpn_has_key;
};

// Scan for WiFi networks via the C6. Fills up to `max` rows into `out`, writes the
// count to `*n`. Blocking (the C6 runs the scan, ~1-2 s). Returns false on
// offline/timeout/error.
bool c6_scan(c6_net_t *out, int max, int *n);

// Join/save a network on the C6 (upsert + immediate reconnect). `pass == nullptr`
// omits the password field entirely → the C6 keeps the stored credential (used to
// reconnect a known network without knowing its password); `pass == ""` sets an
// empty password (open network). Returns the C6's ok flag.
bool c6_connect(const char *ssid, const char *pass);

// Forget a saved network on the C6. Returns the ok flag (false if not found).
bool c6_forget(const char *ssid);

// List SSIDs saved on the C6 into `ssids` (each ≤32 chars + NUL). Returns the
// count written, or -1 on offline/error.
int  c6_known(char ssids[][33], int max);

// Query live WiFi + VPN status from the C6. Returns false on offline/error.
bool c6_status(c6_status_t *out);

// Ask the C6 to switch role ("gateway" | "sniffer"). The C6 persists the flag
// and reboots into it. Only reachable while the C6 is in gateway role: the
// control channel rides on the PPP link, which does not exist in sniffer role.
//
// Returns true once the C6 has ACKED the request (it acks before rebooting),
// not once the switch has happened.
bool c6_set_mode(const char *mode);

// Enable/disable the tailnet client on the C6. Returns the ok flag.
bool c6_vpn_enable(bool on);
bool c6_vpn_set_auth_key(const char *auth_key);
bool c6_resolve_tailnet(const char *hostname, uint32_t *ip_host_order);

// ---- cached status (for the status bar + deck::wifi_*) ----
// c6_status_poll() refreshes the cache at most once per ~3 s (cheap to call every
// loop); it is a no-op while offline and leaves the last cache in place. The
// cache starts all-zero (wifi_up=false). Never blocks longer than one c6_status().
void c6_status_poll(void);
const c6_status_t *c6_status_cached(void);
