# Task 3 — S3 freed-SRAM go/no-go (R2)

**Verdict: GO** — `sram_delta ≈ 157 KB ≫ 40 KB` threshold (~4× margin).

## Method

One project, two build envs, same measurement point (after connectivity):

- `env:s3-eppp`      — A3 model: arduino-as-component + eppp_link SPI client, **no native WiFi** on the S3 (radio lives on the C6).
- `env:s3-eppp-wifi` — current-deck model: native `esp_wifi` init + connect on the S3 (`-DWITH_NATIVE_WIFI`).

Measured `heap_caps_get_free_size(MALLOC_CAP_INTERNAL)` on an ESP32-S3
(8 MB octal PSRAM, IDF 5.3.2 / arduino 3.1.1). WiFi network: same 2.4 GHz
AP used for the C6 bring-up.

## Numbers (bytes of free internal SRAM)

| Point | A3 / eppp (`s3-eppp`) | native WiFi (`s3-eppp-wifi`) |
|---|---|---|
| BEFORE (after initArduino+nvs+netif+event loop) | 349,555 | 310,771 |
| AFTER bring-up (eppp_init / wifi connect+GOT_IP) | 346,823 | 189,443 |

- WiFi driver **static** reservation (BEFORE delta between builds): 349,555 − 310,771 = **38,784 B**
- WiFi driver **dynamic** (init+connect, within the WiFi build): 310,771 − 189,443 = **121,328 B**
- eppp SPI client cost (within the A3 build): 349,555 − 346,823 = 2,732 B

## Gate

```
sram_delta = heap(no esp_wifi) − heap(esp_wifi init+connect)
           = 346,823 − 189,443
           = 157,380 B  ≈ 153.7 KiB
```

Threshold (user-set): ≥ 40 KiB → **GO**. 157 KB is ~4× the bar.

Offloading the WiFi radio/stack from the S3 to the C6 (A3 + eppp, variant
iii) frees ~154 KB of internal SRAM on the S3. The tunnel RAM in variant
(iii) never appears on the S3 at all — additional headroom not counted here.

## Status of Phase-1 gates

- R0 (C6 MicroLink build+run): PASS (single-core fix; ~243 KB free on C6).
- R1 (S3 arduino-as-component + eppp link/boot): PASS.
- R2 (this): **PASS / GO**, ~157 KB freed.
- R6/R8 (PPP-over-SPI link, latency, SNTP/DNS): pending Task 4 (7-wire resolder + both boards).
