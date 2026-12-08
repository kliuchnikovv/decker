# Decker C6 Network Gateway — Phase 1 (De-risk / Bring-up) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Снять три kill-риска (R0/R1/R2) дешёвыми bring-up-прошивками и выдать go/no-go на весь проект «C6 = сетевой шлюз деки», до любой пайки и до порта рабочего app-кода.

**Architecture:** Две отдельные bring-up-прошивки (не трогают рабочую деку): минимальная на C6 (MicroLink под RISC-V) и минимальная на S3 (IDF-проект + arduino-esp32 3.x как компонент + `eppp_link` client). Tasks 1–3 выполняются по одному чипу через USB (без пайки). Task 4 поднимает PPP-over-SPI линк S3↔C6 — только он требует распайки 7 проводов.

**Tech Stack:** ESP-IDF ≥5.3.2, arduino-esp32 3.x (через pioarduino), `eppp_link`, `esp_hosted` 2.11.x-линия (как транзитивная зависимость eppp/wifi_remote, не напрямую), вендорные `lib/microlink` + `lib/wireguard_lwip`, PlatformIO.

**Spec:** `docs/superpowers/specs/2026-12-07-decker-c6-network-gateway-design.md`

## Global Constraints

- **C6 — 4 МБ флеша.** В каждом C6-проекте: `board_upload.flash_size=4MB`, `board_build.flash_size=4MB`, `sdkconfig` `CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y`. Сборка под 8 МБ = бутлуп.
- **IDF ≥5.3.2** (для `eppp_link`/`esp_wifi_remote`). arduino-esp32 **3.x** (не 2.0.17).
- **Octal-PSRAM на S3 (`qio_opi`)** резервирует GPIO **26–37** — не использовать для линка.
- **Никаких секретов в репозитории:** tailnet auth-key и WiFi-креды подаются на этапе исполнения (runtime/serial/menuconfig-local), не коммитятся.
- **Рабочую прошивку деки не трогаем:** все bring-up’ы — отдельные проекты в `bringup/`.
- **C6 one-role-at-a-time:** bring-up C6 работает как шлюз; снифер в это время не собран/не запущен.

## Review Focus

- **C6 бутлуп из-за flash_size** → покрыто Task 1 (критерий «грузится без reboot-loop», проверка 4MB-флагов).
- **C6 reboot-loop из-за task-affinity к Core 1** (одноядерный RISC-V) → Task 1, шаг с одноядерным фиксом.
- **arduino-esp32-как-компонент конфликтует по линковке с eppp_link** (главный гейт A3) → Task 2, критерий линковки = kill-gate A3→A1.
- **Целостность сигнала SPI через петлю раскладушки** (джамперы >10 см, такт через GPIO-matrix, не IO_MUX) → Task 4, старт такта 5–10 МГц + критерий стабильного линка.
- **SNTP/DNS деки не проходят через PPP default route** → Task 4, явные проверки часов и резолва.

---

### Task 1: MicroLink собирается и стабильно работает на C6 (R0)

**Files:**
- Create: `bringup/c6-microlink/platformio.ini` (env `c6-microlink`, esp32-c6, framework espidf, 4MB)
- Create: `bringup/c6-microlink/src/main.c`
- Create: `bringup/c6-microlink/sdkconfig.defaults` (4MB flash, USB-Serial-JTAG console)
- Use as components: `lib/microlink`, `lib/wireguard_lwip` (через `lib_deps` symlink или IDF-компоненты)

**Interfaces:**
- Produces (знание): `builds_c6 ∈ {да,нет}`; `free_internal_after_connect` (байты, `heap_caps_get_free_size(MALLOC_CAP_INTERNAL)` после входа в тайнет); `reboot_loop ∈ {да,нет}`.
- Решает судьбу §5.3: нет сборки / <~140 КБ free → VPN откатывается на S3.

- [ ] **Step 1: Критерий приёмки (вместо юнит-теста).** Зафиксировать в начале `src/main.c` комментарием: PASS = (а) собирается под esp32c6; (б) грузится без reboot-loop; (в) MicroLink `connect` к тайнету через WiFi-хотспот успешен; (г) `free_internal_after_connect ≥ 140*1024`.
- [ ] **Step 2: Скаффолд C6-проекта.** `main.c`: поднять WiFi STA (SSID/pass из `menuconfig`/define, НЕ коммитить значения), инициализировать MicroLink с auth-key (подаётся на исполнении), по событию «connected» напечатать в USB-JTAG-консоль `MALLOC_CAP_INTERNAL` free. `platformio.ini` + `sdkconfig.defaults` с 4MB-флагами и `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`.
- [ ] **Step 3: Сборка.** Run: `pio run -e c6-microlink`. Expected: компилируется для riscv32/esp32c6 без ошибок (крипто refc — переносимо; убедиться, что нет Xtensa-зависимостей).
- [ ] **Step 4: Прошить и наблюдать.** Run: `pio run -e c6-microlink -t upload` (C6 заливается без BOOT-пляски). Читать USB-JTAG-консоль. Expected: нет бесконечных перезагрузок; строка `connected` + число free-heap.
- [ ] **Step 5: Если reboot-loop — одноядерный фикс.** Снять привязку MicroLink-задач к Core 1 (в вендорной `lib/microlink` найти `xTaskCreatePinnedToCore(... CORE 1 ...)`/`ML_TASK_*_CORE`; на C6 только Core 0). Пересобрать, повторить Step 4.
- [ ] **Step 6: Зафиксировать результат и закоммитить.** Записать `builds_c6`, `free_internal_after_connect`, `reboot_loop` в `bringup/c6-microlink/RESULT.md` против критерия Step 1 (это go/no-go для §5.3).

```bash
git add bringup/c6-microlink
git commit -m "spike(c6): microlink bring-up on RISC-V C6 (R0)"
```

---

### Task 2: S3 — IDF + arduino-as-component + eppp_link client линкуется и грузится (R1, софтовая половина)

**Files:**
- Create: `bringup/s3-eppp/` — IDF-проект (CMake), `main/main.cpp`, `CMakeLists.txt`, `sdkconfig.defaults`, `idf_component.yml`
- Depends: arduino-esp32 3.x как компонент; `espressif/eppp_link` (client); цель esp32s3, 16MB flash, octal PSRAM

**Interfaces:**
- Consumes: ничего (first task на S3).
- Produces: `links_s3 ∈ {да,нет}` (ГЛАВНЫЙ гейт A3); `boots_s3`; `netif_created`; базовый `free_internal_baseline`.

- [ ] **Step 1: Критерий приёмки.** PASS = (а) проект с arduino-компонентом И `eppp_link` client линкуется; (б) грузится; (в) создаётся PPP/eppp netif (линк может быть down — C6 ещё нет); (г) печатает `MALLOC_CAP_INTERNAL` free. FAIL линковки на (а) = kill-gate → решение A3→A1.
- [ ] **Step 2: Скаффолд IDF-проекта.** `idf_component.yml`: arduino-esp32 3.x + `espressif/eppp_link`. `main.cpp`: `initArduino()` (подтверждает работоспособность arduino-как-компонента), `eppp_connect()`/client-init с SPI-транспортом (пины-заглушки из §6, линк не обязан подняться), печать free-heap. `sdkconfig.defaults`: 16MB, `qio_opi` PSRAM, USB-CDC console.
- [ ] **Step 3: Сборка (гейт).** Run: `idf.py build` (или `pio run -e s3-eppp`). Expected: линкуется. Если конфликт символов arduino↔eppp/lwip — зафиксировать ошибку, пометить R1-FAIL, остановиться (фолбэк A1 — отдельный спайк).
- [ ] **Step 4: Прошить и наблюдать.** Run: `idf.py -p <port> flash monitor`. Expected: грузится; строка о созданном netif; число free-heap (`free_internal_baseline`).
- [ ] **Step 5: Закоммитить.**

```bash
git add bringup/s3-eppp
git commit -m "spike(s3): IDF + arduino-as-component + eppp client bring-up (R1 sw)"
```

---

### Task 3: Замер освобождённой SRAM на S3 — go/no-go гейт (R2)

**Files:**
- Modify: `bringup/s3-eppp/main/main.cpp` (добавить build-флаг `WITH_NATIVE_WIFI`)
- Create: `bringup/s3-eppp/RESULT.md`

**Interfaces:**
- Consumes: `free_internal_baseline` из Task 2.
- Produces: `sram_delta` = heap(без esp_wifi) − heap(с esp_wifi init+connect); решение go/no-go.

- [ ] **Step 1: Критерий (порог РЕШЁН пользователем).** PASS/GO = `sram_delta ≥ 40*1024`; `<25*1024` → NO-GO (сворачиваемся, рабочую прошивку не трогаем); `25–40 КБ` → решение пользователя. Это изоляция стоимости именно WiFi-драйвера — той части, что уносит eppp/C6. (RAM туннеля в (iii) на S3 вообще не появляется — это дополнительный незанятый headroom, в гейт не входит.)
- [ ] **Step 2: Добавить тумблер.** За `#ifdef WITH_NATIVE_WIFI` — `esp_wifi_init()` + connect к тому же хотспоту; иначе — eppp-путь без native WiFi. В обоих ветках печать `MALLOC_CAP_INTERNAL` free в одной и той же точке (после установления связи).
- [ ] **Step 3: Две сборки + замер.** Собрать/прошить обе ветки, записать free-heap каждой. Run (пример): `pio run -e s3-eppp -t upload` и `pio run -e s3-eppp-wifi -t upload`. Expected: два числа.
- [ ] **Step 4: Посчитать и решить.** `sram_delta = heap_noWifi − heap_withWifi`. Сравнить с порогом Step 1 → GO/NO-GO/эскалация пользователю. Записать в `RESULT.md`.
- [ ] **Step 5: Закоммитить.**

```bash
git add bringup/s3-eppp
git commit -m "spike(s3): measure WiFi-driver SRAM delta, R2 go/no-go gate"
```

**⛔ ГЕЙТ:** при NO-GO (или решении пользователя не продолжать) — Phase 1 завершается здесь, Task 4 и Фазы 2–3 не выполняются.

---

### Task 4: PPP-over-SPI линк S3↔C6 (R1 линк-половина + R6 латентность + R8 SNTP/DNS)

**Files:**
- Create: `bringup/c6-eppp-nat/` — C6-прошивка на базе примера `espressif/eppp_link:slave` + WiFi-NAPT (ещё БЕЗ MicroLink — чистый шлюз)
- Modify: `bringup/s3-eppp/` — реальная SPI-конфигурация eppp client (финальные пины)

**Interfaces:**
- Consumes: eppp client из Task 2/3; eppp slave+NAPT (пример).
- Produces: `link_up`, `s3_got_ip`, `ping_ok`, `dns_ok`, `sntp_ok`, `added_rtt_ms`; финально зафиксированные пины SPI (S3 и C6).

- [ ] **Step 1: Критерий.** PASS = (а) PPP линк поднят; (б) S3 получил IP по PPP; (в) `ping` в интернет через C6 NAPT; (г) DNS резолвит хост; (д) SNTP выставил часы; (е) добавочный RTT на пустом линке в интерактивном эхе <~5–10 мс (R6).
- [ ] **Step 2: 👤 HUMAN — распайка.** Пользователь распаивает 7 проводов SPI по §6 (кандидат: SCLK38/MOSI39/MISO42/CS47/HS48/RST17 + GND; финал фиксируется здесь), короткие равные провода ≤10 см через петлю. Подтвердить прозвонкой.
- [ ] **Step 3: C6-шлюз.** Создать `bringup/c6-eppp-nat/` из примера eppp `slave` + включить NAPT и WiFi STA (креды из menuconfig). Прошить C6. Expected: C6 поднимает WiFi, ждёт PPP-клиента.
- [ ] **Step 4: S3-клиент.** Прописать в `bringup/s3-eppp` финальные SPI-пины, такт стартово 5–10 МГц. Прошить S3. Expected: PPP согласован, `s3_got_ip`.
- [ ] **Step 5: Проверки сети.** С S3: `ping 8.8.8.8` (через NAPT), резолв DNS, SNTP-синк часов. Записать `ping_ok/dns_ok/sntp_ok`.
- [ ] **Step 6: Замер латентности (R6).** Пинг-понг мелких пакетов S3↔C6 на пустом линке, измерить добавочный RTT/джиттер против критерия Step 1. Если заметно в наборе — поднять такт/сменить SPI-режим, перепроверить; если упорно — пометить анти-цель и эскалировать.
- [ ] **Step 7: Зафиксировать и закоммитить.** Финальные пины и все результаты в `bringup/RESULT-phase1.md`.

```bash
git add bringup/c6-eppp-nat bringup/s3-eppp bringup/RESULT-phase1.md
git commit -m "spike: PPP-over-SPI link S3<->C6 up, NAPT egress + latency (R1/R6/R8)"
```

---

## Выход Фазы 1

Прохождение Task 1 (R0 ok) + Task 2 (R1 sw ok) + Task 3 (SRAM ≥ порога) + Task 4 (линк + сеть + латентность ok) = зелёный свет. После этого пишутся отдельные планы:
- **Фаза 2 — C6-шлюз:** добавить MicroLink поверх eppp-slave+NAPT, маршрут `100.x`→NAPT-в-tailnet, переключатель снифер⇄шлюз (NVS-флаг + reboot).
- **Фаза 3 — S3:** миграция рабочей деки на IDF+arduino-компонент, порт app на eppp-netif, control-канал + переделка WiFi-UI (вариант b), ревалидация BLE (NimBLE 2.x + HID), возврат app-реп в дерево.

Любой FAIL kill-гейта → соответствующий откат из дока §7 (R1→A1; R0→VPN на S3).
