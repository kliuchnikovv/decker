# Полное резюме чата: от «что такое кибердек» до анализатора эфира

## 1. Главная тема / цель

Разговор начался с вопроса «что такое кибердек» и превратился в развёрнутую **проектную сессию по DIY-электронике**. За чат ты несколько раз переосмыслял замысел, и в итоге оформились **три связанных проекта** на ESP32:

1. **Терминал-дек** — карманный SSH-терминал к маку (тонкий клиент; вся работа на маке, дек показывает).
2. **Spotify-плеер** — автономный плеер с визуалом и управлением-колесом.
3. **Анализатор эфира 802.15.4** (Zigbee/Thread) — учебный инструмент под кибербезопасность, для понимания протоколов на своей сети.

Сквозная цель — **«сделать и порадоваться»**, обучение через практику, бюджетно, из того что есть под рукой.

---

## 2. Ключевые решения и выводы

### Эволюция концепции (важные развороты)
- Начинали с «тонкого модульного кибердека с магнитными модулями» → много итераций (слайдер/брусок/пирамидка стыков, питание через ORing, e-ink vs IPS).
- **Вывод:** магнитная модульность экран↔клава бессмысленна, если они всегда вместе → перешли к идее **клампшелла (раскладушки типа 3DS)**, мозги+батарея снизу, тонкая экранная крышка, DSI-шлейф через петлю.
- Дальше задача сузилась до **TUI-терминала** (SSH/mosh к ноуту) → трекбол не нужен, слабый чип ок, e-ink снова в игре.
- Признал, что **радость — в проектировании**, а сил на долгие сборки мало → сместились к маленьким завершаемым проектам.
- Финальный разворот: **плеер** и **терминал** на ESP32, плюс **ИБ-анализатор** на ESP32-C6.

### Железо — что и почему
- **Pi для терминала отвергнут**: Pi Zero 2 W в Испании в дефиците (проверено вживую — Tiendatec/PcComponentes/Tecnoshoponline/Diotronic все «нет в наличии»); Pi 4/5 у Diotronic втридорога (Pi 4 €224, Pi 5 €163 против официальных ~€90-110). Цены на Pi в 2026 реально взлетели из-за дефицита памяти (LPDDR подорожала ~7×), но Pi Zero (на старой LPDDR2) не тронуло.
- **Все «маленькие мощные» альтернативы отвергнуты** (Radxa Zero 3W — нет в ЕС; Orange Pi Zero 2W/3/3W/4 — H618/A733, софт-налог Armbian; Banana Pi M2 Zero — слабее Pi; Luckfox Pico Mini — нет WiFi).
- **Ключевой вывод по плееру:** нужна **PSRAM** (без неё cspot/Spotify крешит). SD-карта PSRAM **не заменяет** (разные вещи: RAM = работа, SD = хранилище). ESP32-C6 и ESP32-CAM под плеер не годятся (нет свободной PSRAM/пинов). **Твой ESP32-S3-Zero или Freenove S3 — подходят** (у Freenove 8MB PSRAM + слот SD + динамик + battery port).
- **E-ink vs экраны:** e-ink плох для терминала (медленный refresh, ghosting при наборе) и для живого плеера; хорош только для статичной «карточки». Для терминала/плеера → **IPS/TFT (ST7789)** или цветной; крупный цветной OLED в DIY практически не существует.
- **Claude Code работает везде удалённо** т.к. модель на серверах Anthropic; локально жрут только команды, которые он запускает.

### Финальная закупка (Amazon.es, подтверждено вживую через браузер)
| Компонент | Цена | Назначение |
|---|---|---|
| carotoe Scroll Wheel (I²C, STM32F030) | €13.19 | колесо-скролл |
| Lobamop/M5 CardKB v1.1 (I²C, ATMega8A) | €21.56 | клавиатура |
| Freenove ESP32-S3 Display 4" IPS (8MB PSRAM, SD, динамик) | €28.95 | плеер/экран |
| LUCKFOX ESP32-S3-RLCD-4.2 (RLCD, звук, 18650) | €31.49 | терминал |

Отвергнуты как ловушки: CardKB2 (€44 — переплата за ненужные WiFi/BLE), ESP32-P4 (нет нативного WiFi), панель-умного-дома 86box (звук под вопросом), TN-версия Freenove (без PSRAM), Banana/Orange/Radxa.

### Решения по анализатору эфира (ИБ)
- **Разделение:** C6 = радиоэфир (802.15.4/WiFi/BLE), S3 = провода/шины (I²C/UART/SPI/NFC).
- **C6 — killer-фича:** единственный из твоих чипов умеет **802.15.4 (Zigbee/Thread/Matter)** — можешь сниффить свою Zigbee-сеть (у тебя умный дом). Подтверждено: готовые проекты стримят в Wireshark.
- **Выбран Вариант A** (против моего совета): C6 проводом к деку как автономный монитор, а не C6→мак→Wireshark. Честная оговорка: глубокий разбор пакетов всё равно лучше в Wireshark, дек даёт «живую сводку».
- **Границы (жёстко):** только пассивный приём, только своя сеть. Никаких атак/инъекций/deauth/глушения/клонирования.

---

## 3. Весь код, команды, конфиги

### Прошивки терминал-дека (6 шагов + wifi_select) — Arduino/C++

**Шаг 1 — экран ST7305:**
```cpp
#include <Arduino_GFX_Library.h>

// ⚠️ CONFIRM: пины SPI экрана — возьми из вендорского примера/даташита.
#define LCD_SCK   40   // ⚠️ CONFIRM
#define LCD_MOSI  41   // ⚠️ CONFIRM
#define LCD_CS    5    // ⚠️ CONFIRM
#define LCD_DC    11   // ⚠️ CONFIRM
#define LCD_RST   12   // ⚠️ CONFIRM
#define LCD_MISO  -1
#define LCD_W 300
#define LCD_H 400

Arduino_DataBus *bus = new Arduino_ESP32SPI(LCD_DC, LCD_CS, LCD_SCK, LCD_MOSI, LCD_MISO);
Arduino_GFX *gfx = new Arduino_ST7305(bus, LCD_RST, 0 /*rotation*/);

void setup() {
  Serial.begin(115200);
  delay(300);
  if (!gfx->begin()) Serial.println("gfx->begin() FAILED");
  gfx->fillScreen(BLACK);
  gfx->setTextColor(WHITE);
  gfx->setTextSize(2);
  gfx->setCursor(10, 20);
  gfx->println("RLCD DECK");
  gfx->setTextSize(1);
  gfx->setCursor(10, 60);
  gfx->println("Step 1: display OK");
  gfx->drawRect(2, 2, LCD_W - 4, LCD_H - 4, WHITE);
}

void loop() {
  static uint32_t n = 0, t = 0;
  if (millis() - t > 1000) {
    t = millis();
    gfx->fillRect(10, 120, 200, 20, BLACK);
    gfx->setCursor(10, 120);
    gfx->printf("tick: %lu", n++);
  }
}
```

**Шаг 2 — WiFi (хардкод) + IP на экран:**
```cpp
#include <Arduino_GFX_Library.h>
#include <WiFi.h>
// пины экрана те же (⚠️ CONFIRM)
Arduino_DataBus *bus = new Arduino_ESP32SPI(11, 5, 40, 41, -1);
Arduino_GFX *gfx = new Arduino_ST7305(bus, 12, 0);

const char *WIFI_SSID = "ТВОЯ_СЕТЬ";
const char *WIFI_PASS = "ТВОЙ_ПАРОЛЬ";

void line(int y, const char *s) {
  gfx->fillRect(10, y, 280, 16, BLACK);
  gfx->setCursor(10, y);
  gfx->println(s);
}
void setup() {
  Serial.begin(115200);
  gfx->begin(); gfx->fillScreen(BLACK);
  gfx->setTextColor(WHITE); gfx->setTextSize(1);
  gfx->setCursor(10, 20); gfx->println("Step 2: WiFi");
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  line(50, "connecting...");
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) delay(300);
  if (WiFi.status() == WL_CONNECTED) {
    line(50, "WiFi OK");
    line(70, ("IP: " + WiFi.localIP().toString()).c_str());
  } else line(50, "WiFi FAILED");
}
void loop() {
  static uint32_t t = 0;
  if (millis() - t > 2000 && WiFi.status() == WL_CONNECTED) {
    t = millis();
    char buf[32]; snprintf(buf, sizeof(buf), "RSSI: %d dBm", WiFi.RSSI());
    line(100, buf);
  }
}
```

**Шаг 3 — клавиатура CardKB (I²C 0x5F):**
```cpp
#include <Wire.h>
#define I2C_SDA 13   // ⚠️ CONFIRM
#define I2C_SCL 14   // ⚠️ CONFIRM
#define CARDKB_ADDR 0x5F
String typed = "";

void setup() {
  // ... init экрана ...
  Wire.begin(I2C_SDA, I2C_SCL);
  Wire.beginTransmission(CARDKB_ADDR);
  if (Wire.endTransmission() == 0) Serial.println("CardKB found at 0x5F");
  else Serial.println("CardKB NOT found");
}
void loop() {
  Wire.requestFrom(CARDKB_ADDR, 1);
  if (Wire.available()) {
    char c = Wire.read();
    if (c != 0) {
      if (c == 0x08) { if (typed.length()) typed.remove(typed.length()-1); }
      else if (c == 0x0D) typed += '\n';
      else if (c >= 32 && c < 127) typed += c;
      // redraw()...
    }
  }
  delay(20);
}
```

**Шаг 4 — колесо (I²C 0x40), raw-чтение регистров:**
```cpp
#define SCROLL_ADDR 0x40
#define REG_ENCODER 0x10   // int32, абсолютное значение
#define REG_BUTTON  0x20   // 1 байт, 0 = нажато (⚠️ проверь)

int32_t readEncoder() {
  Wire.beginTransmission(SCROLL_ADDR);
  Wire.write(REG_ENCODER);
  Wire.endTransmission(false);
  Wire.requestFrom(SCROLL_ADDR, 4);
  int32_t v = 0;
  for (int i = 0; i < 4 && Wire.available(); i++)
    v |= ((int32_t)Wire.read()) << (8 * i);
  return v;
}
bool readButton() {
  Wire.beginTransmission(SCROLL_ADDR);
  Wire.write(REG_BUTTON);
  Wire.endTransmission(false);
  Wire.requestFrom(SCROLL_ADDR, 1);
  if (Wire.available()) return Wire.read() == 0;
  return false;
}
```

**Шаг 5 — локальный терминал (буфер + ввод + скролл колесом):** кольцевой буфер `lines[MAX_LINES]`, `pushLine()`, `render()` с `scrollOffset` от колеса, `current` — редактируемая строка, Enter → `pushLine`, Backspace, скролл колесом меняет `scrollOffset`. (Полный файл в проекте `step5_local_terminal.ino`.)

**Шаг 6 — SSH через LibSSH-ESP32:**
```cpp
#include "libssh_esp32.h"
#include <libssh/libssh.h>

const char *SSH_HOST = "192.168.0.90";
const char *SSH_USER = "kliuchnikovv";
const char *SSH_PASS = "ТВОЙ_ПАРОЛЬ";
const char *START_CMD = "tmux attach || tmux\n";

ssh_session session = nullptr;
ssh_channel channel = nullptr;

bool sshConnect() {
  session = ssh_new();
  if (!session) return false;
  ssh_options_set(session, SSH_OPTIONS_HOST, SSH_HOST);
  ssh_options_set(session, SSH_OPTIONS_USER, SSH_USER);
  long timeout = 15;
  ssh_options_set(session, SSH_OPTIONS_TIMEOUT, &timeout);
  if (ssh_connect(session) != SSH_OK) return false;
  if (ssh_userauth_password(session, nullptr, SSH_PASS) != SSH_AUTH_SUCCESS) return false;
  channel = ssh_channel_new(session);
  if (!channel || ssh_channel_open_session(channel) != SSH_OK) return false;
  ssh_channel_request_pty(channel);
  ssh_channel_change_pty_size(channel, COLS, ROWS);
  if (ssh_channel_request_shell(channel) != SSH_OK) return false;
  ssh_channel_write(channel, START_CMD, strlen(START_CMD));
  return true;
}
// loop(): ssh_channel_read_nonblocking() -> feed() на экран;
//         readKey() с CardKB -> ssh_channel_write() в канал
// libssh_begin() в setup() после WiFi.
```
Оговорки: libssh на ESP32 капризна (возможны падения по стеку → выносить в FreeRTOS-задачу 16-32KB), ANSI-escape коды не разбираются (вывод «сырой»), mosh нет → tmux/zellij на маке.

**wifi_select — выбор сети через интерфейс:** стейт-машина `TRY_SAVED → SCANNING → LIST → PASSWORD → CONNECTING → CONNECTED/FAILED`. Колесо листает список `WiFi.scanNetworks()`, нажатие/Enter выбирает, пароль на CardKB (звёздочками), сохранение в NVS через `Preferences` (`prefs.putString("ssid"/"pass")`), автоконнект на старте, `r` — пересканировать/забыть.

### platformio.ini
```ini
[env:rlcd-deck]
platform = espressif32
board = esp32-s3-devkitc-1
framework = arduino
monitor_speed = 115200
board_build.flash_size = 16MB
board_build.arduino.memory_type = qio_opi   ; при крешах -> qio_qspi
build_flags =
    -DBOARD_HAS_PSRAM
    -DARDUINO_USB_CDC_ON_BOOT=1
lib_deps =
    moononournation/GFX Library for Arduino
    ; ewpa/LibSSH-ESP32   ; для шага 6
```

### Команды окружения
```bash
# PlatformIO (у тебя pip требует virtualenv — обойти):
brew install platformio                 # рекомендую на macOS
# или:
brew install pipx && pipx install platformio
# или разово:
PIP_REQUIRE_VIRTUALENV=false pip install --user platformio

pio --version
pio device list                         # найти порт платы
pio run -t upload && pio device monitor # собрать+залить+монитор
```
Bootloader при проблемах с портом: держать BOOT + коротко RESET + отпустить BOOT.

### UART-связь C6 ↔ S3 (для анализатора)
```
S3 GP17 (TX) ----> C6 RX
S3 GP18 (RX) <---- C6 TX
GND          ----  GND     (C6 на своём USB-C)
```
```cpp
#define C6_RX 18   // S3 слушает (<- C6 TX)
#define C6_TX 17   // S3 передаёт (-> C6 RX)
Serial1.begin(115200, SERIAL_8N1, C6_RX, C6_TX);
```
Твои свободные пины S3: GP0-GP3, GP17-GP20. **GP0 не использовать** (strapping/BOOT). На C6 избегать strapping-пинов GP8/GP9/GP15.

### Контракт UART C6→S3 (анализатор)
```
F,<ch>,<type>,<src>,<dst>,<rssi>,<lqi>     # на каждый кадр
  пример:  F,15,DATA,0x1a2b,0x0000,-72,240
S,<total_frames>,<unique_devices>,<channel> # сводка раз в сек
  пример:  S,1920,7,15
#<текст>                                     # служебный лог C6
```

### Настройка mac для SSH-теста (пройдено)
```bash
# System Settings → General → Sharing → Remote Login (вкл)
which mosh-server        # /opt/homebrew/bin/mosh-server
brew install mosh        # mosh-server должен быть в PATH
# фикс PATH для неинтерактивных сессий (Termius не видел mosh-server):
echo 'eval "$(/opt/homebrew/bin/brew shellenv)"' >> ~/.zprofile
```
Тест на телефоне: Blink Shell (платный, нативный mosh) или Termius (бесплатный, SSH; mosh требует mosh-server на маке). Для теста мобильности нужен Tailscale (локальный IP `192.168.0.90` недоступен вне дома).

### Созданные файлы проекта (в `rlcd-deck/`)
- `CLAUDE.md` — брифинг для Claude Code (железо, unknowns, playbook отладки)
- `platformio.ini`
- `README.md`
- `step1_display.ino` … `step6_ssh.ino`, `wifi_select.ino`
- `SPEC_sniffer.md` — спека анализатора эфира (C6 сниффер + S3 дашборд)

---

## 4. Ссылки, которые упоминались

**Референс-прошивки / проекты:**
- `github.com/feelfreelinux/cspot` — Spotify Connect на ESP32 (плеер)
- `github.com/sle118/squeezelite-esp32` — прошивка с cspot + кнопки/энкодер/дисплей
- `github.com/ewpa/LibSSH-ESP32` — порт libssh (терминал, шаг 6)
- `github.com/dmatking/esp32-terminal` — SSH-терминал на ESP32
- `github.com/fernandofatech/M5Cardputer-SSHClient` — SSH на M5Cardputer
- PocketSSH (osrtos.com) — портативный SSH-клиент на ESP32-S3
- `github.com/Grrtzm/ESP32C6_Wireshark_802.15.4_Sniffer` — сниффер 802.15.4 → Wireshark
- `github.com/Thenewmanator15/esp32c6-sniffer` — tri-radio пассивный сниффер C6
- hackaday.io/project/206190 — Zigbee-диагностика на C6 (routing tree, forensics)

**Железо / магазины:**
- Clockwork uConsole, Minimal Phone (try.minimal), Clicks Power Keyboard, Naya Create — готовые аналоги
- Waveshare ESP32-S3-RLCD-4.2 wiki/GitHub (`waveshareteam/ESP32-S3-RLCD-4.2`)
- Waveshare ESP32-S3-Zero wiki
- Adafruit ANO encoder (5001/6311) — iPod-колесо
- M5Stack Unit Scroll (U186)
- Магазины: tiendatec.es, diotronic.com, pccomponentes.com, tecnoshoponline.es, idealo.es, Botland, ALLNET, Amazon.es
- Библиотека: `moononournation/GFX Library for Arduino`, `M5Unit-Scroll`
- Docs: docs.claude.com/claude-code (требования: Node 22+ или нативный установщик, linux-arm64 поддержан, RAM 4GB+, нужен Pro/Max)

---

## 5. Нерешённые вопросы / TODO

**Подтвердить на живом железе (метки `⚠️ CONFIRM` в коде):**
- [ ] **Точные пины SPI экрана** RLCD (ST7305) — выписать из вендорского примера, залить его первым, убедиться что экран работает.
- [ ] **Драйвер ST7305** — есть ли `Arduino_ST7305` в Arduino_GFX; если нет — брать вендорский.
- [ ] **PSRAM: OPI или QSPI** — при крешах менять `qio_opi` ↔ `qio_qspi`.
- [ ] **Регистры и кнопка колеса** (0x40) — сверить карту регистров с M5Unit-Scroll / доком carotoe; знак вращения.
- [ ] **Пины I²C** (SDA/SCL) — подтвердить, I²C-сканером проверить 0x5F и 0x40.

**Сборка/железо:**
- [ ] Разные разъёмы: клава/колесо (Grove) ↔ RLCD-плата (пины) — нужен **переходник Grove→Dupont** или резать кабель. ⚠️ питание **3.3V, НЕ 5V**; соединять по сигналу (GND/VCC/SDA/SCL), не по цвету.
- [ ] Батареи — пока без них (собираем от USB), докупить потом: RLCD → 18650 фирменный; Freenove → LiPo 3.7V JST (⚠️ полярность проверить мультиметром, уточнить заряжает ли плата).
- [ ] microSD — любая 16-32GB SanDisk/Samsung (для терминала объём не важен; для HA нужна была бы High Endurance/SSD).

**Софт TODO:**
- [ ] Шаг 6 (SSH) — самый тяжёлый, libssh на ESP32 капризна, ANSI-коды не разбираются (довести позже).
- [ ] wifi_select — ввод спецсимволов пароля на CardKB неудобен (Fn/Sym-слой).
- [ ] Встроить wifi_select в начало step6 вместо хардкода.
- [ ] Анализатор: C6-прошивка (взять референс, вывод переделать на UART-сводку, channel hopping) — тяжелее S3-части (ESP-IDF). S3-дашборд (4 экрана: Overview/Devices/Live log/Status). Начать с UART-loopback.
- [ ] Плеер — ещё не начат (cspot на S3-Zero/Freenove; BT-звук vs ЦАП PCM5102 не решено; RAM+SD у Freenove встроены).

**Запуск следующей сессии:** открыть Claude Code в папке `rlcd-deck`, сказать «прочитай CLAUDE.md и SPEC_sniffer.md», начать терминал с вендорского примера экрана, анализатор — с UART-loopback.

---

Файл с этим резюме могу сохранить в проект, если хочешь иметь его рядом с остальными как `SUMMARY.md` — скажи, и запишу.