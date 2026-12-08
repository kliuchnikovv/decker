# Decker C6 Network Gateway — Phase 2 (C6 Gateway Productization) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Превратить Phase-1 bring-up `c6-eppp-nat` в рабочую прошивку C6-шлюза: eppp PPP-сервер + NAPT, WiFi-провижн на самом C6 с управлением по control-каналу с деки (вариант b), туннель MicroLink/Tailscale на C6 до состояния `ML_STATE_CONNECTED` (вариант iii), и переключатель снифер⇄шлюз (NVS-флаг + reboot).

**Architecture:** Одна прошивка C6 (`firmware/c6-gateway/`, framework espidf, БЕЗ arduino), промотнутая из `bringup/c6-eppp-nat`. При загрузке читает NVS-флаг режима и в режиме `gateway` поднимает: WiFi STA из NVS-хранилища сетей (автоконнект/ретрай) → eppp SPI-slave (PPP-сервер, `192.168.11.1`) → NAPT на eppp-netif → MicroLink поверх WiFi-netif. S3-трафик к `100.64.0.0/10` маршрутизируется в tailnet-netif под identity C6 (SNAT). Control-канал — line-framed JSON по TCP на `192.168.11.1:7777` поверх уже поднятого PPP; через него дека делает scan/connect/forget/list/status WiFi, читает/переключает VPN и режим C6. Секреты (WiFi-пароли, tailnet auth-key) живут только в NVS C6, по линку в открытом виде не ходят.

**Tech Stack:** ESP-IDF 5.3.x (platform `espressif32` pioarduino-линия, framework espidf, таргет esp32-c6, 4MB), `espressif/eppp_link` (server, SPI slave) через component-manager, вендорная `lib/microlink` (+ `lib/wireguard_lwip`), cJSON (core в IDF 5.3), NVS, lwIP NAPT.

**Spec:** `docs/superpowers/specs/2026-12-07-decker-c6-network-gateway-design.md`

**Depends on:** Phase 1 (`bringup/RESULT-phase1.md`) — GREEN. База: `bringup/c6-eppp-nat` (WiFi STA + eppp slave + NAPT) и `bringup/c6-microlink` (MicroLink собирается/грузится/footprint ~243 КБ free, одноядерный фикс закоммичен `31daee7`).

## Global Constraints

- **C6 — 4 МБ флеша.** `board_upload.flash_size=4MB` + `board_build.flash_size=4MB` + `sdkconfig` `CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y` + `partitions.csv` (single factory app `0x300000` = 3 МБ, без OTA — как в `bringup/c6-microlink`). Сборка под 8 МБ = бутлуп.
- **Платформа/ядро:** `espressif32` pioarduino-линия, дающая **IDF 5.3.x** (как в `bringup/c6-eppp-nat`). НЕ официальный `espressif32@7.0.1` (тот тянет IDF 6.0.1 + mbedtls 4.x/TF-PSA → MicroLink не собирается: в Phase-1 Task 1 пин откатили к IDF 5.3.x).
- **MicroLink под IDF 5.3.x** требует в `sdkconfig.defaults`: `CONFIG_MBEDTLS_CHACHA20_C=y`, `CONFIG_MBEDTLS_POLY1305_C=y`, `CONFIG_MBEDTLS_CHACHAPOLY_C=y` (иначе undefined `mbedtls_chachapoly_*` при линковке — Phase-1 Task 1). Одноядерный фикс (`ML_TASK_SECONDARY_CORE` под `CONFIG_FREERTOS_UNICORE`, `ml_udp.c` → `tskNO_AFFINITY`) уже в `lib/microlink` (`31daee7`) — не трогать.
- **C6 без PSRAM:** потолок ~30 пиров tailnet; большие MapResponse (100 КБ+) ограничены внутренней кучей (есть ~240 КБ headroom после WiFi+MicroLink).
- **Никаких секретов в репозитории:** WiFi-пароли и `tskey-auth-...` подаются на исполнении (serial-команда провижна / menuconfig-local / control-канал) и живут в NVS C6; не коммитятся. `secrets.h` остаётся в `.gitignore`.
- **NAPT — на eppp SERVER-netif** (как в `bringup/c6-eppp-nat` и официальном примере eppp slave). WARN `napt disabled on esp_netif` — косметический баг лога IDF, не ошибка (Phase-1 finding #4).
- **C6 one-role-at-a-time:** в режиме шлюза снифер не собран/не запущен; переключение — через reboot в нужный режим.
- **Рабочую деку (S3) не трогаем** — весь Phase 2 на C6.

## Review Focus

- **WiFi-креды неверны / AP пропал** → C6 ретраит автоконнект и НЕ подвешивает шлюз/control-канал (Task 2, тест: заведомо неверный пароль → C6 крутит реконнект, control-канал отвечает `status`).
- **Малформный/переразмерный кадр в control-канале** → C6 не падает, парсер ограничен по длине и отбрасывает мусор (Task 3, тест: отправить обрезанный и сверхдлинный кадр → `error`, сокет жив).
- **Большой MapResponse (100 КБ+) без PSRAM** → приём ограничен по памяти, не OOM-рестарт (Task 4, тест: проверка остатка кучи во время fetch-peers на реальном tailnet, ≥ запас).
- **NVS-флаг режима пуст/битый** → безопасный дефолт `gateway`, без бутлупа (Task 1, тест: стереть NVS → грузится в gateway).
- **tailnet auth-key просрочен/невалиден** → VPN остаётся down, но WiFi-egress через NAPT продолжает работать (путь NAPT независим от туннеля) (Task 5, тест: пустой/битый ключ → `vpn=down`, `ping 8.8.8.8` с S3 всё равно 4/4).

---

### Task 1: Промоут шлюза в прошивку `firmware/c6-gateway/` с NVS-диспатчем режима при загрузке

**Files:**
- Create: `firmware/c6-gateway/` — копия структуры `bringup/c6-eppp-nat` (`platformio.ini` env `c6-gateway`, `CMakeLists.txt`, `partitions.csv`, `sdkconfig.defaults`, `src/CMakeLists.txt`, `src/idf_component.yml`)
- Create: `firmware/c6-gateway/src/main.c` (точка входа + boot-диспатч)
- Create: `firmware/c6-gateway/src/c6_mode.h`, `firmware/c6-gateway/src/c6_mode.c` (чтение/запись NVS-флага режима)

**Interfaces:**
- Consumes: ничего (first task фазы). База — `bringup/c6-eppp-nat/src/main.c` (WiFi STA + `eppp_listen` + `esp_netif_napt_enable`).
- Produces:
  - `typedef enum { C6_MODE_GATEWAY = 0, C6_MODE_SNIFFER = 1 } c6_mode_t;`
  - `c6_mode_t c6_mode_get(void);` — читает NVS namespace `"c6cfg"` ключ `"mode"` (u8); отсутствует/вне диапазона → `C6_MODE_GATEWAY`.
  - `esp_err_t c6_mode_set(c6_mode_t m);` — пишет флаг (для Task 3 SET_MODE).
  - `void gateway_run(void);` — весь путь режима шлюза (WiFi → eppp server → NAPT → [MicroLink в Task 5]); вызывается из `app_main` когда режим gateway.

- [ ] **Step 1: Критерий приёмки (вместо юнит-теста).** Комментарий в начале `src/main.c`: PASS = (а) `pio run -e c6-gateway` собирается под esp32c6/4MB; (б) грузится без reboot-loop; (в) при пустом NVS стартует в `C6_MODE_GATEWAY` и логирует `c6-gw: mode=gateway`; (г) WiFi STA + eppp server + NAPT поднимаются как в Phase-1 (регресс не допущен).
- [ ] **Step 2: Скопировать базу.** Перенести `bringup/c6-eppp-nat/` → `firmware/c6-gateway/`, переименовать env в `c6-gateway`, сохранить 4MB-флаги, `partitions.csv`, `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`. Проверить, что `dependencies.lock` тянет `espressif/eppp_link` тот же, что в Phase 1.
- [ ] **Step 3: NVS-диспатч режима.** Реализовать `c6_mode.{h,c}` (сигнатуры из Interfaces). В `app_main`: `nvs_flash_init()` → `c6_mode_get()` → `switch`: `C6_MODE_GATEWAY` → `gateway_run()`; `C6_MODE_SNIFFER` → залогировать `mode=sniffer; sniffer image not unified yet` и `esp_restart`-заглушку (реальная интеграция снифера — открытый пункт spec §8, зависит от восстановления прошивки снифера; здесь только безопасная ветка-заглушка). Вынести код Phase-1 (WiFi+eppp+NAPT) в `gateway_run()`.
- [ ] **Step 4: Сборка (гейт).** Run: `pio run -e c6-gateway`. Expected: `[SUCCESS]`, образ ≤ 3 МБ (как c6-microlink ~1 МБ + eppp).
- [ ] **Step 5: 👤 HUMAN — прошить и наблюдать.** Пользователь подключает C6 по USB. Run: `pio run -e c6-gateway -t upload` + читать USB-JTAG-консоль. Expected: `Unicore app`, `mode=gateway`, WiFi up, `eppp_listen: waiting...`, `gw alive`, rst count = 0. Стереть NVS (`idf.py erase-flash` / `esptool erase_region`) и повторить — всё ещё `mode=gateway`.
- [ ] **Step 6: Закоммитить.**

```bash
git add firmware/c6-gateway
git commit -m "feat(c6-gateway): productize gateway fw with NVS boot-mode dispatch"
```

---

### Task 2: WiFi-провижн на C6 — NVS-хранилище сетей + автоконнект (замена hardcoded `secrets.h`)

**Files:**
- Create: `firmware/c6-gateway/src/c6_wifi.h`, `firmware/c6-gateway/src/c6_wifi.c`
- Modify: `firmware/c6-gateway/src/main.c` (`gateway_run` зовёт `c6_wifi_start()` вместо инлайн-STA из Phase-1)

**Interfaces:**
- Consumes: `gateway_run()` из Task 1.
- Produces (control-каналу Task 3 и Task 5):
  - `#define C6_WIFI_MAX 8`
  - `typedef struct { char ssid[33]; char pass[64]; } c6_wifi_entry_t;`
  - `void c6_wifi_start(void);` — грузит сети из NVS namespace `"wifi"` (ключи `n`, `s0..s7`, `p0..p7` — тот же формат, что S3 `wifi.cpp`), поднимает STA, запускает фоновую задачу автоконнекта/ретрая (как `WiFiMulti`: перебор известных по RSSI, реконнект каждые ~10 с).
  - `int c6_wifi_list(c6_wifi_entry_t *out, int max);` — известные сети (без паролей наружу: пароль не отдаётся в `list`).
  - `esp_err_t c6_wifi_add(const char *ssid, const char *pass);` — upsert в NVS (вытеснение старейшей при переполнении, как `wifi_add_or_update`).
  - `esp_err_t c6_wifi_forget(const char *ssid);`
  - `int c6_wifi_scan(char ssids[][33], int8_t *rssi, int max);` — синхронный скан, вернуть число найденных.
  - `bool c6_wifi_connected(void);` `int8_t c6_wifi_rssi(void);` `void c6_wifi_ssid(char *out, int cap);` `void c6_wifi_ip(char *out, int cap);`

- [ ] **Step 1: Критерий приёмки.** PASS = (а) заведённая в NVS сеть → C6 автоконнектится на boot без `secrets.h`; (б) после коннекта NAPT-egress с S3 работает (регресс Phase-1 не допущен); (в) заведомо неверный пароль → C6 крутит реконнект, не виснет, `c6_wifi_connected()==false`.
- [ ] **Step 2: Реализовать `c6_wifi.{h,c}`.** NVS-формат сетей совместим с S3 `lib/deck_core/wifi.cpp` (namespace `"wifi"`, `n`/`sK`/`pK`). STA + event-хендлеры (START/ DISCONNECTED → reconnect, GOT_IP → бит), задача автоконнекта с перебором известных. Убрать зависимость `gateway_run` от `secrets.h` (оставить только как dev-fallback за `#ifdef`, значения не коммитить).
- [ ] **Step 3: Первичный провижн (dev).** Добавить временную serial/console-команду `wifi add <ssid> <pass>` (через `esp_console` или простой разбор stdin) для заведения первой сети без деки; пометить `// bootstrap only — superseded by control-channel (Task 3)`.
- [ ] **Step 4: Сборка.** Run: `pio run -e c6-gateway`. Expected: `[SUCCESS]`.
- [ ] **Step 5: 👤 HUMAN — прошить, провижн, наблюдать.** Прошить C6. Через console завести реальную сеть (`wifi add ...`), reboot. Expected: `wifi up: ip=...` без `secrets.h`; затем (линк с S3 Phase-1 ещё распаян) — с S3 `ping 8.8.8.8` = 4/4. Отдельно: завести неверный пароль → лог реконнекта, шлюз жив.
- [ ] **Step 6: Закоммитить.**

```bash
git add firmware/c6-gateway
git commit -m "feat(c6-gateway): NVS WiFi store + autoconnect (variant-b radio side)"
```

---

### Task 3: Control-канал на C6 (R5) — line-framed JSON по TCP над PPP; scan/connect/forget/list/status/vpn/mode

**Files:**
- Create: `firmware/c6-gateway/src/c6_control.h`, `firmware/c6-gateway/src/c6_control.c`
- Modify: `firmware/c6-gateway/src/main.c` (`gateway_run` стартует `c6_control_start()` после поднятия eppp)
- Create: `docs/superpowers/specs/2026-12-08-c6-control-channel-protocol.md` (контракт протокола — его реализует S3-клиент в Phase 3)

**Interfaces:**
- Consumes: eppp server-netif (`192.168.11.1`) из Task 1; `c6_wifi_*` из Task 2; VPN-статус/тоггл и `c6_mode_set` (Task 1/5).
- Produces (**контракт для Phase-3 Task 5 — зафиксировать дословно в protocol-спеке**): TCP listener на `192.168.11.1:7777`, одно JSON-сообщение на строку (`\n`-framed, ≤ 512 B на кадр, парсер отбрасывает длиннее). Запросы/ответы:
  - `{"cmd":"scan"}` → `{"ok":true,"nets":[{"ssid":"...","rssi":-57,"known":true},...]}`
  - `{"cmd":"connect","ssid":"...","pass":"..."}` → `{"ok":true}` / `{"ok":false,"err":"..."}` (пароль только в запросе, в логи не писать)
  - `{"cmd":"forget","ssid":"..."}` → `{"ok":true}`
  - `{"cmd":"list"}` → `{"ok":true,"known":["ssidA",...]}` (без паролей)
  - `{"cmd":"status"}` → `{"ok":true,"wifi":{"up":true,"ssid":"...","rssi":-57,"ip":"192.168.0.220"},"vpn":{"state":"connected","vpn_ip":"100.x.y.z"}}`
  - `{"cmd":"vpn","enable":true|false}` → `{"ok":true}`
  - `{"cmd":"mode","mode":"gateway"|"sniffer"}` → `{"ok":true}` затем C6 делает `c6_mode_set` + `esp_restart` (ответ уходит ДО reboot)
  - `void c6_control_start(void);`

- [ ] **Step 1: Критерий приёмки.** PASS = с хоста на eppp-подсети (ноутбук на `192.168.11.x` через C6, или S3) по TCP `192.168.11.1:7777`: (а) `scan` возвращает список сетей; (б) `connect` подключает C6 к новой сети; (в) `status` отдаёт живой WiFi+VPN; (г) обрезанный и >512 B кадр → `error`, сокет и шлюз живы.
- [ ] **Step 2: Зафиксировать протокол.** Написать `docs/superpowers/specs/2026-12-08-c6-control-channel-protocol.md` с грамматикой из Interfaces (это вход Phase-3 Task 5). Явно: транспорт — TCP поверх уже поднятого PPP (минимум нового протокола, spec §8); фрейминг `\n`; кодировка UTF-8; таймаут простоя сокета.
- [ ] **Step 3: Реализовать `c6_control.{h,c}`.** BSD-сокет listener (lwIP) на eppp-netif, по кадру: разобрать JSON (cJSON), диспатч на `c6_wifi_*` / VPN / `c6_mode_set`, сериализовать ответ. Границы: длина кадра ≤ 512 B, иначе drop+`error`; битый JSON → `error`; сокет переживает плохой кадр. VPN-ветки — заглушки (`state:"idle"`) до Task 5.
- [ ] **Step 4: Сборка.** Run: `pio run -e c6-gateway`. Expected: `[SUCCESS]`.
- [ ] **Step 5: 👤 HUMAN — прошить и прогнать команды.** Прошить C6. С хоста на eppp-подсети (например `nc 192.168.11.1 7777`, слать JSON-строки): проверить `scan`/`connect`/`list`/`status`; затем обрезанный кадр и 1 КБ мусора → `error`, следующий `status` всё ещё отвечает.
- [ ] **Step 6: Закоммитить.**

```bash
git add firmware/c6-gateway docs/superpowers/specs/2026-12-08-c6-control-channel-protocol.md
git commit -m "feat(c6-gateway): JSON control-channel over PPP (wifi/vpn/mode) + protocol spec"
```

---

### Task 4: MicroLink `MapRequest → CONNECTED` (функциональный фикс туннеля на C6)

> **REQUIRED SUB-SKILL:** Use superpowers:systematic-debugging — это дефект, а не фича; сначала воспроизвести и локализовать, потом чинить.

**Files:**
- Modify: `lib/microlink/src/ml_coord.c` и/или `lib/microlink/src/ml_h2.c` (путь fetch-peers: `do_fetch_peers` ~стр. 1009, `do_start_long_poll` ~стр. 1796, H2-приём `ml_h2.c`)
- Use: `bringup/c6-microlink/` как изолированный стенд (WiFi + MicroLink, без eppp) — чинить там, не в прошивке шлюза
- Create: `bringup/c6-microlink/RESULT-mapreq.md` (лог диагноза + фикса)

**Interfaces:**
- Consumes: `bringup/c6-microlink` (Phase-1: Register OK, одноядерный фикс в `lib/microlink`).
- Produces: `lib/microlink` достигает `ML_STATE_CONNECTED` на C6 и держит long-poll; знание → вход Task 5.

- [ ] **Step 1: Критерий приёмки.** PASS = на `bringup/c6-microlink` после успешного Register: (а) `MapResponse` принят и распарсен без ошибки; (б) `microlink_get_state()` достигает `ML_STATE_CONNECTED`; (в) `microlink_get_peer_count() > 0` при наличии пиров; (г) C6 пингует/открывает TCP к известному `100.x` пиру; (д) остаток внутренней кучи во время fetch-peers ≥ безопасного (не OOM).
- [ ] **Step 2: Воспроизвести и собрать улики.** Прошить `bringup/c6-microlink` с реальными WiFi+auth-key (локально, не коммитить). По серийному логу зафиксировать ТОЧНУЮ точку отказа: таймаут `MapRequest send`? парс `MapResponse JSON parse failed`? пустой `MapResponse`? H2-поток/окно (`WINDOW_UPDATE`)? recv-буфер мал для 100 КБ+ (`ml_h2.c:137`)? Записать гипотезу №1 в `RESULT-mapreq.md`.
- [ ] **Step 3: Фикс по гипотезе.** Внести минимальную правку в найденном месте (напр. recv-timeout/размер окна/аккумуляция Noise-кадров/граница буфера H2). Одна гипотеза за раз.
- [ ] **Step 4: 👤 HUMAN — перепрошить и проверить.** `pio run -e c6-microlink -t upload`, читать лог. Expected: `state=CONNECTED`, `peers=N`. Если нет — вернуться к Step 2 со следующей гипотезой (systematic-debugging, без «пристрелочных» правок).
- [ ] **Step 5: Проверка туннеля + памяти.** С C6 открыть TCP к `100.x` пиру (напр. SSH-порт) через `microlink_tcp_connect`; залогировать `free_internal` во время fetch-peers. Записать результат в `RESULT-mapreq.md`.
- [ ] **Step 6: Закоммитить.** (Правка в вендорной `lib/microlink` — отдельный коммит; одноядерный фикс `31daee7` не трогать.)

```bash
git add lib/microlink bringup/c6-microlink/RESULT-mapreq.md
git commit -m "fix(microlink): reach ML_STATE_CONNECTED on C6 (MapRequest->MapResponse path)"
```

---

### Task 5: MicroLink в прошивке шлюза + маршрут `100.x` с S3 в tailnet (вариант iii, data-path)

**Files:**
- Create: `firmware/c6-gateway/src/c6_vpn.h`, `firmware/c6-gateway/src/c6_vpn.c` (обёртка MicroLink + статус для control-канала)
- Modify: `firmware/c6-gateway/src/main.c` (`gateway_run`: после WiFi+eppp запустить MicroLink), `firmware/c6-gateway/src/c6_control.c` (ветки `vpn`/`status` теперь живые)
- Modify: `firmware/c6-gateway/sdkconfig.defaults` (mbedtls chachapoly флаги; `CONFIG_LWIP_IP_FORWARD`/`LWIP_IPV4_NAPT` уже есть из c6-eppp-nat)
- Modify: `firmware/c6-gateway/CMakeLists.txt` / `src/idf_component.yml` (подключить `lib/microlink` + `lib/wireguard_lwip` как компоненты — как в `bringup/c6-microlink`)

**Interfaces:**
- Consumes: `c6_wifi_*` (Task 2), eppp server-netif + NAPT (Task 1), control-ветки (Task 3), работающий `ML_STATE_CONNECTED` (Task 4), `microlink.h` API.
- Produces:
  - `void c6_vpn_start(const char *auth_key);` — `microlink_init`+`microlink_start` поверх WiFi-netif; auth-key из NVS namespace `"c6cfg"` ключ `"tskey"` (не коммитить).
  - `const char *c6_vpn_state_str(void);` `uint32_t c6_vpn_ip(void);` — для control `status`.
  - `void c6_vpn_set_enabled(bool on);` — для control `vpn`.
  - Маршрутизация: трафик с eppp-клиента (S3) на `100.64.0.0/10` уходит в tailnet через C6 под его identity (SNAT). Решение механизма — ниже Step 2.

- [ ] **Step 1: Критерий приёмки.** PASS = (а) в режиме шлюза MicroLink доходит до `CONNECTED`; (б) с S3 (eppp-клиент) открывается TCP к `100.x` tailnet-хосту через C6 end-to-end; (в) control `status` отдаёт `vpn.state=connected` + `vpn_ip`; (г) при пустом/битом auth-key VPN=down, но `ping 8.8.8.8` с S3 всё равно 4/4 (NAPT-egress независим от туннеля).
- [ ] **Step 2: Решить и реализовать маршрут `100.x`.** В `c6_vpn.c` поднять MicroLink и его WG-netif; добавить правило, по которому пакеты с eppp-netif к `100.64.0.0/10` попадают в WG-туннель с SNAT под адрес C6 (design §4: «дека за C6 через NAT»). Проверить, даёт ли MicroLink lwIP-netif для роутинга, или трафик надо заворачивать прикладным прокси (`microlink_tcp_*`); выбрать меньшее из зол и зафиксировать комментарием. (Это главное проектное решение Task 5 — оставлено билдеру дизайном.)
- [ ] **Step 3: Подключить MicroLink к сборке шлюза.** Перенести component-подключение `lib/microlink`+`lib/wireguard_lwip` и mbedtls-флаги из `bringup/c6-microlink` в `firmware/c6-gateway`. `gateway_run`: `c6_wifi_start` → `eppp_listen` → `esp_netif_napt_enable` → `c6_vpn_start(nvs tskey)` → `c6_control_start`. Оживить `vpn`/`status` ветки control-канала.
- [ ] **Step 4: Сборка (гейт памяти).** Run: `pio run -e c6-gateway`. Expected: `[SUCCESS]`, образ ≤ 3 МБ. Прикинуть/подтвердить, что WiFi+eppp+NAPT+MicroLink влезают в бюджет кучи (Phase-1: ~240 КБ headroom).
- [ ] **Step 5: 👤 HUMAN — прошить и прогнать end-to-end.** Прошить C6 (линк с S3 распаян, auth-key в NVS). Expected: лог `CONNECTED`; с S3 — SSH/TCP к `100.x` хосту проходит через C6; control `status` показывает `vpn connected`. Затем стереть/испортить `tskey` → `vpn down`, но S3 `ping 8.8.8.8` 4/4.
- [ ] **Step 6: Зафиксировать и закоммитить.** Результаты (CONNECTED, end-to-end `100.x`, footprint) → `firmware/c6-gateway/RESULT-phase2.md`.

```bash
git add firmware/c6-gateway
git commit -m "feat(c6-gateway): MicroLink tunnel on C6 + 100.x route for S3 (variant iii)"
```

---

## Выход Фазы 2

Task 1 (шлюз + boot-режим) + Task 2 (WiFi-провижн на C6) + Task 3 (control-канал + protocol-спек) + Task 4 (MicroLink `CONNECTED`) + Task 5 (туннель в шлюзе + маршрут `100.x`) = C6 — автономный сетевой шлюз деки: WiFi провижнится с деки по control-каналу, egress через NAPT, туннель Tailscale на C6, переключение режима по NVS+reboot. Это предусловие **Phase 3** (порт S3 на eppp-клиент): control-протокол (`…c6-control-channel-protocol.md`) и data-path `100.x` — контракты, которые реализует S3-клиент.

Открытый пункт (не блокер Phase 2/3): унификация образа снифера с режимом шлюза в одной прошивке (spec §8) зависит от восстановления прошивки снифера C6 — сейчас ветка `sniffer` в boot-диспатче заглушена.
