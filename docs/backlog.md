# RLCD Deck — бэклог

Живой список идей и задач. Сделанное убираем отсюда (история — в git).

## В работе

### Связь в поле: Tailscale вместо WireGuard/VPS
Заменяем сырой WireGuard (`lib/deck_core/vpn.cpp` → VPS) на **Tailscale через
MicroLink** (нативный ts2021-клиент для ESP32). Доказано на деке: вход в tailnet
через iPhone-хотспот (двойной CGNAT, DERP), без VPS. См. память
`field-connectivity-tailscale-spike` и `docs/superpowers/plans` / plan-файл.
- **Этап 1 — сборка MicroLink в arduino-прошивке деки:** microlink+wireguard
  компилируются; решены Kconfig-shim, метка в `ml_coord.c`, заглушка
  `temperature_sensor.h`, добавлен `MosheSP32`. Осталось подтвердить линковку
  (сборки медленные; LDF в worktree подвисает — обход: `lib_ldf_mode=off` + явные
  либы, см. память `pio-build-sandbox-workaround`).
- **Этап 2:** вырезать wg, написать `tailscale.cpp` (обёртка MicroLink: auth-key/
  wifi из NVS, статус/пиры, сериал `ts set…`), статус-бар + Settings→Tailscale.
- **Этап 3:** SSH через тайнет (пир-туннель → `ssh_connect` на `100.x`; fallback —
  fd в `SSH_OPTIONS_FD`).

## Питание
- **Калибровка `bat_cal`** и тест батареи под нагрузкой — нужна реальная банка 18650.

## Корпус
- **3D-модель + BOM** (держатель 18650 задаёт толщину, CardKB под экраном, окно
  экрана, вырезы USB-C/кнопки, место под колесо; докупить банку/винты/колесо).
- **Подсветка вечером** — рефлективному экрану нужен **frontlight (спереди)**, не
  backlight; для DIY проще боковой LED/паз под book-light. См.
  `docs/idea-evening-frontlight.md`.

## Железо / фичи
- **Колесо-скролл (I²C 0x40)** — не пришло; конфликтует с бортовым 0x40 → нужна
  вторая I²C-шина на свободных GPIO.
- **Alt-screen (`?1049`) для Claude Code** — TUI лезет поверх, `starship` виден;
  дека не переключается в alt-buffer у Claude Code.
- **`setCpuFrequencyMhz(80)`** — экономия питания; отложено (риск для SPI-дисплея/SSH).
- **OTA-обновление по WiFi** — не сделано.
- **Аудио (ES8311/ES7210, микрофоны)** — не задействовано.

## Осознанно выброшено
- Детект USB для индикации батареи (на USB узел показывает заряд зарядника).
- RTC-wake из сна (PCF85063) — сейчас wake только по KEY.
- BOOT (GPIO0) как триггер сна — всё на KEY.
- WG-сервер на домашнем роутере — GigaCube за CGNAT, входящих нет.

## Сделано (кратко, детали в git)
Battery-гейдж + WiFi power-save; фикс сенсоров SHTC3 (`delay 5→15`); сон на KEY
(light/деп, проверено); рефакторинг на `deck_core` + отдельные app-репозитории.
