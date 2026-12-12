// C6 sniffer role — 802.15.4 promiscuous RX, streamed to the deck over UART.
//
// Ported from the standalone c6-sniffer/ project (which was hardware-verified
// on channel 20 against the user's Zigbee network) into the unified gateway
// firmware, so one C6 image serves both roles and the role is chosen by the
// NVS flag in c6_mode.c.
//
// WIRING — the same soldered wires as the gateway's eppp SPI link. The solder
// fixes the DIRECTION of each wire, not its function, so the UART roles are
// the mirror image of the SPI roles on the same two pads:
//
//   wire S3_43 <-> C6_19 : SPI carried S3->C6 (MOSI) -> UART: S3 TX -> C6 RX
//   wire S3_44 <-> C6_20 : SPI carried C6->S3 (MISO) -> UART: C6 TX -> S3 RX
//
// So: S3 GPIO43 = TX, S3 GPIO44 = RX; C6 GPIO19 = RX, C6 GPIO20 = TX.
//
// In gateway mode those same pads carry SPI (C6 GPIO19 = MOSI, GPIO20 = MISO);
// in sniffer mode they carry UART. The roles are mutually exclusive — the C6
// has a single 2.4 GHz radio shared by WiFi6/BLE/802.15.4, so the gateway and
// the sniffer can never run at the same time (design spec §2: "снифер ⊻ сетевой
// шлюз"). See docs/superpowers/plans/2026-12-12-decker-c6-dual-role-sniffer-gateway.md.
//
// NOTE: on the ESP32-C6 the native USB pins are GPIO12/13, NOT 19/20 (that is
// the ESP32-S3). GPIO19/20 are ordinary GPIOs here (SDIO_CLK / SDIO_DATA0),
// so the USB-Serial-JTAG console used for provisioning keeps working.
//
// RX path notes (carried over from the standalone project):
//   * esp_ieee802154_receive_done() runs in ISR context. uart_write_bytes() and
//     snprintf() are NOT ISR-safe (the UART driver takes a FreeRTOS mutex), so
//     the callback only extracts fields and hands a small struct to the task
//     via xQueueSendFromISR(); all formatting and UART writes happen in task
//     context.
//   * esp_ieee802154_receive_handle_done(frame) MUST be called after a frame is
//     consumed, to release its slot back to the driver's small fixed-size RX
//     pool. Without it the pool fills after a handful of frames and the radio
//     silently stops delivering new ones.
//   * RX-only: this module never transmits. No esp_ieee802154_transmit() call
//     exists anywhere in it.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Bring up the 802.15.4 promiscuous receiver and stream frames to the deck.
// Never returns in normal operation (runs until reboot).
void c6_sniffer_run(void);

// Console command "ch": with no argument prints the current channel,
// "ch <11..26>" jumps to that channel, "ch +" / "ch -" step one channel.
// Every change also emits the "# channel hop -> N" line to the deck, exactly
// like a BOOT-button press.
int c6_sniffer_channel_cmd(int argc, char **argv);

#ifdef __cplusplus
}
#endif
