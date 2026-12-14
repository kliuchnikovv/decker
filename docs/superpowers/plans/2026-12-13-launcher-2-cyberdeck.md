# Launcher 2.0 (Cyberdeck OS, вариант E2) — план реализации

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Перевести лаунчер `deck_core` на дизайн Cyberdeck OS (вариант E2: шапка с крупными часами, датой, сетевым бейджем и котом; вкладки непустых категорий; 2-колоночная сетка приложений; футер с тэглайном, температурой SHTC3 и зарядом батареи).

**Architecture:** Чистая логика категорий, фильтрации, 2-колоночной навигации и пагинации выносится в Arduino-независимый заголовок `lib/deck_core/launcher_model.h` и покрывается нативными тестами (`pio test -e native`). `lib/deck_core/deck_core.h` получает обратную совместимость через trailing-поле `AppCategory category = AppCategory::Apps`. `lib/deck_core/launcher.cpp` реализует рендер через `u8g2` и кэширует `env_read()`.

**Tech Stack:** C++17, U8g2, PlatformIO (`rlcd-deck` для ESP32-S3 и `native` для Unity unit tests).

**Spec:** `docs/superpowers/specs/2026-12-13-launcher-2-cyberdeck-design.md`

---

## Global Constraints

- **Вне scope:** `draw_status_bar()` внутри приложений, App Switcher, Toast-уведомления, Command Palette, экран сна.
- **I2C/производительность:** `deck::env_read()` (~15 ms blocking I2C) **не вызывать** на каждом 180 ms кадре анимации кота — кэшировать с периодом ≥ 15 000 ms.
- **Шрифты:** использовать только шрифты, уже присутствующие в U8g2 и `nerd_font_15.c` (`u8g2_font_6x13B_tf`, `u8g2_font_6x10_tf`, `u8g2_font_logisoso34_tn`, `u8g2_font_6x12_tf`, `u8g2_font_nerd15_tf`, `u8g2_font_7x14_tf`).
- **Обратная совместимость `App`:** существующие внешние приложения с `REGISTER_APP(...)` обязаны собираться без обязательной правки.

---

## File Structure

- `lib/deck_core/deck_core.h` — добавить `enum class AppCategory : uint8_t` и поле `category = AppCategory::Apps` в `struct App`.
- `lib/deck_core/launcher_model.h` — новая чистая (Arduino-free) модель: категории, фильтрация, пагинация, 2-колоночная и линейная навигация.
- `test/test_launcher/test_launcher.cpp` — Unity-тесты для `launcher_model.h` под `[env:native]`.
- `lib/deck_core/launcher.cpp` — новый рендер E2 (шапка, вкладки, 2-колоночная сетка, футер с кэшем SHTC3), привязка клавиш и колеса к `LauncherModel`.
- `lib/deck_core/settings.cpp` — проставить `AppCategory::System` у `settings_app`.
- `../decker-sniffer/src/app_sniffer.cpp` — проставить `AppCategory::NetRF` у `sniffer_app`.

---

## Tasks

### Task 1: Добавить `AppCategory` в `deck_core.h` и разметить системные/RF приложения

- [ ] **Step 1:** В `lib/deck_core/deck_core.h` перед `struct App` добавить:
  ```cpp
  enum class AppCategory : uint8_t {
    Apps   = 0,
    NetRF  = 1,
    Games  = 2,
    System = 3,
  };
  ```
  и добавить в конец `struct App` поле `AppCategory category = AppCategory::Apps;`.
- [ ] **Step 2:** В `lib/deck_core/settings.cpp` у `settings_app` добавить `AppCategory::System` (после `nullptr` или явного `exit` — проверить точный инициализатор).
- [ ] **Step 3:** В `../decker-sniffer/src/app_sniffer.cpp` у `sniffer_app` добавить `AppCategory::NetRF`.
- [ ] **Step 4:** Проверить компиляцию нативной и целевой сборок:
  `cd /Users/kliuchnikovv/go/src/github.com/kliuchnikovv/decker && pio run -e rlcd-deck`

### Task 2: Реализовать `launcher_model.h` и нативные автотесты (`test_launcher`)

- [ ] **Step 1:** Написать `test/test_launcher/test_launcher.cpp` (TDD: сначала тесты):
  - `test_skips_empty_categories`: при приложениях в `Apps` и `System` (без `Games` и `NetRF`) список активных вкладок содержит только `Apps` и `System`.
  - `test_tab_switching_and_wrapping`: `NextTab` циклически переключает непустые категории и сбрасывает/ограничивает локальный курсор.
  - `test_wheel_linear_navigation_crosses_categories`: `WheelDown` идёт по элементам категории и на последнем переходит на первый элемент следующей категории; `WheelUp` — обратно.
  - `test_grid_2col_navigation_and_pagination`: в категории с 8 элементами (`per_page = 6`) проверяется движение `Right/Left/Down/Up`, переход на страницу 2 (`page = 1`) и возврат корректного `global_idx`.
- [ ] **Step 2:** Запустить `pio test -e native` — убедиться, что `test_launcher` падает до реализации `launcher_model.h`.
- [ ] **Step 3:** Реализовать `lib/deck_core/launcher_model.h` (чистый C++17, без `Arduino.h` / `U8g2`):
  - `LauncherItem { int global_idx; uint8_t category; }`
  - `LauncherState` с методами `rebuild(const LauncherItem *items, int count)`, `active_categories()`, `page_items()`, `move(NavDir)`, `selected_global_idx()`, `selected_category()`, `page()`, `total_pages()`.
- [ ] **Step 4:** Запустить `pio test -e native` — все тесты (`test_sleep_anim` + `test_launcher`) должны пройти (`PASSED`).

### Task 3: Перевести `lib/deck_core/launcher.cpp` на рендер E2

- [ ] **Step 1:** В `launcher.cpp` подключить `launcher_model.h` и `deck_core_internal.h`. После `launcher_sort()` синхронизировать `LauncherState`.
- [ ] **Step 2:** Реализовать `draw_launcher_header()`:
  - `"DECKER OS"` (`u8g2_font_6x13B_tf`) слева, статусный бейдж (`ONLINE` / `SNIFFER` / `LINKING` / `NO WIFI` / `OFFLINE`) справа (`drawRFrame` или залитая `drawRBox` для `SNIFFER`).
  - Крупные часы `HH:MM` (`u8g2_font_logisoso34_tn`) или `"--:--"` до NTP.
  - Подзаголовок (`u8g2_font_6x12_tf`): дата (`SUN 13 DEC 2026` / `NO TIME SYNC`) + сеть/SSID + `VPN`/`BLE`.
  - Маскот-кот `deck::draw_mascot(SCREEN_W - 16 - MASCOT_W, 44)` и горизонтальный разделитель `y = 92`.
- [ ] **Step 3:** Реализовать `draw_launcher_tabs()` (`y = 98..112`) по непустым категориям из `LauncherState` и `draw_launcher_grid()` (2 колонки `x = 16, 208`, `col_w = 176`, `row_h = 30`, `gap = 6`, до 6 слотов на страницу + точки страниц на `y = 244` при `total_pages > 1`).
- [ ] **Step 4:** Реализовать `draw_launcher_footer()` (`y = 260..300`):
  - Слева `tagline` выбранного приложения (с обрезкой по доступной ширине).
  - Справа кэшированная температура SHTC3 (обновление раз в `15 000 ms`, не на каждом кадре) + `BAT`/`CHG <pct>%`.
- [ ] **Step 5:** Обновить `launcher_key(uint8_t k)`: маппинг `KEY_LEFT/RIGHT/UP/DOWN/WHEEL_UP/WHEEL_DOWN/TAB` в `LauncherState::move()`, `KEY_ENTER` в запуск `deck_app_list()[global_idx]->enter()`.
- [ ] **Step 6:** Собрать прошивку `pio run -e rlcd-deck` и прогнать `pio test -e native`.

### Task 4: Проверка на железе (`/dev/cu.usbmodem2101`)

- [ ] **Step 1:** Прошить деку: `pio run -t upload --upload-port /dev/cu.usbmodem2101`.
- [ ] **Step 2:** Проверить на экране (в тёмной и светлой темах):
  - читаемость часов, бейджа `ONLINE`/`SNIFFER`, анимацию кота без наездов на разделитель,
  - переключение вкладок `Apps | Net/RF | System` и 2-колоночную навигацию с CardKB и колеса,
  - кэшированную температуру и % батареи в футере,
  - запуск приложений (`SSH`, `Sniffer`, `Settings`) и возврат обратно в лаунчер с сохранением позиции.
