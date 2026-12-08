// C6 boot-mode flag, persisted in NVS. The C6 runs one role at a time
// (design §2 "снифер ⊻ сетевой шлюз"); the mode is read at boot and the
// firmware dispatches to that role. Switching role = write the flag + reboot.
#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    C6_MODE_GATEWAY = 0,  // WiFi STA + eppp PPP server + NAPT (+ MicroLink)
    C6_MODE_SNIFFER = 1,  // 802.15.4 sniffer (image not unified yet — spec §8)
} c6_mode_t;

// Read the persisted mode from NVS namespace "c6cfg", key "mode" (u8).
// Missing key, read error, or out-of-range value -> C6_MODE_GATEWAY (safe
// default: an unprovisioned or corrupted flag must never bootloop).
c6_mode_t c6_mode_get(void);

// Persist the mode flag (used by the control-channel SET_MODE command, Task 3).
esp_err_t c6_mode_set(c6_mode_t m);

#ifdef __cplusplus
}
#endif
