# CLAUDE.md — Decker

> Контекст для Claude Code. Пользователь общается по-русски; отвечай по-русски,
> код/команды — англ.

---

## 1. Что это

Карманный SSH-терминал на **Waveshare ESP32-S3-RLCD-4.2**. Печатаешь на
маленькой клавиатуре (M5Stack CardKB v1.1, I²C), видишь вывод на
рефлективном ч/б экране 400×300 (ST7305). Работа идёт на маке через SSH,
дек — тонкий клиент.

**Плеер** на ESP32-S3-Zero + cspot — второй проект, ещё не начат.

---

## 2. Железо (подтверждённое)

| Компонент | Значение |
|---|---|
| Плата | Waveshare ESP32-S3-RLCD-4.2 (не Luckfox) |
| Экран | ST7305, 400×300, `U8G2_R1` (long side landscape), вендор-драйвер `ST7305_U8g2` (`src/`) |
| Пины дисплея | SCK=11, MOSI=12, DC=5, CS=40, RST=41 |
| I²C | SDA=13, SCL=14 (единственная шина; наружу выведена под подписью SDA/SCL) |
| Клавиатура | CardKB v1.1 @ 0x5F, питание от **VBUS** (5V — от 3V3 стартует, но I²C молчит) |
| Кнопки клавы | Enter=0x0D, Bksp=0x08, Esc=0x1B, ←↑↓→=0xB4/0xB5/0xB6/0xB7, Tab=0x09, Fn+Tab=0x8C |
| Датчики I²C | 0x18 (ES8311), 0x40 (ES7210 mic ADC), 0x51 (PCF85063 RTC), 0x70 (SHTC3), 0x5F (CardKB) |
| Колесо | carotoe M5-Scroll clone, **3.3V**, I²C 0x40 на второй шине (`Wire1`). SDA=GPIO1, SCL=GPIO2, VCC=3V3, GND=GND (pin-header). **Не** параллелить с CardKB — 0x40 конфликтует с ES7210 на первичной шине. Chip 3.3V-only: при 5V VCC проседает до ~1.2V и колесо не отвечает. |
| Сниффер C6 | ESP32-C6 (802.15.4), UART 115200 на S3: **RX=GPIO44, TX=GPIO43** (штатные площадки UART0, P1-header: пин 10 = U0RXD, пин 12 = U0TXD). C6-сторона: **RX=GPIO19, TX=GPIO20** — TX/RX **зеркальны** ролям SPI на тех же проводах: провод 43↔19 в SPI шёл S3→C6 (MOSI), значит в UART это S3 TX → C6 RX; провод 44↔20 шёл C6→S3 (MISO), значит C6 TX → S3 RX. **GP1/GP2 — только колесо**: `Serial1.begin()` пере-муксит GP1 с I2C1-SDA на UART1-RX и убивает шину колеса до конца загрузки (`Wire1.begin()` вызывается один раз в `wheel_begin()` при boot). |
| C6: две роли | C6 работает **в одной роли за раз** (одно радио 2.4 ГГц на WiFi6/BLE/802.15.4): **шлюз** (WiFi+NAPT+Tailscale) **⊻ сниффер** (802.15.4). Роль = NVS-флаг `c6cfg/mode` на C6. Те же 4 припаянных провода обслуживают обе роли: в шлюзе 43/44 = SPI MOSI/MISO (C6 19/20), в сниффере 43/44 = UART TX/RX (C6 20/19 — **TX/RX зеркальны SPI**, см. ниже). Переключение явное, **сначала C6**: `mode sniffer` по USB-консоли C6, затем `mode sniffer` + `reboot` по USB-консоли деки. План: `docs/superpowers/plans/2026-12-12-decker-c6-dual-role-sniffer-gateway.md`. |
| Смена канала | В режиме сниффера кнопка **BOOT на C6** (GPIO9, active-low) переключает канал 802.15.4 по кругу 11–26 и шлёт `# channel hop -> N`. Тот же эффект даёт консоль C6: `ch` (показать), `ch <11..26>`, `ch +`, `ch -`. **После смены канала приём надо перевзводить** — `esp_ieee802154_set_channel()` сам не перевзводит pending RX, радио «замыкается» (сводка продолжает тикать новым каналом, а кадры не идут). Фикс в `switch_channel()`: `set_channel()` + `esp_ieee802154_receive()`. |
| Статус-бар: линк | Вместо «no link» различает: `no C6` (линка нет) · `linking` (eppp говорит с C6) · `no wifi` (PPP есть, у C6 нет WiFi) · `sniffer` (дека в режиме сниффера — eppp нет by design, C6 держит радио под 802.15.4). В режиме сниффера слева рисуется глиф радиоволны. |
| Иконка в лаунчере | Nerd Font `fa-signal` (U+F012). **В `lib/deck_core/nerd_font_15.c` только 767 глифов** — большинство иконок там ОТСУТСТВУЮТ и рисуются пустыми (`fa-radio`, `fa-wifi`, `fa-bluetooth` — нет). Есть `fa-signal` и `fa-cog` (его использует Settings). Проверять наличие глифа: распарсить таблицу codepoint'ов из `nerd_font_15.c` (экранирование **октальное** `\204`, не hex!). |
| Автопереключение роли | Открытие приложения сниффера **само переключает C6 в режим сниффера**: `mode=sniffer` по control-каналу → C6 перезагружается → шлёт `# role=sniffer` → дека следует за ним (рветёт eppp, отдаёт 43/44 под UART). **Слушать GPIO44 можно вместе с eppp**: направления проводов у SPI и UART совпадают (43 = S3→C6, 44 = C6→S3), а чтение пина не мешает другому периферийному на нём. Порт открывается с TX = -1, чтобы не забирать GPIO43 у SPI. Дека следует за C6 **всегда**, когда тот объявляет сниффер (не только по запросу): флаг C6 живёт в его NVS и меняется с его USB-консоли, а PPP в режиме сниффера нет. |
| Роли могут разойтись | Флаг роли деки — NVS `decklink`/`mode`, флаг роли C6 — NVS C6 `c6cfg`/`mode`. Синхронизации нет (control-канал едет по eppp, а в сниффере его нет). C6 объявляет роль строкой `# role=sniffer`; дека сверяет и показывает «!! role mismatch» на Overview/Status. **Переключать надо C6 первым.** |
| Площадки линка | Приложение **не должно** брать GPIO43/44 в режиме шлюза: там на них eppp SPI, и `Serial1.begin()` их пере-муксит и убивает сеть. За это отвечает `sniffer_enter()` (берёт порт только в режиме сниффера) + необязательный колбэк `App::exit()` в `deck_core.h`. |
| MCU | ESP32-S3, 16MB Flash / 8MB PSRAM (`qio_opi`) |

**Распиновка P1-header (2×8, 2.54 мм) — Waveshare ESP32-S3-RLCD-4.2:**
пин 1 GND · 2 GND · 3 GPIO0(BOOT) · 4 USB'_N · 5 GPIO1 · 6 GPIO2 ·
7 GPIO3 · 8 GPIO17 · 9 GPIO18 · 10 GPIO44(U0RXD) · 11 GPIO43(U0TXD) ·
12 GPIO17 · 13 ESP32_SCL(GPIO14) · 14 GPIO18 · 15 ESP32_SDA(GPIO13) · 16 VSYS.

Протокол колеса (по-живому найден, доки нет): reg `0x10` byte 0 — 8-bit
счётчик позиции (wrap-around, ±1 за клик); reg `0x20` byte 0 — кнопка
(0x01 = idle, 0x00 = pressed).

**USB на маке:** порт `/dev/cu.usbmodem*`. Один физический порт мака
глючит для esptool (заливка виснет на 5+ минут). Если такое — попросить
пользователя переткнуть в другой USB-порт мака, номер `usbmodemNNN` сменится.

---

## 3. Что сейчас реализовано

### Launcher
- Три пункта (Terminal / SSH / Settings), иконки из Nerd Font,
  инвертированная подсветка выбранного (без стрелки `>`).

### Status bar (везде)
- Слева: сила сигнала (4 столбика) + короткий SSID
- По центру: часы `HH:MM` (SNTP)
- Справа: батарея (иконка, `%` не откалиброван)
- Плюс бэйджи `CTRL` / `SHFT` когда sticky-модификатор арм'ется

### Terminal (локальный) — легаси-приложение
Простой построчный буфер, эхо ввода. Толком не используется, сохранён
как fallback.

### Settings
Меню с иконками (верхний уровень): WiFi, VPN, Bluetooth, Sensors,
Battery, **Screen**, Time zone, About.
- **WiFi** — радио и список известных сетей находятся на C6. Дека управляет
  ими через PPP control-канал: `Scan & connect` / `Known networks`, RSSI и IP.
  Пароли хранятся в NVS C6; скан выполняется в фоновой задаче.
- **VPN** — Tailscale/MicroLink работает на C6; экран показывает состояние,
  tailnet-IP, позволяет переключать VPN и вводить auth-key. SSH TCP к tailnet
  проходит через C6 proxy; LAN/интернет идут обычным PPP-маршрутом.
- **Bluetooth** — BLE-клавиатура: имя устройства, master-toggle,
  forget pairings. NVS.
- **Sensors** — температура/влажность с SHTC3 + uptime.
- **Battery** — диагностика/калибровка гейджа (V, %, raw pin, scale).
- **Screen** — подменю display-настроек:
  - **Theme** — Dark / Light. Реализовано аппаратной инверсией панели
    ST7305 (`setInvert()`: `0x21` on = dark/дефолт, `0x20` off = light);
    инвертируется весь кадр разом (текст, статус-бар, подсветка строк),
    отдельных правок рендера не требует. Live-превью на up/dn,
    сохранение по Enter, откат по Esc. NVS `settings`/`theme`.
    На рефлективном экране без подсветки потребление тем не различается.
  - **Font** — 5 моно-шрифтов (6x12 / 7x14 / profont15 / 9x15 / 10x20).
    Меняет terminal grid: пересчёт TERM_COLS/TERM_ROWS +
    `ssh_channel_change_pty_size` живой сессии. NVS.
  - **Sleep** — таймаут light sleep (шаг 30с). NVS.
- **Time zone** — 14 зон (UTC-8..UTC+9), NVS.
- **About** — заглушка.

### SSH-приложение (LibSSH-ESP32)
- Список сохранённых подключений (name/host/port/user/pass), CRUD:
  Enter=connect, `e`=edit, Backspace=delete, `[Add new]` = форма
- Форма с 5 полями, иконки, sticky Ctrl не нужен (обычный ввод)
- Пароль **сохраняется в NVS** namespace "ssh"; при подключении к уже
  known-хосту не переспрашивается
- Соединение в отдельной FreeRTOS-задаче (51KB стек)
- PTY `xterm-256color`, TERM_COLS × TERM_ROWS (зависит от шрифта)
- **Env через `LC_DECK=1` и `LC_DECK_NERD=1`** — на маке в `~/.zshrc`
  можно ветвить конфиг под деку (см. §7)

### 2D-эмулятор терминала (в SSH-session)
- Grid до 65×24 клеток, dual-buffer (main + alt-screen)
- Поддерживаемые CSI: `A/B/C/D/E/F/G` (cursor mov), `H`/`f` (pos),
  `d` (VPA), `J/K/X` (erase), `P/@` (delete/insert char), `L/M`
  (insert/delete line), `S` (scroll up), `s/u` (SCP/RCP),
  `?25h/l` (cursor visibility), `?47/?1047/?1049h/l` (alt-buffer),
  `m` (SGR — игнор, ч/б), `r` (scroll region — игнор, всегда полный)
- ESC seq: `7/8` (DECSC/DECRC), `M` (RI), `D` (IND), `c` (RIS),
  `( ) * +` (SCS charset select, byte swallowed)
- UTF-8 assembly для Nerd Font glyphs в диапазоне
  `U+E0A0..U+E0BE` (Powerline) и `U+F000..U+F2EB` (FA base)
- Non-nerd non-ASCII глифы + box-drawing маппятся на ASCII fallback
- Cursor — underscore (не XOR-box, чтобы не портить текст под собой)
- **Нет:** SGR reverse-video, mouse, DECAWM control, scroll region

### Колесо-скролл (carotoe M5-Scroll clone)
Драйвер в `lib/deck_core/wheel.cpp` на вторичной шине `Wire1` (SDA=1,
SCL=2, addr 0x40, 3.3V). Poll 50 Гц: читает reg 0x10 (позиция, 8-bit
wrap) и reg 0x20 (кнопка). Ядро синтезирует rotation → `K_WHEEL_UP`/
`K_WHEEL_DOWN` (0xB8/0xB9), click → `K_ENTER` перед CardKB-поллом.

Приложения:
- **launcher, settings** (все меню и редакторы значений) — алиасят
  `K_WHEEL_UP/DOWN` к `K_UP/K_DOWN`
- **app-terminal** — то же (scroll в буфере)
- **app-btkbd** — то же (шлёт HID Up/Down паре)
- **app-ssh список/форма** — то же
- **app-ssh session** (интересный случай):
  - Если alt-screen активен (TUI типа `less`/`vim`/`tmux`) → шлёт
    `\x1b[5~` / `\x1b[6~` (Page Up / Page Down) удалённому TUI
  - Иначе → локальный scrollback (см. ниже). Любая другая клавиша
    моментально snap-back к live-курсору
- **app-sniffer** — нормализует `K_WHEEL_UP/DOWN` → `K_UP/K_DOWN` в начале
  `sniffer_key()`
- Если колесо не подключено (`wheel_present=false`) — тихо no-op

### SSH scrollback (locally-cached history)
- Ring buffer 200 строк в PSRAM (`term_sb`), заполняется двумя путями:
  1. Прямой хук в `term_scroll_up` — работает для raw SSH-стрима, где
     каждая ушедшая строка проходит через VT-скролл
  2. Frame-diff в `term_snap_and_push` — heuristic для случаев когда
     scroll не приходит явно (partial mosh случаи)
- В mosh-режиме подключаем `MoshClient::setAckMode(MOSH_SCROLL_REPAINT)`
  — see `MoshESP32/src/MoshClient.h`, — либа prepend'ит `\n` за каждый
  MoshTerminal-scroll, наш парсер видит как обычный скролл и пушит в ring
- Индикатор в правом верхнем углу `▲ N/M` когда прокручен назад

**Известный лимит mosh:** мош-протокол шлёт клиенту только «финальное
состояние экрана» ровно на N строк, где N = размер клиентского
терминала (тот, что мы сообщили через `resize`). Всё, что было выше
на серверной стороне — потеряно. Для burst'ов типа `seq 1000`
scrollback пустой (сервер держит только последние 23 строки и
их-то и присылает). **Обход:** запускать `tmux` или `screen` на
хосте — они держат собственную историю независимо от мош; wheel в
tmux copy-mode → Page Up работает как в любой TUI.

### Клавиатура-модификаторы
- Обычные клавиши и стрелки → в shell как `\x1b[A/B/C/D`
- **Двойной тап Tab** → sticky Ctrl (badge `CTRL`) — следующий letter
  идёт как Ctrl+X; Ctrl+[ = Esc
- **Двойной тап Space** → sticky Shift; Shift+Tab = `\x1b[Z`
- **Fn+Tab (0x8C)** = сразу Ctrl-C (`\x03`) — быстрый interrupt
- **Двойной тап Esc** → выход из SSH-сессии; одиночный Esc → в shell
- **Auto-repeat** через double-tap: 10Hz пока не нажата другая клавиша
  (у CardKB нет hardware-повтора)

### Шрифты
- ProFont 15 — основной терминальный
- U8g2 моно 6x10/6x13/7x14/10x20 — UI
- **Nerd Font 15** (собственный bitmap, `src/nerd_font_15.c`, 21KB, 767 глифов,
  сгенерирован из FiraCode Nerd Font через `otf2bdf` + `bdfconv`)

### Часы / RTC
NTP через `configTime()` при загрузке, часовой пояс из NVS.
Бортовой RTC PCF85063 пока не используется.

### Режим сна (light sleep) и панель ST7305
Вход: BOOT-кнопка (тап) или idle-таймаут (`pwr_light_s`).
`enter_light_sleep()` в `core_main.cpp`:
1. `sleep_anim_enter()` — анимация «засыпающего» котика (`catsleep.cpp`),
   в GRAM панели остаётся лежащий кот.
2. `deck_screen_sleep_prepare()` — панель переводится в **LPM** (`0x39`,
   self-refresh 1 Гц вместо 32 Гц) и её SPI-пины **удерживаются** (hold).
3. `esp_light_sleep_start()` — MCU засыпает, просыпается по BOOT.
4. `deck_screen_sleep_resume()` → `reinit()` — полный ре-инит контроллера
   (reset + init-серия), затем тема (`0x21`/`0x20`) переприменяется.
5. `sleep_anim_wake()` — кот «вздрагивает», дальше UI перерисовывается.

**Почему hold обязателен.** Light sleep на ESP32-S3 гасит TOP-домен
(SPI + GPIO-матрица), и неудержанные пины проваливаются в sleep-состояние.
Пад RST (GPIO41) уходит в LOW → ST7305 аппаратно сбрасывается → по даташиту
после reset у него «display off» и пустой GRAM → **экран гаснет и больше не
восстанавливается** (нужен полный re-init). `gpio_hold_en()` фиксирует
уровень пада: для GPIO 0-21 это RTC-hold (`RTC_CNTL_PAD_HOLD_REG`),
для 22-47 — цифровой (`RTC_CNTL_DIG_PAD_HOLD_REG`).

**Важно:** `0x28` (display off) — это НЕ «сон»: он гасит картинку. LPM —
это `0x39`, картинка остаётся. `u8g2_setPowerSave(1)` шлёт именно `0x28` —
не использовать для сна.

---

## 4. Что ещё не сделано

- **Батарея** — GPIO4 ADC, калибровка не сделана (не знаю точный делитель)
- **Alt-screen у Claude Code** — TUI работает, но Claude не переключается в
  `?1049`, поэтому `starship prompt` виден поверх интерфейса
- **Mosh по tailnet** — требуется аппаратно проверить UDP-путь через C6; SSH
  bootstrap использует C6 TCP proxy.
- **OTA-обновление по WiFi** — не сделано
- **PCF85063 RTC** — не задействован (полагаемся на NTP)
- **Аудио (ES8311/ES7210, микрофоны)** — не задействовано

---

## 5. Организация кода

Один файл: `src/main.cpp` (~2000 строк). Секции:
1. Pins, screen, key bindings, App struct
2. NVS: wifi list, time zone, font
3. Settings/WiFi UI state machine + всех render'ов
4. SSH app: NVS для connections, form, session
5. 2D terminal grid + VT parser
6. FreeRTOS SSH task
7. Launcher + main loop

Вспомогательные:
- `src/ST7305_U8g2.{h,cpp}` — вендор-драйвер экрана
- `src/nerd_font_15.c` — сгенерированный bitmap Nerd Font
- `platformio.ini` — env `rlcd-deck`, U8g2 + LibSSH-ESP32

---

## 6. Гайдлайны разработки

- **Заливать через `pio run -t upload --upload-port /dev/cu.usbmodemNNN`**.
  Если висит — переткнуть USB в другой порт мака или закрыть открытый
  `screen`.
- **Serial (диагностика)** — `stty -f /dev/cu.usbmodemNNN 115200 raw -echo && cat /dev/cu.usbmodemNNN`.
  Для интерактивного — `screen`. **Screen надо закрывать перед новой
  заливкой** (`Ctrl-A k y`), иначе порт занят.
- Compile медленный (Python 3.14 в homebrew + огромный U8g2). Первый
  clean-build ~7-8 мин, инкрементальный ~1-3 мин. Иногда `TimeoutError`
  при чтении U8g2 файлов (Spotlight/AV) — retry обычно проходит.
- Не коммить вслепую — пользователь работает параллельно (`git log`
  проверить перед `git add`).
- Пользователь предпочитает hints вида `[key] action` со скобками.

---

## 7. Настройка `.zshrc` на маке

Дека шлёт `LC_DECK=1` и `LC_DECK_NERD=1`. В **конец** `~/.zshrc`:

```zsh
if [[ -n $LC_DECK ]]; then
  # Compact prompt only if the deck can't render nerd icons.
  if [[ -z $LC_DECK_NERD ]]; then
    precmd_functions=()
    preexec_functions=()
    unset RPS1 RPROMPT
    PROMPT='%~ $ '
  fi
  PROMPT_EOL_MARK=""
  export DECK=1
fi
```

С `LC_DECK_NERD=1` starship стартует как обычно — иконки Powerline и FA
рендерятся через встроенный Nerd Font.

**⚠️ Актуальная архитектура (после рефакторинга):** таблица выше — это
исторические шаги-скетчи, они больше не отражают структуру репозитория.
Сейчас прошивка разделена на общий каркас `deck_core` (`lib/deck_core/`,
публичный API — `deck_core.h`) и отдельные git-репозитории приложений
(`app-terminal`, `app-btkbd`, `app-ssh`), подключаемые в `platformio.ini`
через `symlink://<abs-path>`. Каждое приложение — саморегистрирующийся
`App` (`REGISTER_APP(...)`), лаунчер сортирует их по полю `order`. Сборка
ОБЯЗАНА иметь `lib_archive = no` в `platformio.ini` — иначе линкер
выбрасывает неиспользуемые регистраторы `REGISTER_APP` и приложения молча
пропадают из лаунчера. Полное описание архитектуры, публичного API и
рецепт добавления нового приложения — в `docs/apps-architecture.md`.

---

## 8. Известные quirks

- **USB на маке нестабилен** — плата иногда сама пропадает и
  переподключается (порт `usbmodemNNN` меняет номер).
- **Смена шрифта на живой сессии** — `ssh_channel_change_pty_size`
  отправляет SIGWINCH, но Claude Code иногда не reflow'ит; надо
  перезапустить `claude`.
- **U8g2 fонты не имеют кириллицы** в `*_tf` вариантах — вывод русского
  в SSH не рендерится (skip в парсере).
- **Nerd icons в шрифте только диапазоны E0A0..E0BE и F000..F2EB** —
  Devicons/Weather/… нет; они skip'аются.
