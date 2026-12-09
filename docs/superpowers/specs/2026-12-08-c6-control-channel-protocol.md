# C6 control-channel protocol (deck ⇄ C6 gateway)

- **Дата:** 2026-12-08
- **Статус:** реализуется в Phase-2 Task 3 (сервер на C6); клиент — Phase-3 Task 5 (S3 дека).
- **Контекст:** вариант b дизайна (`docs/superpowers/specs/2026-12-07-decker-c6-network-gateway-design.md` §5.4) — WiFi-радио и туннель живут на C6, но дека сохраняет полный UX управления сетью. Этот канал — как дека рулит WiFi/VPN/режимом C6 поверх уже поднятого PPP-линка.

## Транспорт

- **TCP**, поверх уже установленного eppp PPP-линка (минимум нового протокола — spec §8).
- Сервер слушает на **IP eppp-сервера C6** (по умолчанию `192.168.11.1`), порт **`7777`**. Привязка к eppp-IP (а не `0.0.0.0`) намеренно: канал link-local для деки, не торчит в WiFi-сеть C6.
- Обычные control-запросы обслуживаются по одному за раз. Одно `proxy`-соединение
  может жить параллельно с короткими control-запросами; второй proxy в это время
  отклоняется как `proxy busy`.

## Фрейминг

- Одно сообщение = одна строка UTF-8, завершённая `\n`. `\r` игнорируется.
- Тело строки — JSON-объект.
- **Лимит кадра — 2048 байт** (до `\n`). Более длинный кадр отбрасывается до ближайшего `\n`, в ответ `{"ok":false,"err":"frame too long"}`, соединение остаётся живым.
- Невалидный JSON или отсутствие поля `cmd` → `{"ok":false,"err":"..."}`, соединение живо.

## Команды (запрос → ответ)

| cmd | запрос | ответ (успех) |
|---|---|---|
| `scan` | `{"cmd":"scan"}` | `{"ok":true,"nets":[{"ssid":"..","rssi":-57,"known":true}, ...]}` |
| `connect` | `{"cmd":"connect","ssid":"..","pass":".."}` | `{"ok":true}` / `{"ok":false,"err":".."}` |
| `forget` | `{"cmd":"forget","ssid":".."}` | `{"ok":true}` / `{"ok":false,"err":"not found"}` |
| `list` | `{"cmd":"list"}` | `{"ok":true,"known":["ssidA","ssidB", ...]}` |
| `status` | `{"cmd":"status"}` | `{"ok":true,"wifi":{"up":true,"ssid":"..","rssi":-57,"ip":"192.168.0.220"},"vpn":{"enabled":true,"has_key":true,"state":"connected","vpn_ip":"100.x.y.z"}}` |
| `vpn` | `{"cmd":"vpn","enable":true}` | `{"ok":true}` |
| `vpn_key` | `{"cmd":"vpn_key","auth_key":"tskey-auth-..."}` | `{"ok":true}`; stores the key on C6 and starts/restarts MicroLink |
| `proxy` | `{"cmd":"proxy","ip":1681915905,"port":22}` | `{"ok":true}\n`, then the same TCP connection becomes a raw byte stream proxied through MicroLink |
| `mode` | `{"cmd":"mode","mode":"gateway"\|"sniffer"}` | `{"ok":true}`, затем C6 пишет NVS-флаг и перезагружается |

### Замечания по семантике

- **Пароли WiFi** передаются только в `connect` (в теле запроса по локальному проводу линка — допустимо дизайном; §2 анти-цель про «открытый текст» — про WiFi-эфир, не про PPP-провод). Сервер НЕ возвращает пароли (`list`/`scan`/`status` их не содержат) и НЕ пишет их в лог.
- `vpn_key` передаёт ключ только по PPP-линку, сохраняет его в NVS C6 и никогда не пишет в лог/ответ.
- `proxy` разрешён только PPP peer, устанавливает TCP внутри MicroLink и переключает соединение с управляющего JSON на прозрачный TCP-поток; по одному proxy соединению одновременно.
- `proxy.ip` дополнительно проверяется C6 на диапазон Tailscale `100.64.0.0/10`; произвольные адреса не проксируются.
- `resolve` ищет hostname в таблице peer'ов MicroLink и возвращает tailnet IPv4 в host byte order. Дека использует это для MagicDNS перед обычным DNS.
- Mosh UDP идёт отдельным UDP-сокетом C6 на `192.168.11.1:7778`. Дека отправляет `[IPv4:4 байта][port:2 байта, big-endian][payload]`; C6 принимает только PPP peer, разрешает только `100.64.0.0/10`, а обратные датаграммы отдаёт текущему UDP peer'у деки после проверки источника и порта. Активен один Mosh endpoint.
- `connect` = upsert сети в NVS-хранилище C6 + немедленный reconnect (сервер дёргает авто-коннект переразбор); реально подключается в течение ~секунд.
- `vpn.state` ∈ `idle|wifi_wait|connecting|registering|connected|reconnecting|error` (из `microlink_state_t`). До Phase-2 Task 5 сервер отдаёт заглушку `idle`.
- `mode` отвечает `ok` ДО `esp_restart`, чтобы клиент увидел подтверждение. **Внимание:** после `mode:"sniffer"` control-канал пропадает (C6 грузится в idle-ветку снифера — образ ещё не унифицирован, spec §8), вернуться назад — только serial-консолью/рефлешем.

## Версионирование

Протокол v1 (неявно). Неизвестный `cmd` → `{"ok":false,"err":"unknown cmd"}`. Новые поля в ответах добавляются обратносовместимо; клиент игнорирует незнакомые.
