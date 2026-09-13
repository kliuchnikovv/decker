# Дизайн: разделение прошивки и приложений на отдельные git-репозитории

Дата: 2026-09-13
Статус: утверждён (brainstorming), готов к плану реализации

## Проблема

Вся прошивка RLCD Deck живёт в одном файле `src/main.cpp` (~2574 строки):
ядро (status bar, экран, клавиатура, launcher, wifi, шрифты, NVS, Settings)
и все приложения (Terminal, SSH, BT Keyboard) вперемешку. Добавлять новое
приложение сложно, апы правят общие объекты (status bar и пр.) и конфликтуют
между собой и с ядром.

## Цель

Изоляция кода + **отдельные git-репозитории**: ядро (прошивка) в одном репо,
каждое приложение — в своём. Приложения подключаются к сборке локально и не
могут трогать чужой код и общее состояние иначе как через узкий Core API.

На ESP32 нет динамической загрузки — всё компилируется в один бинарник.
Поэтому «отдельные репо» — это способ развязки исходников, а сборка остаётся
единой.

## Принятые решения (из brainstorming)

1. **Отдельные репо** с изоляцией кода (не монорепо).
2. **Подключение — локальные symlink-зависимости PlatformIO**
   (`symlink://../app-ssh`): быстрая итерация без push/pull циклов.
3. **Авторегистрация** приложений через макрос `REGISTER_APP` (ноль правок в
   ядре при добавлении аппа).
4. **Границы:** отдельными репо-приложениями становятся **SSH** (вместе с
   VT100-эмулятором), **Terminal** (локальный) и **BT Keyboard**. **Settings**
   остаётся в ядре, т.к. управляет общим состоянием (wifi/шрифт/tz/bt).
5. **Стабильный порядок в launcher** — поле `int order` в структуре `App`.
6. **BLE-устройством владеет ядро**; app-btkbd — тонкий потребитель через API.

## Топология репозиториев

```
~/Desktop/
  rlcddeck/                 <- ПРОШИВКА (этот репо; core + build + Settings)
    platformio.ini          <- lib_deps = symlink://../app-ssh, symlink://../app-terminal, symlink://../app-btkbd
    partitions huge_app.csv
    src/main.cpp            <- тонкий: setup()/loop() + launcher glue (~150 строк)
    lib/deck_core/          <- общий фреймворк как PlatformIO-библиотека
      deck_core.h           <- ПУБЛИЧНЫЙ Core API (единственное, что видят апы)
      screen.cpp  status_bar.cpp  launcher.cpp  input.cpp
      wifi.cpp  settings.cpp  fonts.cpp  nvs.cpp  ble.cpp
      ST7305_U8g2.{h,cpp}   nerd_font_15.c
    docs/superpowers/specs/ <- этот документ

  app-terminal/             <- отдельный git-репо (symlink-нут в сборку)
    library.json   src/app_terminal.cpp
  app-ssh/                  <- отдельный git-репо (SSH + VT100-эмулятор)
    library.json   src/app_ssh.cpp  vt_emulator.{h,cpp}
  app-btkbd/                <- отдельный git-репо
    library.json   src/app_btkbd.cpp
```

Ядро (`deck_core`) держится **внутри** build-репо `rlcddeck`, а не отдельным
репо: status bar / экран / API эволюционируют вместе со сборкой. При желании
`deck_core` можно вынести в свой репо позже без переделок.

«Прошивка» = `rlcddeck`. «Приложения» = 3 внешних репо, каждое — PlatformIO-
библиотека с `library.json`, подключается через `symlink://`.

## Core API (`deck_core.h`)

Единственный заголовок, который включает приложение: `#include <deck_core.h>`.
Всё в неймспейсе `deck` (кроме `App` / `REGISTER_APP`). Поверхность узкая и
явная — апп не видит внутренностей ядра.

```cpp
// --- Экран ---
extern U8G2 *deck::u8g2;                    // готовый дисплей-объект
namespace deck { constexpr int SCREEN_W=400, SCREEN_H=300, STATUS_H=18; }
void deck::draw_status_bar();               // апп рисует НИЖЕ STATUS_H

// --- Шрифты ---
extern const uint8_t u8g2_font_nerd15_tf[]; // nerd glyphs
const TermFont& deck::term_font();          // текущий выбранный в Settings моно-шрифт
                                            // (.font/.w/.h/.name)

// --- Клавиатура ---  (коды как в CLAUDE.md)
namespace deck { enum Key : uint8_t { K_ENTER=0x0D, K_BKSP=0x08, K_ESC=0x1B,
                 K_LEFT=0xB4, K_UP=0xB5, K_DOWN=0xB6, K_RIGHT=0xB7, K_TAB=0x09 }; }
bool deck::ctrl_armed();   bool deck::shift_armed();   // sticky-модификаторы (read-only)
// ввод апп получает через App::handle_key(uint8_t) — push, не pull

// --- Сеть (нужно только SSH) ---
namespace deck { bool wifi_connected(); int wifi_rssi(); String wifi_ssid(); }

// --- NVS ---  апп открывает СВОЙ namespace, чтобы не конфликтовать
Preferences deck::nvs_open(const char* ns, bool ro);   // ns: "ssh", "term", ...

// --- BLE (общий, ядро владеет; см. раздел BLE) ---
namespace deck { bool ble_begin(); void ble_end();
                 size_t ble_write(...); bool ble_connected(); }

// --- Интерфейс приложения ---
struct App { const char *name, *tagline; uint16_t icon; int order;
             void(*enter)(); bool(*handle_key)(uint8_t); void(*render)(); };
void deck_register_app(App*);
#define REGISTER_APP(app) /* см. раздел Регистрация */
```

Принципы:
1. Апп **не видит** внутренностей ядра — только эти функции.
2. Экран/статус-бар апп не переопределяет; рисует в область под `STATUS_H`.
3. У каждого аппа свой NVS-namespace — нет коллизий ключей.
4. `App`-контракт (`enter`/`handle_key`/`render`) остаётся как в текущем коде;
   добавляется только поле `order`. Миграция аппа = вырезать секцию + заменить
   прямые обращения к глобалям на `deck::`.
5. `ble_write` — обёртка над `BleKeyboard` (press/release/write/media-key),
   чтобы app-btkbd не тянул либу `ESP32 BLE Keyboard`; её держит ядро.

## Регистрация приложений

Апп сам себя добавляет в launcher — ноль правок в ядре.

```cpp
// deck_core.h
#define REGISTER_APP(appvar)                                   \
  namespace {                                                   \
    struct appvar##_registrar {                                 \
      appvar##_registrar() { deck_register_app(&appvar); }      \
    } appvar##_registrar_instance;                              \
  }

// app_ssh.cpp
static App ssh_app = { "SSH", "connect to a host", 0xF233, /*order*/20,
                       ssh_enter, ssh_handle_key, ssh_render };
REGISTER_APP(ssh_app);
```

**Подводный камень — static-init order fiasco.** Регистраторы аппов и
контейнер списка живут в разных единицах трансляции; порядок их
конструирования между .cpp не определён. Контейнер поэтому — Meyers singleton
(function-local static, инициализируется при первом обращении):

```cpp
// launcher.cpp (ядро)
std::vector<App*>& deck_app_list() {   // строится при первом вызове — гарантированно до использования
  static std::vector<App*> apps;
  return apps;
}
void deck_register_app(App* a) { deck_app_list().push_back(a); }
```

**Стабильный порядок.** Порядок static-init между TU не гарантирован, поэтому
launcher **сортирует** список перед показом по полю `order` (при равных — по
`name`). Ядровая Settings получает большой `order` (напр. 100), чтобы всегда
быть последней.

## BLE (развязка общего `ble_kbd`)

Проблема: `ble_kbd` сейчас трогают двое — app-btkbd (печать в телефон) и
Settings в ядре (имя `btname`, вкл/выкл `bten`, «Clear pairings»).

Решение: **ядро владеет BLE-устройством, app-btkbd — тонкий потребитель.**

- В `deck_core` (`ble.cpp`) переезжает: объект `BleKeyboard ble_kbd`, состояние
  `bt_devname`/`bt_enabled`/`ble_inited`, их NVS (namespace `"settings"`), и
  BLE-service API (`ble_begin`/`ble_end`/`ble_write`/`ble_connected`).
- **Settings (в ядре)** — единственный владелец UI: экран имени `SS_BT_NAME`,
  вкл/выкл, «Clear pairings»; только он меняет `bt_devname`/`bt_enabled` и
  вызывает `ble_begin`/`ble_end`.
- **app-btkbd** делает только: `enter()` -> `deck::ble_begin()`;
  `handle_key()` -> `deck::ble_write(...)`; `render()` -> статус через
  `deck::ble_connected()`. Не тянет либу `ESP32 BLE Keyboard`.

Владение общим состоянием (один владелец на каждую вещь):

| Что | Владелец | Кто читает |
|---|---|---|
| `ble_kbd`, имя, on/off, паринги | ядро (`ble.cpp` + Settings UI) | app-btkbd через `deck::ble_*` |
| wifi-список, шрифт, tz | ядро (Settings) | app-ssh: `term_font()`, `wifi_*` |
| SSH-подключения (host/user/pass) | app-ssh (свой NVS `"ssh"`) | только app-ssh |

## Порядок миграции (флеш-проверка после каждого шага)

Принцип: сначала завести каркас в этом же репо, апы вынимать по одному, каждый
раз собрать + прошить + смоук-тест, и только потом следующий. На любом шаге
есть рабочая прошивка; если что-то сломалось — виноват последний шаг.

**Шаг 0 — baseline.** Убедиться, что текущий `main.cpp` собирается и шьётся.
Коммит.

**Шаг 1 — каркас ядра, апы пока в дереве.** Создать `lib/deck_core/`,
разнести общий код по файлам (`screen/status_bar/launcher/input/wifi/settings/
fonts/nvs/ble`), объявить `deck_core.h`, ввести `deck_register_app` +
`REGISTER_APP` + поле `order`. Три аппа временно остаются в дереве ядра, но
переключены на `REGISTER_APP` вместо ручного `apps[]`. `main.cpp` ужать до
setup/loop/launcher-glue. -> собрать + прошить + смоук (launcher показывает 4
пункта, каждый открывается, клавиши/рендер работают, wifi/часы/статус-бар
живы). Коммит.

**Шаг 2 — вынести Terminal** в `../app-terminal` (`git init`, `library.json`,
перенести секцию, заменить глобали на `deck::*`, `symlink://` в
`platformio.ini`, удалить из ядра). -> прошить + смоук (Terminal). Коммит в
обоих репо.

**Шаг 3 — вынести BT Keyboard** в `../app-btkbd` (по развязке BLE). ->
прошить + смоук (печать в телефон; в Settings имя/паринг работают). Коммит.

**Шаг 4 — вынести SSH (+ VT-эмулятор)** в `../app-ssh` — крупнейший, последним.
-> прошить + смоук (коннект, TUI/Claude Code, смена шрифта). Коммит.

**Шаг 5 — документация.** Обновить `CLAUDE.md` (новая структура; как добавить
апп: `git init` из шаблона -> `symlink://` -> `REGISTER_APP`), добавить
`README` в каждый репо.

## Критерий приёмки / тестирование

Юнит-тестов нет (ESP32 + железные I²C/SPI/BLE зависимости). Критерий приёмки
каждого шага = **чистая сборка + прошивка + ручной смоук-тест** этого аппа,
плюс проверка, что статус-бар/часы/wifi не отвалились.

Известные quirks (CLAUDE.md): если заливка виснет — переткнуть USB-порт (номер
`usbmodemNNN` сменится); `screen` закрыть перед заливкой (`Ctrl-A k y`).

## Вне области (YAGNI)

- Вынос `deck_core` в отдельный репо (пока внутри build-репо).
- Динамическая загрузка / OTA приложений.
- Публичные git URL / релизные версии аппов (пока только локальный symlink).
- Автотесты на хосте.
