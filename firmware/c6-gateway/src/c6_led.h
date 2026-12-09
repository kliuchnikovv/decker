// Onboard WS2812 status LED (GPIO8). One pixel encodes WiFi + VPN state by
// color; see c6_led.c for the mapping. Call once from gateway_run().
#pragma once

void c6_led_start(void);
