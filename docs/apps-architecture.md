# Архитектура: deck_core + отдельные репозитории приложений

> Дополняет `CLAUDE.md`. Читать перед добавлением нового приложения на дек.

---

## 1. Что и зачем

Прошивка терминал-дека разделена на две части:

- **Этот репозиторий (`rlcddeck`)** — общий каркас `deck_core`
  (`lib/deck_core/`: экран, ввод, шрифты, WiFi, VPN, BLE, статус-бар,
  лаунчер, настройки) плюс сборка (`platformio.ini`, `src/main.cpp`).
- **Отдельные git-репозитории приложений**, каждый — самостоятельный
  PlatformIO-пакет: `app-terminal`, `app-btkbd` (BT Keyboard), `app-ssh`.
  Они лежат РЯДОМ с этим репозиторием (`~/Desktop/app-*`), а не внутри него.

Зачем так: приложение — изолированный модуль, который использует только
публичный API `deck_core` (`deck_core.h`) и ничего не знает о внутренностях
экрана/BLE/WiFi. Это значит:

- новое приложение добавляется БЕЗ правок core, статус-бара, лаунчера;
- баг в одном приложении не тянет за собой пересборку логики остальных;
- каждое приложение — отдельная git-история, можно версионировать и
  показывать независимо от прошивки.

Плата за это: приложения подключаются в сборку через PlatformIO
`symlink://<abs-path>` — то есть это не полностью независимые библиотеки
(нет версионирования пакетов), а просто способ держать код физически
отдельно, но собирать вместе с прошивкой.

---

## 2. Топология репозиториев

```
~/Desktop/
├── rlcddeck/                        ← этот репозиторий (прошивка)
│   ├── platformio.ini               ← lib_deps: symlink:///.../app-*
│   ├── src/main.cpp                 ← deck_setup()/deck_loop(), запуск лаунчера
│   └── lib/deck_core/
│       ├── deck_core.h              ← ЕДИНСТВЕННЫЙ заголовок, который видят приложения
│       ├── deck_core_internal.h     ← приватные декларации core (приложениям НЕЛЬЗЯ)
│       ├── screen.cpp / input.cpp / fonts.cpp / wifi.cpp / vpn.cpp
│       ├── ble.cpp / status_bar.cpp / launcher.cpp / core_main.cpp
│       ├── settings.cpp
│       └── ST7305_U8g2*, nerd_font_15*
│
├── app-terminal/                    ← отдельный git-репозиторий
│   ├── library.json                 ← depends: deck_core
│   └── src/app_terminal.cpp         ← #include <deck_core.h>, REGISTER_APP
│
├── app-btkbd/                       ← отдельный git-репозиторий
│   ├── library.json
│   └── src/app_btkbd.cpp
│
└── app-ssh/                         ← отдельный git-репозиторий
    ├── library.json                 ← depends: deck_core, ewpa/LibSSH-ESP32
    └── src/app_ssh.cpp
```

Связь идёт через `platformio.ini` в `rlcddeck`:

```ini
lib_deps =
    ...
    symlink:///Users/kliuchnikovv/Desktop/app-terminal
    symlink:///Users/kliuchnikovv/Desktop/app-btkbd
    symlink:///Users/kliuchnikovv/Desktop/app-ssh
```

PlatformIO монтирует каждый путь как локальную библиотеку. Правки в
`app-*/src/*.cpp` подхватываются следующим `pio run` без каких-либо
дополнительных шагов симлинка — обновлять `platformio.ini` нужно только
при добавлении/удалении целого приложения.

---

## 3. Публичный API `deck_core.h`

Единственный заголовок, который приложения имеют право включать —
`#include <deck_core.h>`. Всё в нём (кроме `App`/`REGISTER_APP`) лежит в
namespace `deck`.

**Интерфейс приложения:**
```cpp
struct App {
  const char *name;
  const char *tagline;
  uint16_t    icon;      // codepoint nerd-font, 0 = без иконки
  int         order;     // ключ сортировки в лаунчере (по возрастанию, дальше по имени)
  void (*enter)();
  bool (*handle_key)(uint8_t k);   // false из обработчика Esc = выйти из приложения
  void (*render)();
};
#define REGISTER_APP(appvar)   // саморегистрация при статической инициализации
```
Текущие `order`: Terminal 10, SSH 20, BT Keyboard 30, Settings 100.

**Экран:**
- `deck::u8g2` — указатель на U8G2 для рисования.
- `deck::draw_status_bar()`.
- Константы геометрии: `SCREEN_W`, `SCREEN_H`, `STATUS_H`, `COL_W`, `ROW_H`, `LEFT_PAD`.

**Шрифты:**
- `deck::TermFont` (font/w/h/name), `deck::term_font()` — текущий моно-шрифт,
  выбранный в Settings.
- `deck::set_term_font_cb(cb)` — приложение с живой терминальной сеткой
  (например, app-ssh) регистрирует колбэк; core вызывает его при смене
  шрифта в Settings, чтобы приложение переразметило свою сетку.

**Клавиатура:**
- `deck::Key` enum: `K_ENTER`, `K_BKSP`, `K_ESC`, `K_LEFT`, `K_UP`, `K_DOWN`,
  `K_RIGHT`, `K_TAB`.
- `deck::ctrl_armed()/shift_armed()` — читать состояние sticky-модификаторов.
- `deck::ctrl_arm(bool)/shift_arm(bool)` — взводить/снимать их (нужно
  приложениям вне input.cpp, которые сами обрабатывают Tab/Space-комбо).

**Сеть:**
- `deck::wifi_connected()`, `deck::wifi_rssi()`, `deck::wifi_ssid()`.
- `deck_core/net_link` поднимает PPP-клиент по SPI к C6; PPP даёт основной
  маршрут для LAN/интернета и освобождает S3 от WiFi-радиостека.
- `deck_core/c6_client` управляет WiFi и Tailscale на C6 через line-framed
  JSON/TCP на `192.168.11.1:7777`. Доступ link-local, сервер принимает только
  PPP peer. Скан/status опрашиваются в фоне.
- SSH к tailnet-IP открывается через TCP proxy в C6 control-channel; C6
  вызывает MicroLink TCP API и проксирует байтовый поток в SSH fd. Tailscale
  auth-key передаётся по PPP и хранится в NVS C6.
- Mosh использует отдельный UDP transport; его tailnet-маршрут ещё требует
  полевой проверки на C6↔S3 соединении.

**NVS:**
- `deck::nvs_open(ns, readonly)` — каждое приложение открывает СВОЙ
  namespace (не шарить между приложениями).

**BLE (устройство держит core):**
- `deck::ble_begin()/ble_end()/ble_write(c)/ble_press(k)/ble_release(k)`
- `deck::ble_connected()/ble_enabled()`
- HID-коды `deck::BK_LCTRL, BK_LSHIFT, BK_ESC, BK_TAB, BK_RETURN, BK_BACKSPACE, BK_UP, BK_DOWN, BK_LEFT, BK_RIGHT` — реэкспорт из `BleKeyboard.h`, авторитетные значения (только `ble.cpp` в core включает сам `BleKeyboard.h`).

**Аудио / микрофон:**
- Вывод: `deck::audio_notify(n)/audio_beep(f,ms)/audio_set_enabled/enabled/set_volume/volume/available`.
- Вход (ES7210): `deck::audio_capture_available()`, `audio_capture_start()/stop()/active()`,
  `audio_captured_samples()`, `audio_capture_data()` — моно 16кГц/16бит в PSRAM.

**SSH-мост (единственная межприложенческая граница):**
- `deck::ssh_set_active_session(void*)` / `deck::ssh_active_session()` — app-ssh
  публикует свою живую `ssh_session` (как `void*`, чтобы core не тянул libssh);
  другое приложение (app-audio-stt) может открыть на ней второй канал. Для
  mosh-соединений сессия не хранится → `ssh_active_session()` вернёт `nullptr`.
- `deck::ssh_register_input_writer(fn)` / `deck::ssh_send_input(s,n)` — вставка
  текста в активный шелл, независимо от транспорта (роутится на mosh `sendKeys`
  или запись в ssh-канал). app-ssh ставит writer при подключении.
- Это единственный санкционированный способ дотянуться до чужой SSH-сессии;
  приложения НЕ лезут в статики друг друга напрямую.

Всё, чего в этом списке нет (пины, регистры I²C, `deck_core_internal.h`,
`WiFiMulti`, `BleKeyboard` напрямую и т.п.) — приватные детали core.
Приложения их не видят и видеть не должны.

---

## 4. Как добавить новое приложение

1. Создать репозиторий рядом с `rlcddeck`:
   ```bash
   mkdir -p ~/Desktop/app-foo/src && cd ~/Desktop/app-foo && git init
   ```
2. Добавить `library.json`:
   ```json
   {
     "name": "app-foo",
     "version": "0.1.0",
     "dependencies": { "deck_core": "*" }
   }
   ```
3. Написать `src/app_foo.cpp`, используя ТОЛЬКО `deck::` API:
   ```cpp
   #include <deck_core.h>

   static void foo_enter() { /* init state */ }
   static bool foo_key(uint8_t k) {
     if (k == deck::K_ESC) return false;   // выход в лаунчер
     return true;
   }
   static void foo_render() {
     deck::draw_status_bar();
     deck::u8g2->drawStr(deck::LEFT_PAD, deck::STATUS_H + deck::ROW_H, "Hello, Foo");
   }

   App foo_app = { "Foo", "does foo things", 0x0000, 40,
                    foo_enter, foo_key, foo_render };
   REGISTER_APP(foo_app);
   ```
4. Подключить в прошивку — добавить строку в `platformio.ini` (`rlcddeck`):
   ```ini
   lib_deps =
       ...
       symlink:///Users/kliuchnikovv/Desktop/app-foo
   ```
5. Собрать и залить: `pio run -t upload` — приложение появится в лаунчере,
   отсортированное по `order` среди остальных.

---

## 5. Подводные камни (Gotchas)

**`lib_archive = no` в `platformio.ini` — ОБЯЗАТЕЛЬНО.**
`REGISTER_APP` полагается на статический конструктор-регистратор
(anonymous namespace struct), на который никто явно не ссылается. Если
PlatformIO архивирует библиотеку в `.a` (поведение по умолчанию), линкер
видит, что символ регистратора никем не используется, и выбрасывает весь
`.o`-объект вместе с ним — приложение молча исчезает из лаунчера (без
ошибок компиляции!). `lib_archive = no` линкует объекты библиотек
напрямую, регистраторы выживают. Цена — примерно +18KB flash. Если после
добавления нового приложения оно не появилось в лаунчере и в коде нет
ошибок — первое, что проверить, это `lib_archive = no`.

**Не включать `deck_core_internal.h`.**
Это приватный заголовок для файлов внутри `lib/deck_core/` (пины экрана,
адреса I²C, `WiFiMulti`, `BleKeyboard.h` и т.п.). Приложениям он не нужен
и не должен быть виден — если понадобилось что-то оттуда, это сигнал, что
нужную возможность стоит завести в публичном `deck_core.h`, а не тянуть
приватную деталь в приложение.

**Своя NVS-namespace на приложение.**
`deck::nvs_open(ns, readonly)` — каждое приложение придумывает себе
уникальный `ns` (например, `"ssh"`, `"btkbd"`) и не трогает чужие
namespace'ы, чтобы не столкнуться ключами.

**Паттерн "core владеет устройством, приложение — потребитель".**
Два примера в текущих приложениях:
- **app-btkbd** — тонкий потребитель `deck::ble_*`. Само BLE HID-устройство
  (имя, advertising, пейринг, вкл/выкл) настраивается в Settings >
  Bluetooth и живёт в `ble.cpp` внутри core; app-btkbd только вызывает
  `ble_write`/`ble_press`/`ble_release`, не трогая `BleKeyboard`/NimBLE
  напрямую.
- **app-ssh** — владеет своей терминальной сеткой/VT-парсером, но текущий
  моно-шрифт выбирается в Settings (core). Вместо того чтобы core напрямую
  дёргал символ внутри app-ssh, app-ssh при первом входе регистрирует
  колбэк через `deck::set_term_font_cb(cb)`; core вызывает этот колбэк при
  смене шрифта, а app-ssh сам решает, как переразметить сетку. Такой же
  подход стоит использовать для любого нового "core меняет что-то —
  приложение должно среагировать" случая: колбэк из публичного API, а не
  прямой вызов в приложение.

---

## 6. Сборка и заливка

- Собирать и заливать нужно ИЗ РЕПОЗИТОРИЯ ПРОШИВКИ (`rlcddeck`), не из
  репозитория приложения:
  ```bash
  pio run -t upload --upload-port /dev/cu.usbmodemNNN
  pio device monitor
  ```
- Правки кода приложения (в `app-*/src/*.cpp`) требуют только пересборки
  `pio run` — никакого отдельного шага "обновить symlink" нет, ссылка
  живая.
- Изменения структуры (новый файл в `src/`, новая зависимость в
  `library.json`) тоже подхватываются обычным `pio run` — PlatformIO
  каждый раз сканирует директорию по symlink заново.
