# Decker — Roadmap & Handoff (v2)

Документ с итогами архитектурного разбора, выполненных правок по SSH/сну и согласованным планом развития для передачи следующему агенту.

---

## 1. Текущее железо и ограничения

- **Плата:** Waveshare ESP32-S3-RLCD-4.2 (ESP32-S3, 16 MB Flash, 8 MB PSRAM `qio_opi`).
- **Дисплей:** ST7305, 400×300, 1-bit рефлективный монохром (`U8G2_R1`, SPI: `SCK=11, MOSI=12, DC=5, CS=40, RST=41`).
- **Ввод:**
  - M5Stack CardKB v1.1 (`I2C 0x5F`, питание 5V VBUS, однобайтовый протокол без одновременных нажатий).
  - Колесо прокрутки carotoe M5-Scroll (`I2C 0x40` на `Wire1`: `SDA=GPIO1, SCL=GPIO2`, строго `3.3V`; `reg 0x10` — счётчик ±1, `reg 0x20` — кнопка).
  - Кнопки платы: `GPIO0` (BOOT / light sleep + wake), `GPIO18` (KEY / `K_DICTATE = 0x8D`).
- **Периферия:** ES8311 DAC + ES7210 4-ch mic ADC (I2S заведён в `deck_core.h`, захват 16 kHz / 16-bit в PSRAM до 30 с), SHTC3 (температура/влажность), PCF85063 (RTC).
- **Напарник ESP32-C6 (`GPIO43/44`):**
  - Работает **в одной роли за раз**: `Gateway` (`eppp` PPP-over-SPI + Wi-Fi NAPT + Tailscale MicroLink + Mosh UDP proxy `:7778`) **XOR** `Sniffer` (UART 115200, 802.15.4).
  - Когда C6 в режиме `Sniffer` (или без использования нативного Wi-Fi на S3), **Wi-Fi-радио самого ESP32-S3 свободно** (не инициализируется в `deck_setup()`).
- **Сборка:** PlatformIO (`default_envs = rlcd-deck`), `huge_app.csv` (~3 MB под прошивку), `lib_archive = no` (обязательно для `REGISTER_APP`), приложения — внешние репозитории через `symlink://` (`decker-terminal`, `decker-bt-keyboard`, `decker-ssh`, `decker-sniffer`, `MosheSP32`).
- **Шрифт:** `lib/deck_core/nerd_font_15.c` содержит 767 глифов — перед использованием иконки проверять её наличие в таблице.

---

## 2. Что уже сделано и проверено (сессия 2026-12-13)

1. **Устранён лаг и сбой запуска SSH/Mosh:**
   - `decker-ssh/src/app_ssh.cpp`: уменьшен стек задачи `mosh` с `28 * 1024` до `20 * 1024` (раньше `xTaskCreatePinnedToCore` падал при `largest=27648`; с 20 KB остаётся `stack_free=6784`).
   - `MosheSP32/src/MoshClient.cpp`: разделены `frameDropped` и `isDuplicate` — дублирующиеся пакеты (`is_duplicate_state`) теперь **подтверждаются ACK сразу**, что убрало серии повторных передач от сервера; `poll()` вычитывает до 16 накопившихся UDP-пакетов за один проход (`while`) с единым ACK и единым `onFrame()`.
   - `decker-ssh/src/app_ssh.cpp`: отключён `setWireTrace(false)` по умолчанию, добавлен построчный батчинг ASCII-символов в `sh_render_session()` и **predictive local echo** (мгновенная отрисовка введённых ASCII-символов с подчёркиванием до прихода ответа сервера).
   - `decker/lib/deck_core/core_main.cpp`: вычитка до 4 готовых нажатий CardKB за один тик `deck_loop()`.
   - Проверка на `/dev/cu.usbmodem2101`: быстрый ввод `echo 99\r` (80 мс между клавишами) прошёл с `rtt=36ms`, `rebase=0`, `dup=1`, `pending=0`.

2. **Режим сна, анимации и автотесты:**
   - `decker/lib/deck_core/sleep_policy.h` + `core_main.cpp`: вынесена политика `idle_render_interval_ms(current_app)` (`180 ms` в лаунчере для анимации маскота-кота, `1000 ms` в активных приложениях вроде SSH), `should_enter_light_sleep()` и антидребезг/защита `SleepBtnState::on_wake()`.
   - `decker/test/test_sleep_anim/test_sleep_anim.cpp` + `[env:native]` в `decker/platformio.ini` (при `default_envs = rlcd-deck`): **5/5 тестов PASSED**.
   - `MosheSP32/test/test_e2e/test_e2e.cpp`: `screenText()` теперь ищет вывод по всем строкам экрана, а не только на `cursorRow()`. Все **39/39 тестов PASSED** (`pio test -e native`).

---

## 3. Активный план работ (приоритеты)

### Трек 1: UI / UX (`deck_core`)
- **Лаунчер 2.0 (`launcher.cpp`):** сейчас `row_h = 44` начиная с `y = 96` вмещает ~4–5 приложений без прокрутки. Нужна сетка плиток (например, 3×2 / 4×2) либо скроллируемый список + категории (`Apps | Net/RF | Games | System`).
- **Многозадачность в духе `ren_phone` (NyxOS):**
  - **App Switcher (Suspend/Resume):** при выходе из приложения не вызывать сразу `exit()`/разрыв сессии — держать 2–3 открытых приложения в PSRAM (8 MB достаточно), чтобы SSH/Mosh оставался жив при переключении в другие экраны.
  - **Фоновые сервисы:** лёгкие FreeRTOS-задачи (пассивный WIDS-монитор, таймеры, сенсоры) с общими **Toast-уведомлениями** и `audio_notify()`.
- **Hint Bar + Command Palette:** единая нижняя строка подсказок (12–14 px) и быстрый оверлей поверх любого приложения (инверсия темы, громкость, статус сети/Tailscale, быстрое переключение приложений).
- **Живой экран сна (`catsleep.cpp`):** рядом со спящим котом показывать время, температуру/влажность с SHTC3, заряд и счётчик фоновых алертов.

### Трек 2: Расширение сниффера (`decker-sniffer` + `c6-sniffer`)
Цель — **только пассивное наблюдение** (безопасность, Wi-Fi, BLE, 802.15.4):
- **Wi-Fi на S3 (`esp_wifi_set_promiscuous(true)` + channel hopping 1–13):**
  - Гистограмма загруженности каналов 1–13.
  - Радар точек доступа (SSID, BSSID, канал, RSSI, тип защиты `OPEN/WEP/WPA2/WPA3`).
  - **Probe Requests** (какие сети ищут устройства рядом + OUI производителя).
  - **WIDS-алерты:** всплески `Deauth`/`Disassoc`, появление `Evil Twin`, флуд биконами.
- **BLE (развитие вкладки `Ble` поверх `BleScanDev`):**
  - Фингерпринтинг по `company_id` и `svc_uuid16` (`Apple AirTag/FindMy/Continuity`, `Google Fast Pair`, `Tile`, `iBeacon/Eddystone`, датчики `Xiaomi/Ruuvi/SwitchBot`).
  - **Tracker Watch:** выделение трекеров, долго держащихся рядом.
  - **Гейгер-радар по RSSI:** график сигнала выбранного устройства + звуковая индикация через ES8311 (`audio_beep`).
- **802.15.4 (C6):**
  - Скан всех каналов `11–26` с переключением канала с экрана декера (сейчас зашит канал 20).
  - Группировка по `PAN ID`, выделение координатора (`0x0000`), спарклайн пакетов/сек, экспорт `.pcap` на SD-карту.

### Трек 3: Offline STT (`lokutor-ai/oido`) как сервис в `deck_core`
- **Не отдельное приложение**, а системный слой в `deck_core`, вызываемый по кнопке `KEY` (`K_DICTATE = 0x8D`) поверх любого приложения (в первую очередь **`app-ssh`**, чтобы надиктовать промпт агенту).
- **Выбранный движок:** [`lokutor-ai/oido`](https://github.com/lokutor-ai/oido) (Conformer-CTC 14.3M, Int4 QAT во 2-й версии, работает на одном ядре ESP32-S3 быстрее реального времени, задержка ~260–430 мс; языки: **английский и испанский**). *(Примечание: `andrisgauracs/whistle-esp32` поддерживает 7 европейских языков, но не русский, и медленнее; для русского языка остаётся выгрузка аудио с ES7210 по SSH на ноутбук).*
- **UX-поток:** нажал `KEY` в `app-ssh` → компактный оверлей `[REC...]` → запись с ES7210 → инференс `Oído` → готовый текст уходит через `ssh_send_input()` (или `handle_key` активного приложения).
- **Память:** веса модели хранить на **microSD-карте** (во внутренние 16 MB Flash рядом с `huge_app.csv` не влезут); во время инференса в PSRAM ставить тяжёлый фон на паузу.

### Трек 4: microSD (8–16 GB) + Web File Manager
- **Перед написанием драйвера проверить схему Waveshare ESP32-S3-RLCD-4.2:** убедиться, не конфликтуют ли пины встроенного TF-слота с уже занятыми `GPIO 40/41` (ST7305 `CS/RST`) и `GPIO 43/44` (линк с C6). При конфликте 4-bit SDMMC использовать 1-bit режим или свободные пины P1 (`GPIO 3, 17` и т.п. в SPI).
- **Web File Manager (идея из `ren_phone`):** лёгкий HTTP-сервер для загрузки/скачивания файлов с SD-карты по Wi-Fi или Tailscale без извлечения флешки (`.pcap` дампы, WAD-ы, модели STT).

### Трек 5: Игры
- **Первой сделать Судоку (`decker-sudoku`):** тестовый полигон для UI-виджетов, колеса прокрутки (выбор цифры/клетки) + CardKB (`1–9`, заметки-кандидаты, сохранение партии в NVS).
- **Далее:**
  - **Mini Metro-клон ("Pocket Metro")** — идеально под 400×300 1-bit и колесо.
  - **1-bit градостроитель (SimCity / Micropolis)** — тайловая карта в PSRAM, зум/выбор колесом.
  - **Doom** — **поворот колесом прокрутки** (`reg 0x10`), **клик колеса = огонь/действие** (`reg 0x20`), `W/A/S/D` на CardKB, ordered Bayer-дизеринг под 1-bit экран, `doom1.wad` с SD-карты.

---

## 4. Отложено на v3 / позже

- Встроенный **Lua / MicroPython редактор + REPL**.
- **Приложение-компаньон** (десктоп/телефон).
- Прочие утилиты (читалка, блокнот, Homelab Dashboard, TOTP, климат-логгер) — по мере готовности базовой платформы.

---

## 5. Полезные команды

```bash
# Нативные автотесты ядра (сон, анимации, политика рендера)
cd /Users/kliuchnikovv/go/src/github.com/kliuchnikovv/decker && pio test -e native

# Нативные автотесты Mosh (протокол, ack, rebase, e2e)
cd /Users/kliuchnikovv/go/src/github.com/kliuchnikovv/MosheSP32 && pio test -e native

# Сборка и прошивка декера на порт 2101
cd /Users/kliuchnikovv/go/src/github.com/kliuchnikovv/decker && pio run -t upload --upload-port /dev/cu.usbmodem2101
```
