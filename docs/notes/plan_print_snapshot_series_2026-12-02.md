# План серии: снапшот-политика печати и остаток внешнего аудита (шаги 10–15)

Дата: 2026-12-02. База: `main`, HEAD `7e6c975`; дерево чистое;
`gate.bat` — 59/59 + perf 3/3. Основание:
`docs/notes/handoff_print_snapshot_policy_2026-12-02.md`, аудит
`docs/notes/audit_print_win32_2026-12-02.md`, чек-лист
`docs/notes/checklist_print_ranges_2026-12-02.md`.

Ритм прежний: на каждый шаг — план → аудит плана → реализация; после
шага `build.bat Debug` + `test.bat fast`; в конце серии `gate.bat`.
Release/Asan — только по явному указанию автора. Этот документ задаёт
очередь и рамки серии; перед реализацией шага его раздел может быть
вынесен в отдельный `plan_print_fix_*` с аудитом, чтобы диффы и
проверки оставались обозримыми.

## 1. Цель и границы

Закрыть остаток внешнего аудита 02.12 и зафиксировать решение автора
по снапшоту:

1. правка после старта `MakeDocument` не отменяет job — печатается
   снапшот сеанса (до старта — прежняя отмена с тостом);
2. ни один путь ошибки не отправляет усечённое задание;
3. убрать дыры жизненного цикла сеанса и 15-минутное зависание
   «session already active»;
4. получить лог-доказательство аффинности control-plane и только потом
   решать вопрос маршалинга;
5. сделать `ensure_layout` устойчивым к большим документам и сверять
   геометрию в `MakeDocument`;
6. P3-гигиена: spans, `LoadLibrary`, direct I/O, preview, мелочи.

Решения автора 02.12: 60-минутный backstop включён; замена документа
во время job — по-прежнему abort; spans API — вариант C
(`BrdPrintSpansResult` с plain-fallback на `ERROR`).

Вне серии: шаг 16 (spans в core — очередь до mac/tty), приёмка A14,
бэклог автотестов frontend/direct (A15), mac/tty-печать, Release/Asan
без указания автора.

## 2. Очередь и зависимости

| № | Шаг | Приоритет | Зависит от | Зачем в этом порядке |
|---|-----|-----------|------------|----------------------|
| 1 | 10. Снапшот-политика и баг `mismatch` | P1 | — | Решение автора и продуктовое поведение; тик перестаёт быть единственным обработчиком правки |
| 2 | 11. Не отправлять усечённое задание | P1 | — | Независимый путь ошибок; после него job всегда либо целый, либо отменён |
| 3 | 12. Дыры жизненного цикла и watchdog | P1/P2 | 10 | `Completed`/show/teardown должны быть закрыты до лог-пробы аффинности |
| 4 | 13. Аффинность потоков control-plane | P2 | 12 | Сначала измерение tid; маршалинг — только по факту |
| 5 | 14. `ensure_layout` и геометрия в `MakeDocument` | P2 | 12 | Нужен стабильный таймер/teardown; правка зависит от `job_started` |
| 6 | 15a. Spans/direct IO/preview/мелочи | P3 | 11 | Ошибки spans должны валить страницу, а не печатать её без цвета |
| 7 | 15b. `LoadLibraryEx` для system DLL | P3 | — | Изолированный хелпер и импорт-аудит, не смешивать с логикой печати |

Шаги 10 и 11 можно делать в любом порядке; 12 идёт после 10, потому что
`job_started` и политика тика меняют условия watchdog. 13 — измерение,
не реализация маршалинга. 15 разбит на два прохода: 15a — поведение и
память, 15b — загрузка DLL и импорт-аудит.

## 3. Шаг 10 — снапшот-политика и удаление mismatch-блока

### 3.1. Текущее состояние (проверено по коду)

- `PrintJobContext` (`win_print.cpp:131-196`) имеет `cancel`/`closed`/
  `mismatch` (`168-170`), но не имеет `job_started`.
- `MakeDocument` (`620-700`) проверяет `closed/cancel` на входе
  (`627-629`), затем берёт `current`/`style` (`633-638`) и в цикле
  страниц проверяет только `cancel` (`655`).
- `option_handler` (`1028-1059`) при расхождении версии ставит
  `mismatch = true` и делает `return S_OK` (`1051-1056`).
- `print_session_tick` (`1142-1159`) обрабатывает правку только при
  `!ctx->mismatch` (`1152`). После `option_handler` `mismatch` уже true,
  поэтому тик никогда не отменяет и не показывает тост — это P1-баг:
  «тихая отмена» не срабатывает, а job продолжает печать.
- `win_session` хук замены документа (`win_print_session_abort`,
  `1416-1421`) остаётся отдельной дверью и в этой политике не меняется.

### 3.2. Правки

1. В `PrintJobContext` добавить
   `std::atomic<bool> job_started{ false };` рядом с `cancel`/`closed`.
2. В `MakeDocument` выставить `job_started = true` после проверок
   `closed/cancel` и `touch_session`, но до загрузки `current`/`style`
   (то есть на входе в `MakeDocument`, до любых проверок наличия
   layout/style). Цикл страниц продолжает проверять **только**
   `cancel`: системный Cancel, teardown, закрытие окна и замена
   документа по-прежнему останавливают job.
3. Удалить из `option_handler` весь блок проверки версии/mismatch
   (`1051-1056`). Публикация стиля и `invalidate_preview` для
   тумблеров остаются: тумблер во время job меняет только preview,
   job печатает стиль, снятый в `MakeDocument` на входе.
4. `print_session_tick`:
   ```cpp
   ctx->mismatch = true;
   if (ctx->job_started.load(std::memory_order_relaxed)) {
       win_log(WIN_LOG_INFO,
               "print: document changed during the job; printing the snapshot");
       return;                    /* без тоста, cancel и teardown */
   }
   win_toast_show(L"Document changed. Printing canceled.");
   print_session_teardown(ctx, "document changed", false);
   ```
5. `job_started` не сбрасывается вручную: живёт до конца контекста;
   повторный Ctrl+P создаёт новый `PrintJobContext`.

Поведение по дверям — таблица §0 handoff: правка до старта —
`mismatch` + тост + teardown; после старта — только INFO-лог, job
печатает снапшот; системный Cancel/закрытие окна/замена документа
по-прежнему останавливают job; `Completed(Submitted)` — teardown без
cancel.

### 3.3. Тесты и приёмка

Автотеста на `win_print.cpp` нет (A15), поэтому приёмка ручная,
сценарии из handoff §2 (шаг 10):

- 100-страничный документ, Print; во время `MakeDocument`/`Close`
  напечатать символ. PDF содержит все страницы снапшота, правки нет;
  тоста «Printing canceled» нет; в логе строка «document changed during
  the job; printing the snapshot»; job завершается `Submitted`.
- Правка при открытом flyout до Print → прежний тост и отмена.
- Системный Cancel во время job → job останавливается (не игнорируется).
- Повторный Ctrl+P после завершения работает.

Запуск `bred4.exe` — только по явному разрешению автора (AGENTS).

### 3.4. Документация

- `docs/REQUIREMENTS.md` T16: заменить «правка во время задачи → тихая
  отмена + тост» на «правка до старта печати (flyout/preview) → тихая
  отмена + тост; после старта `MakeDocument` правка не отменяет —
  печатается снапшот, изменение только в логе».
- `docs/PLAN.md` M8.5: статус шага.
- `docs/ARCHITECTURE.md` §13 (`1090-1105`) и
  `docs/notes/design_print_threading_2026-12-01.md` §1/§5.2: старый
  контракт «mismatch → Cancel + тост» заменить на снапшот-политику.
- Аудит: новый ID A21 «правка после старта job» — статус после
  реализации.

**Выход:** поведение по таблице §0; fast/gate зелёные; в логе ровно
одна INFO-строка на правку во время job, без повторных тостов.

## 4. Шаг 11 — не отправлять усечённое задание

### 4.1. Текущее состояние

- `MakeDocument` начинает job (`643-649`) до чтения диапазонов
  (`651-652`); при ошибке paint/AddPage цикл делает `break`
  (`678-690`), затем вызывается только `brd_print_job_close`
  (`695-699`) — частичное задание уходит в `Close`.
- Пустой `job_pages` (например, диапазон 99–99 на 5-страничном
  документе) не проверяется: job `begin` уже сделан, страниц нет,
  `Close` закрывает пустое задание.
- `win_print_direct` при ошибке страницы делает
  `brd_print_job_close` в ветке `else` (`1545-1548`) без `Cancel`.
- Литерал `0x8007003FL` — в `win_d2d_print.cpp:748` и в комментарии
  `win_d2d_print.h:132`.

### 4.2. Правки

1. `MakeDocument`: прочитать `ranges` и собрать `job_pages` **до**
   `brd_print_job_begin`; если `pages.empty()` — `win_log(WIN_LOG_WARN,
   "print: job has no pages")` и `return E_INVALIDARG` без `begin`.
2. Ввести `bool canceled = false;`. В ветке `ctx->cancel` вызвать
   `brd_print_job_cancel` и выставить `canceled = true`; при
   `FAILED(add_hr)` от paint/AddPage вызвать `Cancel`, только если
   `!canceled` (без двойного Cancel и двойного лога). `Close`
   вызывается всегда после цикла; возврат — ошибка `Close`, иначе
   `add_hr`.
3. `win_print_direct`: при ошибке страницы вызвать
   `brd_print_job_cancel(machine)` **до** `brd_print_job_close`;
   убрать ветку «release the broken job» без Cancel.
4. Заменить литерал на `HRESULT_FROM_WIN32(ERROR_PRINT_CANCELLED)` в
   `win_d2d_print.cpp` и в комментарии заголовка (SDK: ошибка 63 =
   `0x3F`; проверено).

### 4.3. Тесты и приёмка

- `test_print_win32/job_cancel_and_reuse` остаётся: cancel → Close
  падает → машина принимает новый job. Это уже проверяет контракт
  Cancel→Close из probe A2.
- Добавить в `test_print_win32` кейс на пустой диапазон, если удастся
  проверить его без frontend-кода: `brd_print_resolve_range` уже
  тестируется в core; для `job_pages` (static в `win_print.cpp`) шва
  нет — оставить ручную приёмку через системный UI (диапазон за
  пределами документа).
- Опционально (бэклог): фейковый package target, падающий на N-й
  `AddPage`, чтобы проверить «Close без Cancel не успешен». Mem target
  уже есть, но production-путь frontend им не покрыт (A15).
- Ручная приёмка: direct-печать на принтер с ошибкой страницы (или
  `--out` с заведомо сломанным target) — job отменён, не отправлен
  частичным; пустой `--pages` — exit 1 до `begin`.

### 4.4. Документация

- Аудит: A22 «усечённое задание / пустой диапазон» — статус после
  реализации.
- T16: добавить, что пустой диапазон в flyout — ошибка задания, а не
  пустой job.
- `PLAN.md` M8.5: статус шага.

**Выход:** ни один путь ошибки не отправляет частичное задание;
пустой диапазон — `E_INVALIDARG` без `begin`; direct при ошибке
страницы делает Cancel→Close.

## 5. Шаг 12 — дыры жизненного цикла и watchdog

### 5.1. Текущее состояние

- `on_print_task_requested` создаёт task (`949-955`), затем читает
  options (`961-966`), и только после этого создаёт
  `task_handler`/`add_Completed` (`1069-1087`). Ранний `return` при
  ошибке options оставляет задачу без completion-обработчика.
- `show_handler` (`1386-1398`) только логирует статус; при
  `shown == FALSE`/ошибке show сеанс не закрывается.
- `win_print_show`, busy-ветка (`1283-1286`) возвращает false при
  любом `s_sess`, включая сессию с пустым `task` (мёртвая сессия).
- Ошибки после `add_PrintTaskRequested` (`1399-1405`) делают только
  `DestroyWindow`, не снимая подписку с общего `PrintManager`;
  `DestroyWindow` идёт и после возможного teardown.
- Watchdog — 15 минут idle для любой сессии (`224`, `1146-1151`),
  включая сессию с живой задачей; при потере `Completed` сессия
  висит до 15 минут, при этом `session already active` блокирует
  повторный Ctrl+P.

### 5.2. Правки

1. Ввести хелпер постановки teardown на UI-поток:
   ```cpp
   void teardown_async(const std::shared_ptr<PrintJobContext> &ctx,
                       const char *why)
   ```
   если `GetCurrentThreadId() == ctx->ui_tid` — вызвать teardown сразу;
   иначе положить задачу в `ctx->queue` под `queue_mutex` и
   `PostMessage(ctx->msg_wnd, kPrintDispatch, 0, 0)`; при NULL
   `msg_wnd` — лог и выход (сессия уже без окна).
2. `on_print_task_requested`: создать `task_handler` и вызвать
   `add_Completed` **сразу после** `CreatePrintTask`, до
   `put_IsPreviewEnabled` и `get_Options`. При любой ошибке после
   создания task (options, details, toggle, `add_Completed`) —
   `teardown_async(ctx, "task init failed")` и вернуть ошибку, чтобы
   не осталась задача без completion и без teardown. `task_handler`
   сам вызывает `teardown_async`, а не teardown напрямую (на случай
   не-UI потока — см. шаг 13).
3. `show_handler`: захватить `weak_ptr`; при
   `status != abi::Completed || FAILED(op_hr) || !shown` —
   `teardown_async(ctx, "show ui failed")`. Если `ctx->closed` — no-op.
   После `put_Completed` проверить `ctx->closed`: handler мог
   выполниться синхронно и уже уничтожить контекст; в этом случае
   `win_print_show` возвращает false и **не** присваивает `s_sess`.
4. Busy-ветка `win_print_show`: если `s_sess->task` пуст —
   `print_session_teardown(s_sess, "stale session replaced", false)` и
   продолжить новый сеанс; если task есть — лог
   `session already active` (при желании тост) и `return false`.
5. После успешного `add_PrintTaskRequested` присвоить `s_sess = ctx`
   сразу (до show); все последующие отказы (включая ошибку
   `ShowPrintUIForWindowAsync`) проводить через teardown/revoke, без
   отдельного `DestroyWindow` после teardown. Отказы до подписки
   (`source`, `GetForWindow`) остаются с `DestroyWindow`: подписки ещё
   нет.
6. Watchdog: `kNoTaskIdleMs = 2 * 60 * 1000` вместо `kSessionIdleMs`;
   idle-teardown только при `!ctx->task && !job_started`; при живой
   задаче сессию закрывает `Completed`, owner close или замена
   документа. `last_activity`/`touch_session` остаются.
   Длинный backstop 60 минут — принято автором 02.12:
   `kSessionBackstopMs = 60 * 60 * 1000`; при
   `idle >= kSessionBackstopMs` teardown срабатывает независимо от
   task/job_started (закрывает потерянный `Completed`). Двухминутный
   idle остаётся только для сессии без задачи; при живой задаче до
   60 минут сессию закрывает `Completed`, owner close или замена
   документа.

### 5.3. Приёмка

- Открыть flyout, подождать/полистать — сеанс жив; закрыть без
  печати — teardown по `Completed(Abandoned)`; повторный Ctrl+P сразу
  работает.
- Сессия без задачи (искусственно/после сбоя show) закрывается за
  2 минуты.
- В логе нет `session already active` после Cancel.
- Сбой show (например, закрыть окно во время показа) не оставляет
  подписку и не блокирует повторную печать.

### 5.4. Документация

- Аудит: A23 «жизненный цикл сеанса и watchdog» — статус после
  реализации.
- `design_print_threading_2026-12-01.md` §6: три двери teardown,
  watchdog без задачи, backstop.
- `ARCHITECTURE.md` §13 — если там описан 15-минутный cap.

**Выход:** нет 15-минутного зависания; нет утечки подписки; повторная
печать работает; `Completed` любого статуса закрывает сеанс.

## 6. Шаг 13 — аффинность потоков control-plane

### 6.1. Действия

1. Добавить лог в каждый control-plane handler:
   `GetCurrentThreadId()`, `ctx->ui_tid`, `is_ui` — для
   `PrintTaskRequested`, `SourceRequested`, `OptionChanged`,
   `Completed`, show-handler. Для сравнения — лог tid в
   `MakeDocument`/`Paginate`/`MakePage` (ожидается пул).
2. Прогнать вручную: открыть flyout, превью, тумблеры, Print, Cancel,
   закрытие окна; собрать `bred4_dbg.log`. Запуск exe — только с
   разрешения автора.
3. Если всегда UI — зафиксировать допущение в design §5.1 и, при
   желании, добавить `assert`/Debug-лог в control-plane; маршалинг не
   делать.
4. Если не всегда — отдельный план → аудит маршалинга:
   - UI-only операции (`DestroyWindow`, `SetTimer/KillTimer`,
     `win_prefs_set`, `s_sess`, `task`/`details` ComPtr) — только через
     очередь + `kPrintDispatch`;
   - `submitted`/`persisted` — atomic/mutex;
   - COM-аргументы handler'ов могут быть не agile: сначала проверить,
     маршалить только состояние, COM-вызовы делать на потоке вызова.

### 6.2. Выход

Лог-доказательство по каждому handler; при не-UI — согласованный
план/фикс, а не «на глаз».

### 6.3. Документация

- Аудит: A24 «аффинность control-plane» — статус после пробы.
- `design_print_threading_2026-12-01.md` §5.1 — таблица потоков с
  фактическим результатом.

## 7. Шаг 14 — `ensure_layout` и сверка геометрии

### 7.1. Текущее состояние

- `ensure_layout` (`493-540`) делает один `wait_for(1500ms)`
  (`531-535`); `PostMessage(ctx->msg_wnd.load(), ...)` (`529`) может
  уйти с NULL HWND в очередь потока пула и никогда не выполниться.
- `MakeDocument` не перечитывает `GetPageDescription` из переданных
  options, а использует `entry`, снятый на входе (`633-638`): при
  только что изменённой бумаге job может напечатать старую геометрию.

### 7.2. Правки

1. `ensure_layout`: вместо одного ожидания — цикл до 30 с с
   `wait_for(100ms)`; на каждой итерации проверять `closed`/`cancel`;
   перед `PostMessage` проверять `msg_wnd != NULL` (иначе лог и NULL,
   без поста в никуда); по таймауту — NULL с логом
   `print: relayout wait timed out`.
2. Вынести чтение `PageDims` из options в общий хелпер (сейчас код
   `Paginate` `713-728`); использовать в `Paginate` и `MakeDocument`.
   В `MakeDocument` после чтения options собрать `quant_key` и
   сравнить с `entry->key`; при расхождении вызвать
   `ensure_layout(ctx, dims)`. Если options/`GetPageDescription`
   недоступны — работать с текущим `entry` (DEBUG-лог), не ломая
   прямой путь.
3. После `ensure_layout` перечитать `entry` и `style`; использовать
   новый `entry` для `page_count`, `dims` и цикла страниц. При NULL —
   `E_FAIL` (или `E_ABORT`, если `closed/cancel`).
4. Проверить, что `build_and_publish` из очереди после таймаута не
   публикует layout для уже закрытого контекста (в лямбде уже есть
   проверка `closed/cancel`; оставить).

### 7.3. Приёмка

- Большой документ, смена бумаги → сразу Print: геометрия совпадает,
  первый `Paginate` не падает по 1,5-с таймауту.
- В логе нормального большого файла нет `relayout wait timed out`.
- Повторная печать после смены бумаги использует новый layout.

### 7.4. Документация

- Аудит: A25 «ensure_layout и геометрия в MakeDocument» — статус
  после реализации.
- `PLAN.md` M8.5: статус шага.

## 8. Шаг 15a — spans, direct I/O, preview, мелочи

### 8.1. Spans

- `win_print_spans.c:42-44` пишет `*out_spans = NULL; *out_count = 0;`
  **до** проверки указателей — при NULL-аргументе падение. Сначала
  проверить `out_spans`/`out_count`, затем писать.
- `win_print_spans.h` использует `bool`, но не включает
  `<stdbool.h>` — добавить (C-заголовок должен быть самодостаточным).
- `push_span` (`win_print_spans.c:31-32`) вычитает `end - start` без
  защиты: при `end < start` — underflow в `byte_len`. Отбрасывать
  такие спаны до записи.
- `n == 0` от `brd_lex_line_view` сейчас просто пропускает строку.
  Принят вариант C: вернуть из `win_print_page_spans` не `bool`, а
  `BrdPrintSpansResult` (`BRD_PRINT_SPANS_OK`,
  `BRD_PRINT_SPANS_NO_LEXER`, `BRD_PRINT_SPANS_ERROR`).
  - `NO_LEXER` — документ без лексера/выше лимита: `spans = NULL`,
    страница печатается plain, без ERROR-лога.
  - `ERROR` — OOM/сбой lex или `push_span`: ERROR-лог с page/row,
    `spans = NULL`, страница печатается plain. Текст при этом не
    теряется (спаны — только подсветка), падение задания из-за
    косметики отвергнуто.
  - `n == 0` на непустом слайсе — retry один раз; при повторе `ERROR`.
    Внутренний буфер `brd_lex_line_view` уже `slice_len + 1`, а
    `SpanBuf` удваивается, поэтому «удвоение» из внешнего аудита не
    применимо; повторного вызова и классификации достаточно.
- Вызовы (`MakeDocument:665-669`, `MakePage:794-798`, direct
  `1523-1527`) переключаются с `if (!...)` на разбор результата;
  `ERROR` не меняет ход печати, только лог. Тест с табами/escape'ами
  обязателен: подтвердить, что такие строки дают спаны (а не ложный
  `ERROR`), и что пустая/whitespace-строка не считается сбоем.

### 8.2. Direct I/O

- `win_print_direct` (`1571-1577`): проверять `fwrite` (короткая
  запись) и `fclose`; при ошибке `ok = false` и удалить частичный
  файл (`_wremove(out_path)`).
- Разные сообщения: layout не создан (OOM/ошибка) → отдельный тост/лог
  «Print layout failed»; пустой документ → «Nothing to print» (сейчас
  оба пути дают «Nothing to print», `win_print.cpp:1325-1327`,
  `1482-1484`).

### 8.3. Preview и мелочи

- `brd_print_machine_draw_preview` (`win_d2d_print.cpp:908-953`):
  `dc->Clear(white)` перед `DrawImage`; при рваном preview — `Flush`
  до `DrawPage`. Белая заливка страницы в painter (`paint_page`)
  остаётся обязательной для preview/replay; если её убирать из
  печати — добавить белый `Clear` в preview/replay и поправить тесты
  (отдельное решение, не в этом проходе).
- Явные `= nullptr` полям `BrdPrintMachine` (fac/d3d/dev/dw/wic/fmt/
  pkg/ctl) и **обязательно** `FakeXpsTarget::factory_`: конструктор
  user-provided, value-init не обнуляет, а `CoCreateInstance` при
  ошибке не гарантирует NULL.
- `option_handler`: слить две одинаковые ветки `kToggleMono`/
  `kToggleNums`; включить `<mutex>` явно в `win_print.cpp`.
- Проверить `fwrite`/`fclose` и удаление частичного файла тестом CLI
  (`test_cli_win32`) на путь с недоступным каталогом/ошибкой записи,
  если удастся без принтера; иначе — ручная приёмка.

### 8.4. Документация

- Аудит: A26 «spans guard/retry», A28 «direct I/O, preview, мелочи» —
  статусы после реализации.
- `PLAN.md` M8.5: статус шага.

## 9. Шаг 15b — `LoadLibraryEx` для system DLL

- Добавить общий хелпер `win_load_system_dll(const wchar_t *name)`:
  `GetSystemDirectoryW` → полный путь → `LoadLibraryExW(path, NULL, 0)`
  (работает на Win7 без KB2533623; bare-имя не использовать).
  Разместить как `static inline` в новом
  `src/platform/win32/win_dll.h`, чтобы не плодить дубликаты символов
  в object-библиотеках; альтернатива — отдельная static-библиотека,
  если inline не нравится.
- Три call site: `combase` (`win_print.cpp:1222`), `prntvpt`
  (`win_d2d_print.cpp:679`), `dbghelp` (`win_log.c:167`).
- `third_party/darkmodelib/ModuleHelper.h` уже использует SYSTEM32 без
  фолбэка — чужой код, отметить, не патчить без необходимости.
- Импорт-аудит exe после изменений: `dumpbin //imports` — WinRT/
  combase по-прежнему не в статических импортах; `WINSPOOL.DRV`
  остаётся единственным ожидаемым добавлением.

**Выход:** все три загрузки идут по полному system32-пути; import
audit чистый.

## 10. Проверки и гейты

После каждого шага:

```
build.bat Debug
test.bat fast
```

В конце серии:

```
gate.bat
```

Release/Asan — только по указанию автора (`gate.bat release` /
`test.bat full Asan`). Ручная приёмка — по сценариям §3.3, §5.3, §6,
§7.3 и чек-листу диапазонов `checklist_print_ranges_2026-12-02.md`.
Тесты не должны нарушать `test_hermetic`: без видимых окон, фокуса и
`Sleep`; автоскролл — по виртуальным часам.

## 11. Риски и открытые решения

1. **Замена документа во время job — принято: abort.** Автор 02.12
   подтвердил: `WinSession` → `win_print_session_abort` остаётся, даже
   если job уже начат; снапшот-политику на замену не расширяем. Это
   проще по коду: не нужно убирать чтение `src_doc` из тика и relayout
   и разделять жизненный цикл сессии и документа.
2. **Watchdog-backstop — принято: 60 минут.** Автор 02.12 принял
   рекомендацию: 2 минуты idle только без задачи плюс 60-минутный
   backstop на потерянный `Completed` независимо от task. Сессия с
   живой задачей и без событий дольше 60 минут закрывается — это
   сознательная страховка от утечки.
3. **Аффинность потоков.** До логов §6 маршалинг не проектировать;
   `Callback<>` agile — не гарантия UI.
4. **Spans API — принято: вариант C.** `BrdPrintSpansResult`
   (`OK`/`NO_LEXER`/`ERROR`); `ERROR` логируется и печатается plain,
   страница не падает. Детали — §8.1.
5. **Белая заливка.** Убирать из печати только вместе с белым
   `Clear` в preview/replay; иначе поля предпросмотра/тестов станут
   неопределёнными.
6. **A14/A15** остаются: preview+ranges — приёмка автором;
   автотесты frontend/direct — бэклог (headless-ядро сеанса).

## 12. Вне серии

- Шаг 16: перенос `BrdPrintSpanStyle` в `core/brd_print.h` и
  `win_print_spans.{c,h}` → `core/brd_print_spans.{c,h}` — очередь до
  mac/tty, чтобы не появился второй сборщик.
- Приёмка A14 (preview + `CustomPageRanges`) и бэклог A15.
- mac/tty-печать.
- Release/Asan без указания автора.

## 13. Фиксация результатов

После каждого шага: обновить статус в этом плане (или в отдельном
`plan_print_fix_*`), строку аудита (A21–A28), `PLAN.md` M8.5 и
`memo/facts-windows.md`; запись в `memo/log-windows.md` — по ритму
проекта. Коммит/пуш — автоматически после логической правки.
