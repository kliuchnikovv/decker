# Decker C6 Network Gateway — Phase 3 (S3 Deck Port to A3 + eppp Client) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Перевести рабочую прошивку деки (S3: `deck_core` + приложения `app-*`, сейчас Arduino/PlatformIO) на A3 (ESP-IDF + arduino-esp32 3.x как компонент), заменить родной сетевой стек S3 (native WiFi-драйвер + MicroLink/WireGuard на S3) на eppp-клиент к C6-шлюзу, сохранив полный UX настроек WiFi/VPN (вариант b, теперь проксируется на C6) и не деградировав SSH/mosh/экран/клаву.

**Architecture:** Билд-система деки меняется на IDF-проект с `framework = "arduino, espidf"` (pioarduino 53.03.11, подтверждён в Phase-1 Task 2). Прикладной код (`deck_core`, `app-*`, U8g2, LibSSH, BLE) продолжает звать Arduino-API. Сетевой слой S3 заменяется: вместо native `esp_wifi` + `lib/microlink` на S3 — `eppp_link` CLIENT поверх SPI к C6 (PPP default route + ручной DNS, как в Phase-1 finding #3). WiFi-радио и туннель живут на C6 (Phase 2). UX настроек WiFi/VPN (`settings.cpp` экраны + `wifi.cpp`) переписывается с прямых вызовов `WiFi.*`/`WiFiMulti` на клиент control-канала C6 (`…c6-control-channel-protocol.md`). `vpn_tcp_connect`/`vpn_is_up`/`vpn_is_tailnet_ip` переплюмбятся: SSH к `100.x` идёт обычным `connect()` по PPP default route, C6 заворачивает в tailnet. Сырой WireGuard (`lib/deck_core/vpn.cpp`) и S3-`lib/microlink` выпиливаются.

**Tech Stack:** pioarduino `espressif32` 53.03.11 (arduino-esp32 3.1.1 + ESP-IDF 5.3.2), `framework = "arduino, espidf"`, `espressif/eppp_link` (client), U8g2, `ewpa/LibSSH-ESP32`, MosheSP32 (mosh), NimBLE 2.x + HID (ревалидация R4), component-manager.

**Spec:** `docs/superpowers/specs/2026-12-07-decker-c6-network-gateway-design.md`
**Control-protocol (вход):** `docs/superpowers/specs/2026-12-08-c6-control-channel-protocol.md` (из Phase-2 Task 3)

**Depends on:** **Phase 2 завершена** — C6-шлюз с control-каналом (`192.168.11.1:7777`), WiFi-провижном, туннелем и маршрутом `100.x`. Порядок из design §9: C6-шлюз → порт app S3. Также Phase-1 `bringup/s3-eppp` — референс рабочего eppp-клиента (SPI master, default route + DNS).

## Global Constraints

- **A3-тулчейн пиновать:** pioarduino `platform = https://github.com/pioarduino/platform-espressif32/...@53.03.11` (arduino 3.1.1 / IDF 5.3.2), `framework = arduino, espidf` (dual = arduino-as-component). НЕ stock `espressif32` (там arduino 2.0.17). Подтверждено Phase-1 Task 2.
- **S3 — 16 МБ флеша, octal-PSRAM `qio_opi`** (GPIO 26–37 зарезервированы, недоступны для линка). Партиция под большой бинарь (эквивалент текущего `huge_app.csv`, без OTA).
- **SPI-линк S3↔C6 — реальные пины деки, НЕ пины тест-стенда.** Phase-1 стенд: S3 SCLK18/MOSI43/MISO44/CS17/INTR3. Финальные пины деки выбрать **избегая GPIO19/20** (native USB D-/D+, Phase-1 finding #1 — SPI на них убивает USB-консоль в рантайме) И занятых декой: ST7305 SCK11/MOSI12/DC5/CS40/RST41, I²C SDA13/SCL14, колесо Wire1 SDA1/SCL2, + занятые из design §6 (0,1,2,4,5,8,9,10,11,12,13,14,16,18,40,41,45,46; 43/44 — физически свободны). Финал фиксируется в Task 4 с распайкой.
- **`REGISTER_APP` должен выжить в IDF-component-сборке.** В Arduino-сборке это держал `lib_archive = no` (apps-architecture §5): регистраторы — статические конструкторы, никем явно не вызванные; при архивации в `.a` линкер их выбрасывает и приложение молча пропадает из лаунчера. В IDF-мире эквивалент — `WHOLE_ARCHIVE`/`-u` или сборка app как отдельных компонентов без мёртвой секции. Решается в Task 3, критерий = лаунчер показывает ВСЕ приложения.
- **WiFi-креды по линку в открытом виде НЕ ходят** (анти-цель design §2): пароль уходит на C6 в `connect`-команде по PPP-линку (локальный провод раскладушки) — приемлемо по дизайну; пароли не хранятся на S3 и не логируются.
- **Не деградировать рабочее:** SSH/mosh/экран/клава/колесо/BLE должны работать после каждой миграционной задачи — это анти-цель дизайна. Каждый гейт включает «лаунчер + базовый SSH живы».
- **Никаких секретов в репозитории.**

## Review Focus

- **Приложение молча пропало из лаунчера** (регистратор вырезан архивацией в новой сборке) → Task 3, критерий «лаунчер показывает Terminal/SSH/BT Keyboard/Settings/Sniffer».
- **C6 недоступен на boot** (C6 выключен/не спарен/линк down) → дека всё равно грузится в лаунчер, сетевой UX показывает «gateway offline», не виснет (Task 4, тест: поднять S3 без C6).
- **Смена шрифта на живой SSH-сессии** всё ещё реразмечает сетку (`set_term_font_cb`) под новой сборкой (Task 3, тест: сменить Font во время сессии).
- **Латентность набора через PPP→SPI→C6→WiFi** в реальной деке (R6) — интерактивный ввод не «залипает» (Task 7, полевой тест: добавочный RTT незаметен, ориентир <~5–10 мс).
- **Mosh поверх eppp-маршрута** (scrollback/repaint) всё ещё работает — раньше mosh был S3-local (Task 6, тест: mosh-сессия к хосту, scrollback колесом).

---

### Task 1: Вернуть репозитории `app-*` в дерево + базовый pre-migration билд

**Files:**
- Restore (вне этого репо, рядом): `../app-terminal`, `../app-btkbd`, `../app-ssh`, `../MosheSP32`, `../app-sniffer` по путям из `platformio.ini` `lib_deps` (сейчас `symlink://../app-*`)
- Verify: `platformio.ini` (пути symlink резолвятся)

**Interfaces:**
- Consumes: ничего (first task).
- Produces: рабочее дерево, где текущая Arduino-сборка (`[env:rlcd-deck]`) собирается — эталон для сравнения после миграции.

- [ ] **Step 1: Критерий приёмки.** PASS = (а) все `symlink://../app-*` из `platformio.ini` резолвятся; (б) `pio run -e rlcd-deck` (текущий Arduino 2.0.17) собирается `[SUCCESS]`; (в) 👤 на деке лаунчер показывает Terminal/SSH/BT Keyboard/Settings/Sniffer. Это замороженный эталон поведения.
- [ ] **Step 2: 👤 HUMAN — восстановить репы.** Пользователь кладёт `app-terminal/btkbd/ssh/sniffer` + `MosheSP32` по путям `lib_deps` (их местоположение — открытый пункт spec §8; это блокер порта). Подтвердить `ls ../app-*`.
- [ ] **Step 3: Эталонная сборка.** Run: `pio run -e rlcd-deck`. Expected: `[SUCCESS]`. Записать baseline: размер флеша, и (с железа) что лаунчер полон.
- [ ] **Step 4: Зафиксировать эталон.** Записать в `docs/superpowers/plans/phase3-baseline.md`: версии (arduino 2.0.17/IDF 4.4.7), размер бинаря, список приложений в лаунчере. (Коммитить только если репы — субмодули/внешние; сам app-код не коммитится в этот репо.)

```bash
git add docs/superpowers/plans/phase3-baseline.md
git commit -m "docs(phase3): pre-migration baseline (Arduino 2.0.17) recorded"
```

---

### Task 2: Ревалидация BLE на arduino-esp32 3.x — NimBLE 2.x + HID (R4), изолированный спайк

**Files:**
- Create: `bringup/s3-ble/` — IDF+arduino-component спайк (pioarduino 53.03.11), `src/main.cpp`
- Research target: замена `t-vk/ESP32 BLE Keyboard@0.3.2` + `NimBLE-Arduino@1.4.3` (пин 1.4.x ломается на ядре 3.x)

**Interfaces:**
- Consumes: A3-тулчейн (Phase-1 Task 2).
- Produces: выбранный BLE-HID-стек под ядро 3.x (NimBLE 2.x + конкретный HID-форк/замена) — вход для Task 3; знание, какие символы `deck::ble_*`/`BK_*` сохраняются.

- [ ] **Step 1: Критерий приёмки.** PASS = под A3-тулчейном: (а) проект с NimBLE 2.x + HID-клавой собирается и линкуется; (б) 👤 устройство рекламируется, телефон пэйрится; (в) нажатия (буквы, Enter, стрелки, Ctrl/Shift-модификаторы) доходят до телефона. Это ревалидация узла, который в A1 держался на пине NimBLE 1.4.x.
- [ ] **Step 2: Выбрать стек.** Исследовать: t-vk BLE Keyboard под NimBLE 2.x (форк/патч) vs. `ESP32-NimBLE-Keyboard` vs. нативный esp-nimble HID. Критерий выбора — минимум правок потребителей `deck::ble_*` (значения `BK_LCTRL..BK_RIGHT` должны сохраниться, т.к. они реэкспортятся из `BleKeyboard.h`, apps-architecture §3). Зафиксировать выбор комментарием в `src/main.cpp`.
- [ ] **Step 3: Скаффолд спайка.** `bringup/s3-ble` с выбранным стеком: advertise + HID-репорт по таймеру (слать `a`, Enter, стрелку, Ctrl+c). `platformio.ini` = A3 (framework `arduino, espidf`, pioarduino 53.03.11).
- [ ] **Step 4: Сборка (гейт).** Run: `pio run -e s3-ble`. Expected: `[SUCCESS]` (линковка NimBLE 2.x + HID под ядро 3.x = kill-критерий R4; при провале — эскалация, т.к. блокирует Task 3).
- [ ] **Step 5: 👤 HUMAN — прошить, спэйрить, проверить ввод.** Прошить S3, спэйрить телефон, подтвердить приём букв/Enter/стрелок/модификаторов.
- [ ] **Step 6: Закоммитить.** Результаты + выбранный стек → `bringup/s3-ble/RESULT.md`.

```bash
git add bringup/s3-ble
git commit -m "spike(s3): BLE HID revalidated on arduino-esp32 3.x + NimBLE 2.x (R4)"
```

---

### Task 3: Миграция сборки деки на A3 (native WiFi + MicroLink ПОКА на месте) — линк + boot + полный лаунчер

**Files:**
- Modify: `platformio.ini` (`[env:rlcd-deck]` → A3: pioarduino 53.03.11, `framework = arduino, espidf`)
- Create: `CMakeLists.txt`, `sdkconfig.defaults`, `src/CMakeLists.txt`, `partitions.csv`, `idf_component.yml` (IDF-проект, как `bringup/s3-eppp`)
- Modify: `lib/deck_core/ble.cpp` (на стек BLE из Task 2)
- Modify: component-подключение `app-*`/U8g2/LibSSH под IDF-сборку

**Interfaces:**
- Consumes: эталон (Task 1), BLE-стек (Task 2), `bringup/s3-eppp` как референс IDF+arduino-component структуры (Phase-1 Task 2: `custom_component_remove` лишнего arduino-bundle, `src/CMakeLists` без явного `REQUIRES arduino`).
- Produces: дека собирается/грузится под A3 со ВСЕМ прикладным стеком; сетевое поведение не меняется (native WiFi на S3 ещё жив). Это kill-гейт миграции.

- [ ] **Step 1: Критерий приёмки.** PASS = (а) `pio run -e rlcd-deck` под A3 линкуется в один образ (arduino-component + U8g2 + LibSSH + NimBLE2 + deck_core + app-*); (б) грузится; (в) 👤 лаунчер показывает ВСЕ приложения (регистраторы `REGISTER_APP` выжили); (г) экран/клава/колесо живы; (д) базовый SSH к LAN-хосту по WiFi работает (сеть ещё native). FAIL линковки = откат A3→A1 (design §7 R1 fallback).
- [ ] **Step 2: Конвертировать билд-систему.** По образцу `bringup/s3-eppp`: `CMakeLists.txt` + `src/CMakeLists.txt` (bare `idf_component_register`, `src` = main-компонент), `sdkconfig.defaults` (16MB, `qio_opi`, USB-CDC console, `BOARD_HAS_PSRAM`), `partitions.csv` (как huge_app). `idf_component.yml`: arduino-esp32 3.x. Перенести `build_flags` (`-DBOARD_HAS_PSRAM`, `-DARDUINO_USB_CDC_ON_BOOT=1`). Применить `custom_component_remove` для ненужного arduino-bundle (rainmaker/insights/esp-sr/zigbee — Phase-1 Task 2 finding).
- [ ] **Step 3: Решить судьбу `REGISTER_APP` под IDF.** `lib_archive = no` в IDF не существует; обеспечить сохранение статических регистраторов: подключить `app-*` как IDF-компоненты с `WHOLE_ARCHIVE` (или линк-флаг `-Wl,--whole-archive` для их объектов / `idf_component_register(... WHOLE_ARCHIVE)`). Критерий — Step 1(в).
- [ ] **Step 4: Переключить BLE на стек Task 2.** Обновить `lib/deck_core/ble.cpp` + зависимости в сборке; сохранить публичные `deck::ble_*` и `BK_*` значения неизменными (apps-architecture §3) — приложения `app-btkbd` не трогать.
- [ ] **Step 5: Сборка (kill-гейт).** Run: `pio run -e rlcd-deck`. Expected: `[SUCCESS]`. При конфликте символов arduino↔component/lwip — зафиксировать, пометить миграцию под риском, рассмотреть A1-фолбэк.
- [ ] **Step 6: 👤 HUMAN — прошить и проверить регресс.** Прошить деку. Expected: лаунчер полон; экран/клава/колесо/BLE-пэйринг; SSH к LAN-хосту (сеть ещё native WiFi); смена Font во время SSH-сессии реразмечает сетку (`set_term_font_cb`).
- [ ] **Step 7: Закоммитить.**

```bash
git add platformio.ini CMakeLists.txt sdkconfig.defaults partitions.csv idf_component.yml src/CMakeLists.txt lib/deck_core/ble.cpp
git commit -m "build(deck): migrate to A3 (IDF + arduino-3.x component), BLE on NimBLE 2.x"
```

---

### Task 4: Заменить сетевой слой S3 на eppp-клиент (снять native WiFi-драйвер + S3-MicroLink)

**Files:**
- Create: `lib/deck_core/net_link.h`, `lib/deck_core/net_link.cpp` (eppp-клиент: SPI master, default route + DNS)
- Modify: `lib/deck_core/wifi.cpp` (убрать прямой `esp_wifi`/`WiFiMulti` драйвер; `wifi_connected/rssi/ssid` теперь читают линк/статус C6)
- Modify: `lib/deck_core/core_main.cpp` (в `deck_setup` запускать `net_link` вместо native WiFi init)
- Modify: `platformio.ini`/`idf_component.yml` (добавить `espressif/eppp_link` client)

**Interfaces:**
- Consumes: A3-сборка (Task 3); `bringup/s3-eppp/src/main.cpp` как референс (`eppp_connect` SPI master → `esp_netif_set_default_netif` + `esp_netif_set_dns_info` — Phase-1 finding #3).
- Produces:
  - `bool net_link_start(void);` — поднять eppp-клиент (SPI master, финальные пины деки), default route + DNS; false если линк не поднялся.
  - `bool net_link_up(void);` — состояние PPP-линка к C6.
  - `deck::wifi_connected()/wifi_rssi()/wifi_ssid()` — теперь отражают WiFi C6 (через control `status`, кэш; Task 5 даёт клиент).

- [ ] **Step 1: Критерий приёмки.** PASS = (а) дека грузится, `net_link_start` поднимает PPP к C6, получает IP `192.168.11.2`; (б) SSH к LAN-хосту идёт через PPP default route (не через S3-WiFi — его больше нет); (в) C6 выключен/линк down → дека всё равно в лаунчере, не виснет, `net_link_up()==false`; (г) 👤 замер: `heap_caps_get_free_size(MALLOC_CAP_INTERNAL)` вырос ~на 154 КБ против эталона Task 1 (реализация R2-выигрыша на реальной деке).
- [ ] **Step 2: 👤 HUMAN — распайка линка на деке.** Выбрать финальные SPI-пины деки (Global Constraints: избегать 19/20 и всех периферийных), распаять 7 проводов C6↔S3 ≤10 см через петлю раскладушки, прозвонить. Зафиксировать пины в `net_link.cpp` комментарием + в `bringup/RESULT-phase1.md` (раздел «deck final wiring»).
- [ ] **Step 3: Реализовать `net_link.{h,cpp}`.** Портировать eppp-клиент из `bringup/s3-eppp` (SPI master, финальные пины, `eppp_connect` → default route + DNS). Неблокирующая обёртка: если C6 нет — вернуть false, не висеть в `deck_setup`.
- [ ] **Step 4: Выпилить native WiFi-драйвер с S3.** Из `wifi.cpp` убрать `esp_wifi`/`WiFiMulti`-инициализацию и скан/коннект (UX-часть уедет на control-канал в Task 5 — пока оставить `wifi.cpp` компилируемым заглушками `wifi_connected/rssi/ssid`). Снять S3-`lib/microlink`/native-WiFi из `build_flags`/`lib_deps`.
- [ ] **Step 5: Сборка.** Run: `pio run -e rlcd-deck`. Expected: `[SUCCESS]`, бинарь меньше (ушли WiFi-драйвер + S3-microlink).
- [ ] **Step 6: 👤 HUMAN — прошить, замерить SRAM, проверить egress + деградацию.** Прошить. Expected: PPP up, SSH к LAN через линк; free internal ~+154 КБ (сверить с эталоном Task 1); при выключенном C6 — лаунчер жив. Записать `sram_on_deck` в `bringup/RESULT-phase1.md`.
- [ ] **Step 7: Закоммитить.**

```bash
git add lib/deck_core/net_link.h lib/deck_core/net_link.cpp lib/deck_core/wifi.cpp lib/deck_core/core_main.cpp platformio.ini idf_component.yml bringup/RESULT-phase1.md
git commit -m "feat(deck): replace S3 native WiFi stack with eppp client to C6 (R2 SRAM win realized)"
```

---

### Task 5: Переделать UX настроек сети (вариант b) на control-канал C6 — WiFi scan/connect/known + Tailscale статус/тоггл

**Files:**
- Create: `lib/deck_core/c6_client.h`, `lib/deck_core/c6_client.cpp` (клиент control-протокола: TCP к `192.168.11.1:7777`, JSON-кадры)
- Modify: `lib/deck_core/settings.cpp` (экраны `SS_SCAN`/`SS_WIFI`/`SS_KNOWN`/`SS_NETWORK`/Tailscale: вместо `WiFi.*` — вызовы `c6_client`)
- Modify: `lib/deck_core/wifi.cpp` (`wifi_connected/rssi/ssid` + known-store теперь через `c6_client`/кэш статуса)
- Modify: `lib/deck_core/status_bar.cpp` (сила сигнала/SSID из кэша C6)

**Interfaces:**
- Consumes: `net_link` (Task 4) — PPP поднят; **`docs/superpowers/specs/2026-12-08-c6-control-channel-protocol.md`** (Phase-2 Task 3) — грамматика команд.
- Produces (клиент control-протокола):
  - `bool c6_scan(c6_net_t *out, int max, int *n);` (SSID+rssi+known)
  - `bool c6_connect(const char *ssid, const char *pass);`
  - `bool c6_forget(const char *ssid);`
  - `int  c6_known(char ssids[][33], int max);`
  - `bool c6_status(c6_status_t *out);` (wifi up/ssid/rssi/ip + vpn state/vpn_ip) — дёргается периодически, результат кэшируется для статус-бара и `deck::wifi_*`.
  - `bool c6_vpn_enable(bool on);`

- [ ] **Step 1: Критерий приёмки.** PASS = на деке Settings→Network: (а) WiFi→`Scan & connect` показывает список сетей (из C6), коннект заводит сеть на C6; (б) `Known networks` показывает сохранённое на C6, `*` на активной; (в) экран WiFi-статуса показывает живой SSID/IP/RSSI C6; (г) статус-бар (сигнал+SSID) отражает C6; (д) Tailscale-тоггл/статус доходит до C6 и показывает `connected`/`vpn_ip`. (Анти-цель: потеря скана/коннекта с экрана — не допустить.)
- [ ] **Step 2: Реализовать `c6_client.{h,cpp}`.** TCP-клиент к `192.168.11.1:7777`, сериализация/разбор JSON-кадров (`\n`-framed, ≤512 B) по protocol-спеку; таймауты; если `net_link_up()==false` — все вызовы возвращают false/`offline`.
- [ ] **Step 3: Переписать WiFi-UX в `settings.cpp`.** `start_scan`/`ss_tick_scan`/`ss_render_scanning` → `c6_scan`; `SS_WIFI` статус → `c6_status`; `SS_KNOWN` → `c6_known`/`c6_forget`; коннект → `c6_connect`. Убрать прямые `WiFi.scanNetworks/status/SSID/localIP/RSSI`. Сохранить ту же навигацию/рендер (колесо, hints `[key] action`).
- [ ] **Step 4: Переписать Tailscale-ветку.** `SS_NETWORK`→Tailscale и `deck::vpn_set_enabled` → `c6_vpn_enable` + статус из `c6_status`. (Data-path — Task 6.)
- [ ] **Step 5: Привязать `deck::wifi_*` и статус-бар к кэшу C6.** `wifi_connected/rssi/ssid` + `status_bar.cpp` берут последний `c6_status`. Периодический опрос в core-loop (не чаще ~раз в 2–5 с, чтобы не грузить линк).
- [ ] **Step 6: Сборка.** Run: `pio run -e rlcd-deck`. Expected: `[SUCCESS]`.
- [ ] **Step 7: 👤 HUMAN — прошить и прогнать WiFi/VPN UX.** Прошить (C6-шлюз Phase-2 поднят). Проверить весь критерий Step 1 на экране деки: скан, коннект к новой сети, known, статус, статус-бар, Tailscale-тоггл.
- [ ] **Step 8: Закоммитить.**

```bash
git add lib/deck_core/c6_client.h lib/deck_core/c6_client.cpp lib/deck_core/settings.cpp lib/deck_core/wifi.cpp lib/deck_core/status_bar.cpp
git commit -m "feat(deck): WiFi/VPN settings UX over C6 control-channel (variant b)"
```

---

### Task 6: Переплюмбовать SSH→tailnet data-path (`vpn_tcp_connect`/`vpn_is_up`/`vpn_is_tailnet_ip`) через C6

**Files:**
- Modify: `lib/deck_core/tailscale.cpp` (реализация `vpn_tcp_connect`/`vpn_is_up`/`vpn_is_tailnet_ip`)
- Delete: `lib/deck_core/vpn.cpp` (сырой WireGuard — замещён дизайном, spec §8) + S3-`lib/microlink` из сборки
- Modify: `lib/deck_core/deck_core.h` (комментарии к `vpn_*` под новую семантику; сигнатуры сохранить)
- Verify: `app-ssh` не трогается (использует только публичные `deck::vpn_*`)

**Interfaces:**
- Consumes: `net_link` default route (Task 4), C6-маршрут `100.x` + SNAT (Phase-2 Task 5), `c6_status` vpn-state (Task 5).
- Produces (семантика сохранённых сигнатур `deck_core.h`):
  - `int vpn_tcp_connect(uint32_t ip, uint16_t port, uint32_t timeout_ms);` — теперь ОБЫЧНЫЙ `connect()` к `100.x` по PPP default route (C6 заворачивает в tailnet); больше не инициирует WG-хендшейк на S3. Возвращает fd или -1.
  - `bool vpn_is_up();` — из `c6_status().vpn.state == connected`.
  - `bool vpn_is_tailnet_ip(uint32_t ip);` — без изменений (ip ∈ 100.64.0.0/10), как route-hint.
  - `crypto_handshake_lock/unlock` — теперь no-op на S3 (DERP-TLS ушёл на C6); оставить как безопасные заглушки (apps не трогать).

- [ ] **Step 1: Критерий приёмки.** PASS = (а) дека по SSH заходит на `100.x` tailnet-хост end-to-end через C6 (как раньше, но туннель на C6); (б) `vpn_is_up()` ⇔ C6 `vpn connected`; (в) SSH к LAN-хосту (не tailnet) по-прежнему работает; (г) `app-ssh` не менялся и собирается. (Анти-цель: деградация рабочего SSH/mosh.)
- [ ] **Step 2: Переписать `vpn_tcp_connect`.** В `tailscale.cpp`: открыть обычный TCP `connect()` к `ip:port` по default route (PPP→C6); timeout; вернуть fd для `SSH_OPTIONS_FD`. Убрать весь S3-side MicroLink/WG-handshake код.
- [ ] **Step 3: `vpn_is_up`/`crypto_handshake_*`.** `vpn_is_up` ← `c6_status`; `crypto_handshake_lock/unlock` → no-op (одно SHA-железо S3 больше не делит DERP-TLS). Сигнатуры и значения `deck_core.h` неизменны.
- [ ] **Step 4: Выпилить мёртвый код.** Удалить `lib/deck_core/vpn.cpp` (сырой WG) и S3-`lib/microlink`/`lib/wireguard_lwip` из `platformio.ini`/`build_flags`/`lib_deps`. Проверить, что ничего из core/app на них не ссылается (grep `wireguard`, `microlink`, `vpn_` вне `tailscale.cpp`).
- [ ] **Step 5: Сборка.** Run: `pio run -e rlcd-deck`. Expected: `[SUCCESS]`, `app-ssh` без правок.
- [ ] **Step 6: 👤 HUMAN — прошить и проверить SSH в tailnet + LAN + mosh.** Прошить. Expected: SSH к `100.x` хосту через C6; SSH к LAN-хосту; mosh-сессия живёт, scrollback колесом работает (Review Focus).
- [ ] **Step 7: Закоммитить.**

```bash
git rm lib/deck_core/vpn.cpp
git add lib/deck_core/tailscale.cpp lib/deck_core/deck_core.h platformio.ini
git commit -m "feat(deck): route SSH to tailnet via C6; drop S3 WireGuard/MicroLink (variant iii)"
```

---

### Task 7: Полевая валидация + подтверждение SRAM + чистка и документация

**Files:**
- Modify: `CLAUDE.md`, `docs/apps-architecture.md` (новая сетевая архитектура: eppp-клиент, C6-шлюз, control-канал; `vpn.cpp` удалён)
- Create: `bringup/RESULT-phase3.md` (полевые результаты)
- Verify: `git grep` на мёртвые ссылки (native WiFi, S3 microlink, wireguard)

**Interfaces:**
- Consumes: всё из Task 3–6.
- Produces: подтверждённый полевой профиль + обновлённая документация. Это выходной гейт Phase 3.

- [ ] **Step 1: Критерий приёмки.** PASS = 👤 полевой сценарий: дека на батарее + телефон-хотспот (C6 к нему через `c6_connect`) → SSH в tailnet-хост через C6; (а) интерактивный набор без заметного лага (R6, добавочный RTT незаметен); (б) mosh-сессия + scrollback; (в) смена шрифта/темы на лету; (г) free internal на деке ~+154 КБ против эталона Task 1; (д) `git grep` не находит мёртвых native-WiFi/S3-microlink/wireguard ссылок в собираемом коде.
- [ ] **Step 2: 👤 HUMAN — полевой прогон.** Выполнить сценарий Step 1 на реальной деке через хотспот. Записать наблюдения (лаг набора, mosh, SRAM) в `bringup/RESULT-phase3.md`.
- [ ] **Step 3: Чистка.** `git grep -n 'WiFiMulti\|esp_wifi_\|microlink\|wireguard'` по `lib/deck_core` и `src` → убрать оставшиеся мёртвые ссылки/инклюды/флаги. Пересобрать: `pio run -e rlcd-deck` = `[SUCCESS]`.
- [ ] **Step 4: Документация.** Обновить `CLAUDE.md` (§3 Settings→WiFi/VPN теперь на C6; §4 — WireGuard `vpn.cpp` выпилен; добавить C6-шлюз + eppp + control-канал) и `docs/apps-architecture.md` (deck_core сетевой слой = `net_link` + `c6_client`).
- [ ] **Step 5: Закоммитить.**

```bash
git add CLAUDE.md docs/apps-architecture.md bringup/RESULT-phase3.md lib/deck_core platformio.ini
git commit -m "docs+chore(deck): phase-3 field results + remove dead S3 network code"
```

---

## Выход Фазы 3

Task 1 (репы+эталон) + Task 2 (BLE R4) + Task 3 (миграция A3, полный лаунчер) + Task 4 (eppp-клиент, native WiFi снят, R2-выигрыш реализован) + Task 5 (WiFi/VPN UX на control-канал, вариант b) + Task 6 (SSH→tailnet через C6, WG выпилен) + Task 7 (полевой тест + чистка) = дека работает как тонкий IP-клиент за C6-шлюзом, с сохранённым полевым UX WiFi/VPN и свободной ~154 КБ внутренней SRAM. Любой FAIL kill-гейта (линк миграции Task 3 / BLE Task 2) → откат A3→A1 по design §7.
