# План: error-бейдж в статус-строке `br4`

Статус: ред. 3 — реализовано 2026-12-23 (отклонение: добавлен
`tty_app_msg_hold` для Esc-подсказки с hold 1.5 с и `msg_commit` как
общая точка флага/hold/paint; остальное — по плану ред. 2).
Аудит: `docs/notes/audit_plan_tty_status_badge_2026-12-23.md`.
Основание: грилинг 2026-12-23 (Q1–Q7), внешнее ревью
`docs/notes/audit/audit23.12.26/br4-status-error-coloring-review.md`.

## 1. Цель и границы

Выделить error-сообщения в единственной статус-строке `br4` цветным
и текстовым маркером и завести явную важность сообщения вместо
«всё через `session_message`».

Не входит:
- enum `notice/warn/error` и жёлтый `warn`-бейдж (появятся, когда будет
  второй реально нужный уровень; паритет Win32 не требует — тосты там
  текстовые);
- изменение тостов/статусов Win32 и macOS;
- отдельный монохромный режим или настройка цвета: бейдж-текст сам
  работает без цвета;
- префикс `Error: ` в тексте (дублирует `Cannot…` и ест ширину);
- разные таймауты по важности (ревью отдельно предупреждало);
- бейдж в confirm-режиме.

## 2. Решения грилинга

- **Q1 форма:** бейдж в колонке 0, сообщение — с колонки за бейджем;
  никакой полной красной строки и красного текста.
- **Q2 важность:** `bool msg_error`; `NOT_DURABLE` пока нейтральное.
- **Q3 текст/ширина:** ` ERROR ` — 7 клеток (пробел + 5 букв + пробел),
  `fg=#000000`, `bg=theme.error`; при `cols < 24` — `! ` (2 клетки);
  при `cols < 8` — без бейджа (сообщение с колонки 0).
- **Q4 API:** единый владелец текста/важности/hold в `tty_app`;
  прямые `snprintf(a->msg, …)` (30 сайтов) переводятся на хелперы.
- **Q5 hold:** сохранить как есть — sticky (`hold=0`, гаснет на следующем
  событии) и 7 с; важность и время жизни ортогональны.
- **Q6 confirm:** бейджа нет; вопрос и дописанное сообщение рисуются как
  сейчас, вся строка `REVERSE`.
- **Q7 проверка:** юнит-клетки + полный WSL `ctest -LE perf` + короткий
  ручной смоук.

## 3. API сообщений

В `tty_app.h`/`tty_app.c`:

- поле `bool msg_error;` в `BrdTtyApp` (рядом с `msg`/`msg_hold_us`);
- `void tty_app_msg_clear(BrdTtyApp *a)` — `msg[0]=0`, `msg_error=false`,
  `msg_hold_us=0`;
- `void tty_app_msg(BrdTtyApp *a, const char *fmt, ...)` — sticky
  нейтральное (`hold=0`);
- `void tty_app_msg_hold(BrdTtyApp *a, uint64_t hold_us, const char *fmt,
  ...)` — нейтральное с явным hold (Esc-подсказка `TTY_ESC_QUIT_US`);
- `void tty_app_msg_err(BrdTtyApp *a, const char *fmt, ...)` — sticky
  error;
- `void tty_app_notice(BrdTtyApp *a, const char *text)` — существующее
  7-секундное нейтральное, переписать через общий сеттер;
- `void tty_app_notice_err(BrdTtyApp *a, const char *text)` — 7-секундное
  error;
- внутренний `msg_set_v(a, bool err, uint64_t hold_us, const char *fmt,
  va_list ap)` — guard NULL/пустого текста, `vsnprintf`, установка флага и
  hold, `needs_paint=true` (как в `tty_app_notice`).

Сброс сообщения — только через `tty_app_msg_clear`; точки (все
существующие ручные пары `msg[0]=0; msg_hold_us=0`):
`tty_app.c:486` (истечение hold), `tty_keys.c:879` (клик по статус-строке),
`tty_keys.c:1185` (начало любого события), `tty_session.c:599` (очистка
перед elevated-флоу), `tty_session.c:711` (успех elevated). Пропуск любой
из них даёт «залипший» `msg_error`.

`tty_session.c`: `session_message`/`session_set_error` остаются
`static`; первый переводится на общий сеттер (7 с, нейтральное), второй —
на error-вариант; добавляется `session_message_err` для error-сообщений,
которые сейчас идут через `session_message`.

## 4. Классификация сообщений

Error = «операция с файлом/буфером не выполнена». Нейтральные — успехи,
отмены, подсказки, OOM/лимиты, инфраструктурные persist-ошибки,
find/print/selection. Прямых `snprintf(a->msg, …)` — 30 (prompt 15,
keys 11, app 3, session 1), плюс сам `tty_app_notice`; все переводятся на
хелперы.

| Место | Текст | Важность |
|---|---|---|
| `tty_session.c:457,608,749,760` | `session_set_error(…)` | error |
| `tty_session.c:474` | `open: decode failed` | error |
| `tty_session.c:480` | `open: document does not fit the pool` | error |
| `tty_session.c:575,680` | `save: …` (no file name / serialize) | error |
| `tty_session.c:603-605,747,758` | preflight `Cannot save/…elevate…` | error |
| `tty_session.c:727` | `The file changed on disk and was not saved…` | error |
| `tty_session.c:734,738,742` | sudo failed / unknown / conflict | error |
| `tty_session.c:751,762` | `Cannot save elevated…` | error |
| `tty_session.c:846` | `reload: no file name` | error |
| `tty_session.c:862` | `reloaded` | нейтральное |
| `tty_session.c:706,708` | `Saved (elevated; verified by child)` | нейтральное |
| `tty_session.c:723` | `Saved (elevated) but directory sync failed…` | нейтральное (warn позже) |
| `tty_session.c:668,731,532` | `Save cancelled`, `Binary file…` | нейтральное |
| `tty_session.c:419` | `New document: out of memory` | нейтральное (OOM-правило) |
| `tty_session.c:904,910,925,948,1018,1049,1485,1493,1602,1611,1626,1645` | `state:/mru:/settings:/find:` persist-ошибки | нейтральное |
| `tty_app.c:141,214,346` | init/pool/raw failure | error |
| `tty_app.c:460` | `tty_app_notice` (OOM/лимиты) | нейтральное |
| `tty_prompt.c` (15 прямых) | find/replace/print/save-opts/selection | нейтральное |
| `tty_keys.c` (11 прямых) | clipboard/paste/recent/reload/empty/quit-hint | нейтральное |

## 5. Рендер (`tty_render.c`)

В ветке «сообщение владеет строкой» (`render_status`):

```
badge = msg_error ? (cols >= 24 ? 7 : cols >= 8 ? 2 : 0) : 0
если badge: нарисовать " ERROR " / "! " в col 0, fg #000000, flags 0;
            клеткам 0..badge-1 выставить bg = theme.error;
текст сообщения — с col = badge, fg DEFAULT, REVERSE (клип по cols
делает tty_render_text_utf8)
```

`cell_put` всегда сбрасывает `bg` в DEFAULT и не принимает bg, поэтому
фон бейджа ставится после отрисовки его клеток (прямая запись `bg` в
`tty_screen_at(...)`); сигнатуру `cell_put` и `tty_render_text_utf8` не
трогаем — расширение параметром bg задело бы все вызовы рендера, а
дублирующий `text_put_bg` повторял бы UTF-8-итерацию.

`session_set_error` считает бюджет текста от `a->cur.cols`
(`tty_session.c:389`): error-сообщение начинается за бейджем, поэтому cap
уменьшается на `badge_cells(cols)` — иначе длинный путь обрежется клипом
рендера, а не аккуратным `…`.

Confirm-ветка (`status_details` → `q  msg`) не меняется.

## 6. Тесты

`test_tty_app` (клетки через `tty_screen_at`/`cell_flags`):

- error-сообщение: клетки 0–6 — `bg=theme.error`, `fg=0x000000`, без
  `REVERSE`; col 0 — пробел, col 1 — `E`; первый символ сообщения — в
  col 7; остальная строка `REVERSE`;
- нейтральное сообщение (`Save cancelled`): бейджа нет, col 0.. —
  `REVERSE`, `bg=DEFAULT`;
- узкий экран: app конструируется с `f.cols=20` (и отдельно `f.cols=7`)
  до `tty_app_init` — ресайз после init без `tty_app_on_resize` не
  используется; при 20 — `! ` в 0–1, сообщение с col 2; при 7 — бейджа
  нет, сообщение с col 0;
- сброс: error → нейтральное сообщение → `msg_error=false`, бейджа нет;
- confirm-режим с живым error-сообщением: бейджа нет.

`test_tty_paint` (через `put(..., bg, ...)`): truecolor-бейдж
`0;38;2;0;0;0;48;2;244;71;71`, 256-режим `0;38;5;16;48;5;203`
(квантизация `0xF44747` → 203, чёрный → 16).

## 7. Порядок работ

1. API + поле + `tty_app_msg_clear` во всех точках сброса; юнит на
   setter/clear.
2. Перевод прямых писателей по файлам (`tty_keys.c`, `tty_prompt.c`,
   `tty_app.c`), сборка после каждого файла.
3. Классификация `tty_session.c` по таблице раздела 4.
4. Рендер бейджа (bg post-pass).
5. Тесты клеток и painter.
6. WSL: `cmake --build ~/bred4-wsl-make -j8`, `ctest -LE perf`; ручной
   смоук: `br4 /etc` (error-бейдж), Ctrl+F с отсутствующим словом
   (нейтральное без бейджа), сужение до <24 колонок (`! `).
7. Документация (`docs/ARCHITECTURE.md`, memo log/facts), commit + push.

## 8. Риски

- Забытый прямой писатель → «залипший» красный бейдж: закрывается единым
  API и grep-проверкой, что `a->msg` пишется только из `msg_set_v`.
- Пропущенная точка сброса (см. §3) → тот же эффект; список
  зафиксирован, тест «error → нейтральное» ловит регресс на главном пути.
- `tty_app_init`-сообщения (`tty_app.c:141/214/346`) помечаются error, но
  в статус-строку не попадают (init failure уходит в stderr); `now_us`
  выставляется раньше (строка 138), поэтому сеттер работает.
- Тесты, ожидающие `REVERSE` в (rows-1,0): проверено — единственный
  такой тест (`OpenRendersTextAndStatusline`) без сообщения, не
  затрагивается.
- Windows/mac: tty-код в Win32-сборку не входит; mac `br4` компилирует
  `tty_app.c` — код переносимый, без POSIX.
