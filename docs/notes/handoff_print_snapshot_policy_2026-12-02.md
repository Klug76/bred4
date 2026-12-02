# Handoff: печать — снапшот-политика и остаток внешнего аудита

Дата: 2026-12-02. База: `main`, HEAD `7e6c975` (аудит печати, шаги 1–9,
range-чек-лист), дерево чистое; `gate.bat` — 59/59 + perf 3/3.
Аудит: `docs/notes/audit_print_win32_2026-12-02.md`.
Чек-лист диапазонов: `docs/notes/checklist_print_ranges_2026-12-02.md`.
Ритм работ прежний: на каждый шаг — план → аудит плана → реализация;
после шага `build.bat Debug` + `test.bat fast`, в конце серии `gate.bat`.
Release/Asan — только по явному указанию автора.

## 0. Решение автора: снапшот побеждает после старта MakeDocument

Раньше правка документа во время печати всегда отменяла задачу
(`content_version` mismatch → `Cancel` + тост). Автор согласился сменить
политику: **если `MakeDocument` уже начался, правка не отменяет job —
печатается снапшот, снятый при открытии сеанса.** Клон документа
приватный, поэтому задание остаётся консистентным; отмена была
продуктовым выбором, а не требованием безопасности.

Граница и поведение:

| Событие | `job_started == false` (flyout/preview) | `job_started == true` (MakeDocument идёт) |
|---|---|---|
| Правка документа | тост «Document changed. Printing canceled.» + cancel + teardown (как сейчас) | лог INFO «document changed during the job; printing the snapshot», без тоста и без cancel/teardown; job печатает снапшот |
| Системный Cancel / `Completed(Canceled/Failed/Abandoned)` | teardown + cancel | teardown + cancel (пользователь отменил — job останавливается) |
| Закрытие окна-владельца | teardown + cancel | teardown + cancel |
| Замена документа (New/Open/Reload, хук `WinSession`) | abort + cancel | **по умолчанию abort + cancel** (см. §5, отдельное решение) |
| Idle-watchdog | короткий cap для сессии без задачи (см. шаг 12) | не срабатывает; сессию закрывает `Completed` |

`Completed(Submitted)` — отдельная строка: teardown без cancel (шаг 2),
job дорабатывает `Close`; правка в этот момент уже ничего не отменяет.

`job_started` — `std::atomic<bool>`: ставится в `MakeDocument` на пуле,
читается 1 Гц таймером на UI. `mismatch` остаётся UI-полем (его ставит
только тик, см. шаг 10).

## 1. Состояние на входе

Сделано (шаги 1–9 аудита): A1+A7 (приватный `FloPool` снапшота),
A2 (thread_local глифового движка), A3–A5 (teardown на `Completed`,
окно/кэш, хук замены документа, weak_ptr), A6 (неблокирующий Cancel),
A8 (NULL ticket), A9+A10 (геометрия direct, relayout timeout), A11+A12+A20
(лог-лок, layout-лок, DWrite refcount), A16–A19 (частично; CLI
`--encoding`, idle-cap 15 мин). Открыты A14 (preview+ranges — приёмка),
A15 (нет автотестов frontend/direct).

Внешний аудит 02.12 нашёл не исправленное; ниже это шаги 10–15.
Ключевые файлы: `src/platform/win32/win_print.cpp`,
`win_print.h`, `win_d2d_print.{h,cpp}`, `win_print_spans.{h,c}`,
`win_cli.{h,c}`, `win_log.c`, `win_d2d_wrap.cpp`, `win_session.{h,c}`.

## 2. Работы по шагам

### Шаг 10. Снапшот-политика и баг `mismatch`

**Цель:** правка после старта `MakeDocument` не отменяет job и не даёт
тост; печатается снапшот. До старта — прежняя отмена.

**Правки (`win_print.cpp`):**
1. `PrintJobContext`: `std::atomic<bool> job_started{ false };`.
2. `MakeDocument`: после проверок `closed/cancel` на входе (до загрузки
   `current`/`style`) выставить `job_started = true`; цикл страниц
   продолжает проверять **только** `cancel` (системный Cancel/teardown/
   замена), не `job_started`.
3. `option_handler`: **удалить блок проверки версии/mismatch целиком**
   (`if (src_doc && version != snapshot) { mismatch = true; return; }`) —
   это P1-баг: тик проверяет `!mismatch` и никогда не отменяет. Тик сам
   обрабатывает изменение за ≤1 с. Публикация стиля и
   `invalidate_preview` для тумблеров остаются.
4. `print_session_tick`: при mismatch:
   ```cpp
   ctx->mismatch = true;
   if (ctx->job_started.load(std::memory_order_relaxed)) {
       win_log(WIN_LOG_INFO,
               "print: document changed during the job; printing the snapshot");
       return;                    // без тоста, cancel и teardown
   }
   win_toast_show(L"Document changed. Printing canceled.");
   print_session_teardown(ctx, "document changed", false);
   ```
5. `job_started` сбрасывается только с контекстом; повторный сеанс —
   новый `PrintJobContext`.

**Документация:**
- `docs/REQUIREMENTS.md` T16: заменить «правка во время задачи → тихая
  отмена + тост» на «правка до старта печати (flyout/preview) → тихая
  отмена + тост; после старта `MakeDocument` правка не отменяет —
  печатается снапшот, изменение только в логе».
- `docs/PLAN.md` M8.5: шаг 10 после реализации.
- `docs/notes/audit_print_win32_2026-12-02.md`: новый раздел/ID для
  внешнего аудита (mismatch, truncated job, session holes, thread
  affinity, ensure_layout, spans guard, LoadLibrary, minors) со
  статусами после реализации.
- Приёмка: новый сценарий (ниже) и/или чек-лист политики.

**Приёмка (ручная):**
- 100-страничный документ, Print; во время `MakeDocument`/`Close`
  напечатать символ. PDF содержит все страницы снапшота, правки в нём
  нет; тоста «Printing canceled» нет; в логе строка «document changed
  during the job; printing the snapshot»; job завершается `Submitted`.
- Правка при открытом flyout до Print → прежний тост и отмена.
- Системный Cancel во время job → job останавливается (не игнорируется).
- Повторный Ctrl+P после завершения работает.

**Выход:** поведение по таблице §0; fast/gate зелёные.

### Шаг 11. Не отправлять усечённое задание

**Цель:** при ошибке `paint`/`AddPage` job отменяется, а не закрывается
частичным; пустой диапазон не создаёт пустое задание.

**Правки:**
- `MakeDocument`: при `FAILED(add_hr)` (paint или AddPage) —
  `brd_print_job_cancel(ctx->machine)` **до** `brd_print_job_close`;
  при пустом `job_pages` — `E_INVALIDARG` до `brd_print_job_begin`
  (не пустой job). Учесть уже существующую отмену по `ctx->cancel`,
  чтобы не логировать двойную.
- `win_print_direct`: при ошибке paint/AddPage — `brd_print_job_cancel`
  до `Close` (сейчас `else Close` «release the broken job»); при
  `--pages` пустом пересечении — уже false до begin (проверить).
- Заменить литерал `0x8007003FL` на
  `HRESULT_FROM_WIN32(ERROR_PRINT_CANCELLED)` (SDK: ошибка 63 = 0x3F;
  проверено).
- `win_d2d_print.cpp`: в логе close использовать именованную константу.

**Тесты:** `test_print_win32/job_cancel_and_reuse` остаётся; при желании
добавить фейковый target, падающий на N-й AddPage (mem target уже есть),
и проверить, что Close не «успешен» без Cancel. Ручной direct на
принтер с ошибкой страницы — чек-лист.

**Выход:** ни один путь ошибки не отправляет частичное задание; пустой
диапазон — ошибка без begin.

### Шаг 12. Дыры жизненного цикла сеанса и watchdog

**Цель:** убрать 15-минутное зависание «session already active» и дыры
потери `Completed`.

**Правки (`win_print.cpp`):**
1. `on_print_task_requested`: `task_handler` создать и
   `add_Completed` зарегистрировать **сразу после `CreatePrintTask`**,
   до `get_Options`/опций. Ранний `return` при ошибке `get_Options`
   больше не оставляет задачу без completion-обработчика.
2. `show_handler`: если `status` не Completed, `op_hr` failed или
   `shown == FALSE` — поставить teardown в UI-очередь (`ctx->queue` +
   `kPrintDispatch`) либо вызвать, если это UI; teardown с причиной
   «show ui failed». Окно уже создано до `ShowPrintUIForWindowAsync`,
   очередь обработается.
3. `win_print_show`, busy-ветка: если `s_sess` и `s_sess->task` (UI
   ComPtr) пуст — `print_session_teardown(s_sess, "stale session
   replaced", false)` и продолжить новый сеанс; если task есть — лог
   (и, при желании, тост) и `return false`.
4. Все пути отказа после `add_PrintTaskRequested` (в частности ошибка
   `ShowPrintUIForWindowAsync`) — не просто `DestroyWindow`, а общий
   teardown/revoke: иначе подписка на `PrintTaskRequested` остаётся на
   общем `PrintManager`. Не вызывать `DestroyWindow` после teardown
   (teardown сам его уничтожает).
5. Watchdog: заменить `kSessionIdleMs` на
   `kNoTaskIdleMs = 2 * 60 * 1000` и проверять только сессию **без
   задачи** (`ctx->task == NULL`); при наличии task (и при
   `job_started`) idle-teardown не срабатывает — закрытие даёт
   `Completed`. `last_activity`/touch_session остаются.
   Опционально: длинный backstop (60 мин) на потерянный `Completed` —
   только если автор захочет.

**Приёмка:** открыть flyout, подождать/полистать — сеанс жив; закрыть
без печати — teardown по `Completed(Abandoned)`; повторный Ctrl+P сразу;
сессия без задачи (искусственно/после сбоя show) закрывается за 2 мин;
в логе нет «session already active» после Cancel.

**Выход:** нет 15-мин зависания; нет утечки подписки; повторная печать
работает.

### Шаг 13. Аффинность потоков control-plane

**Цель:** проверить, действительно ли `PrintTaskRequested`,
`SourceRequested`, `OptionChanged`, `Completed`, show-handler приходят
на UI-поток; API этого не гарантирует, probe B наблюдал UI/STA.

**Действия:**
1. Добавить в каждый handler лог
   `GetCurrentThreadId()`, `ctx->ui_tid`, `is_ui`.
2. Прогнать вручную: открыть flyout, превью, тумблеры, Print, Cancel,
   закрытие окна; собрать `bred4_dbg.log`.
3. Если всегда UI — зафиксировать допущение (и при желании Debug-assert),
   маршалинг не делать.
4. Если не всегда — спроектировать маршалинг:
   - UI-only операции (`DestroyWindow`, `SetTimer/KillTimer`,
     `win_prefs_set`, `s_sess`) — через очередь + `kPrintDispatch`;
   - `submitted`/`persisted` — atomic/mutex; `source` — mutex/ref;
   - COM-аргументы handler'ов могут быть не agile: сначала проверить,
     маршалить только состояние, а COM-вызовы делать на потоке вызова.
   Это отдельный план → аудит, не «на глаз».

**Выход:** лог-доказательство; при не-UI — согласованный план/фикс.

### Шаг 14. `ensure_layout` и сверка геометрии в `MakeDocument`

**Правки:**
- `ensure_layout` (`win_print.cpp`): вместо одного `wait_for(1500ms)` —
  цикл до 20–30 с с `wait_for(100ms)`, проверкой `closed`/`cancel` и
  `msg_wnd == NULL` (иначе `PostMessage(NULL, …)` уходит в очередь
  потока пула); по таймауту — NULL с логом.
- `MakeDocument`: перечитать `GetPageDescription` из переданных
  `print_task_options`, собрать ключ и сравнить с `entry->key`; при
  расхождении — `ensure_layout(ctx, dims)` (или E_FAIL), чтобы не
  печатать старую бумагу при только что изменённых опциях.

**Приёмка:** большой документ, смена бумаги → сразу Print; геометрия
совпадает; первый `Paginate` не падает по 1,5-с таймауту; в логе нет
`relayout wait timed out` на нормальном большом файле.

### Шаг 15. P3-гигиена (после P1/P2)

- `win_print_spans.c`: проверки `out_spans`/`out_count` **до** записи;
  `byte_len` с защитой `end < start`; `<stdbool.h>` в заголовке.
  Арифметика буферов (`slice_len+16`/`slice_len`) достаточна: таб/escape
  — один UTF-16 unit, 4-байтовый codepoint — два, кластер ≥1 байта;
  сценарий «потери строки из-за expansion» не воспроизводим. Но
  `n == 0` сейчас просто пропускает строку — сделать retry с удвоением
  и при повторе фейл страницы; тест с табами/escape'ами.
- `LoadLibraryEx` для **всех трёх** загрузок: `combase` (`win_print.cpp`),
  `prntvpt` (`win_d2d_print.cpp`), `dbghelp` (`win_log.c`). Helper
  `win_load_system_dll`: `GetModuleHandleW` → полный путь из
  `GetSystemDirectoryW` + `LoadLibraryExW(..., 0)` (работает на Win7 без
  KB2533623) либо `LOAD_LIBRARY_SEARCH_SYSTEM32` с фолбэком на полный
  путь, не на bare-имя. `third_party/darkmodelib/ModuleHelper.h` уже
  использует SYSTEM32 без фолбэка — чужой код, отметить, не патчить без
  необходимости.
- `win_print_direct`: проверять `fwrite`/`fclose`, при ошибке `ok=false`
  (+ удалить частичный файл).
- Разные сообщения: layout не создан (OOM) vs «Nothing to print».
- `draw_preview`: `Clear` перед `DrawImage` и (если увидите рваный
  preview) `Flush` до `DrawPage`; белая заливка страницы нужна
  preview/replay — если убирать из печати, добавить белый `Clear` в
  preview/replay и поправить тесты.
- Явные `= nullptr` полям `BrdPrintMachine`; **обязательно**
  `FakeXpsTarget::factory_` — конструктор user-provided, value-init его
  не обнуляет, а `CoCreateInstance` при ошибке не гарантирует NULL.
- `option_handler`: слить две одинаковые ветки; `<mutex>` включить явно
  в `win_print.cpp`.

### Шаг 16. Spans в core (очередь, не в этой серии)

Вынести `BrdPrintSpanStyle` в `core/brd_print.h`, сборщик
`win_print_spans.{c,h}` → `core/brd_print_spans.{c,h}`; painter включает
core-структуру; тесты/object-libs поправить. Сделать до mac/tty-слайса,
чтобы не появился второй сборщик. Пока не трогаем.

## 3. Проверки

- После каждого шага: `build.bat Debug`, `test.bat fast`; новые тесты —
  в `test_brd_print`/`test_print_win32`/`test_cli_win32`/`test_session_win32`
  по смыслу.
- В конце серии: `gate.bat` (59/59 + perf 3/3). Release/Asan — по
  указанию автора.
- Ручная приёмка: политика снапшота (§0), range-чек-лист
  `checklist_print_ranges_2026-12-02.md`, idle/повторная печать,
  thread-tid логи, direct с бумагой принтера, CLI `--encoding` на
  cp1251.
- Импорт-аудит exe: LoadLibrary меняет только способ загрузки, не
  таблицу импорта; после изменений проверить, что WinRT/combase
  по-прежнему не в статических импортах.

## 4. Что не делать

- Не возвращать отмену по правке после старта `MakeDocument` — это
  отменённая политика.
- Не убирать проверки `cancel` из цикла `MakeDocument`: системный
  Cancel, закрытие окна и замена документа должны останавливать job.
- Не менять `Cancel → Close` контракт (probe A2).
- Не переписывать `third_party/darkmodelib` без необходимости.

## 5. Открытые вопросы / риски

1. **Замена документа во время job.** По умолчанию оставляем abort
   (хук `WinSession` → `win_print_session_abort`), даже если job уже
   начат. Снапшот приватный и мог бы допечататься, но сессия/превью
   привязаны к `src_doc`; расширение политики на замену — отдельное
   решение (убрать чтение `src_doc` из тика/relayout, не отменять job).
2. **Watchdog.** Предложено: 2 мин idle только без задачи; с задачей —
   только `Completed`/owner close/replacement. Опциональный длинный
   backstop на потерянный completion — по решению автора.
3. **Аффинность потоков.** До логов не проектировать маршалинг;
   `Callback<>` agile — не гарантия UI.
4. **Белая заливка.** Убирать из печати только вместе с белым `Clear`
   в preview/replay; иначе поля предпросмотра/тестов станут
   неопределёнными.
5. **Внешний аудит:** сценарий «потери строки из-за expansion» не
   воспроизводим по арифметике буферов; оставляем только hardening
   (retry/fail-page), не «баг печати».
6. **A14/A15** остаются: preview+ranges — приёмка автором; автотесты
   frontend/direct — бэклог (headless-ядро сеанса).

## 6. Ссылки

- `docs/notes/audit_print_win32_2026-12-02.md` — исходный аудит (20
  находок, статусы шагов 1–9).
- `docs/notes/plan_print_fix_*_2026-12-02.md` и
  `audit_plan_print_fix_*_2026-12-02.md` — планы/аудиты шагов 1–9.
- `docs/notes/checklist_print_ranges_2026-12-02.md` — приёмка A14.
- `docs/REQUIREMENTS.md` T16, `docs/PLAN.md` M8.5,
  `docs/ARCHITECTURE.md` §13.
- `memo/facts-windows.md` — статус аудита; `memo/log-windows.md` —
  хронология.
