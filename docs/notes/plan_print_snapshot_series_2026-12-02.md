# План серии: снапшот-политика печати и остаток внешнего аудита (шаги 10–15)

Дата: 2026-12-02. База: `main`, HEAD `7e6c975`; дерево чистое;
`gate.bat` — 59/59 + perf 3/3. Основание:
`docs/notes/handoff_print_snapshot_policy_2026-12-02.md`, аудит
`docs/notes/audit_print_win32_2026-12-02.md`, чек-лист
`docs/notes/checklist_print_ranges_2026-12-02.md`. Аудит плана:
`docs/notes/audit_plan_print_snapshot_series_2026-12-02.md` — принят с
правками (заморозка снапшота, `job_started` перед `job_begin`,
`page_failed`, состояние show/task, `n == 0` — норма).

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
| 1 | 10. Снапшот-политика, заморозка снапшота и баг `mismatch` | P1 | — | Решение автора; без заморозки relayout клонирует живой документ и ломает обещание «печатается снапшот» |
| 2 | 11. Не отправлять усечённое задание | P1 | — | Независимый путь ошибок; после него job всегда либо целый, либо отменён |
| 3 | 12. Дыры жизненного цикла и watchdog | P1/P2 | 10 | `Completed`/show/teardown должны быть закрыты до лог-пробы аффинности |
| 4 | 13. Аффинность потоков control-plane | P2 | 12 | Сначала измерение tid; маршалинг — только по факту |
| 5 | 14. `ensure_layout` и геометрия в `MakeDocument` | P2 | 12 | Нужен стабильный таймер/teardown; правка зависит от `job_started` |
| 6 | 15a. Spans/direct IO/preview/мелочи | P3 | 11 | Spans enum с plain-fallback: `n == 0` — норма, а не ошибка |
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
  `!ctx->mismatch` (`1152`). Обычная правка без `OptionChanged` тиком
  ловится; но после `OptionChanged` с расхождением версии `mismatch`
  уже true, и тик навсегда перестаёт отменять/тостить — это P1-баг
  пути «правка + тумблер», а не «тик не работает всегда».
- `build_and_publish` (`451-487`) клонирует живой `ctx->src_doc`
  (`468`). `Paginate`/`ensure_layout` после правки строят layout из
  нового содержимого; ключ `LayoutEntry` (`200-209`) и `quant_key`
  (`334-344`) содержат только геометрию, без `content_version`.
  Поэтому обещание «печатается снапшот, снятый при открытии сеанса»
  сейчас не выполняется, как только нужен relayout.
- `win_session` хук замены документа (`win_print_session_abort`,
  `1416-1421`) остаётся отдельной дверью и в этой политике не меняется.

### 3.2. Правки

1. В `PrintJobContext` добавить
   `std::atomic<bool> job_started{ false };` рядом с `cancel`/`closed`.
2. **Заморозить снапшот.** Добавить в контекст
   `std::shared_ptr<LayoutEntry> snapshot;` — первый layout, построенный
   в `win_print_show` на A4 (он же пиннится, чтобы LRU его не вытеснил).
   В `build_and_publish` выбирать источник:
   ```cpp
   BrdDoc *src = ctx->snapshot
       ? brd_print_layout_doc(ctx->snapshot->layout)
       : ctx->src_doc;
   BrdPrintLayout *layout = brd_print_layout_create(src, &g, &hooks,
                                                     win_vmem_ops());
   ```
   Первый вызов (`snapshot == NULL`) идёт от `src_doc`; в
   `win_print_show` после успешного `build_and_publish` выполнить
   `ctx->snapshot = entry;`. Все последующие relayout'ы клонируют
   неизменяемый клон, а не живой документ. `win_print_direct` relayout'ов
   не делает, ему заморозка не нужна.
3. **Версия в ключе.** Добавить `uint32_t version` в `LayoutEntry`;
   заполнять `brd_print_content_version(layout)`. В `ensure_layout`
   считать совпадением только `version == ctx->snapshot_version`;
   в `build_and_publish` после создания проверять версию и при
   расхождении логировать ERROR и уничтожать entry (не публиковать).
   Это страховка на случай, если заморозка где-то обойдена.
4. **Порядок `MakeDocument`:**
   проверки `closed/cancel` → `doc_package_target` → загрузка
   `entry`/`style` → проверка `entry->version == snapshot_version`
   (иначе `E_ABORT`) → чтение options/dims и `ensure_layout` (шаг 14) →
   перечитывание `entry` → `page_count` → `read_ranges`/`job_pages` →
   проверка пустого списка (шаг 11) → `job_started = true` → `job_begin`
   → цикл страниц (проверяет только `cancel`) → `Close`.
   `job_started` ставится **непосредственно перед** `job_begin`, а не на
   входе: провал target/layout/style/relayout/ranges не должен глушить
   предстартовую отмену. Цикл страниц и `Close` по-прежнему проверяют
   только `cancel` (системный Cancel, teardown, закрытие окна, замена
   документа).
5. Удалить из `option_handler` весь блок проверки версии/mismatch
   (`1051-1056`). Публикация стиля и `invalidate_preview` для
   тумблеров остаются: тумблер во время job меняет только preview,
   job печатает стиль, снятый в `MakeDocument` на входе.
6. `print_session_tick`:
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
7. `job_started` не сбрасывается вручную: живёт до конца контекста;
   повторный Ctrl+P создаёт новый `PrintJobContext`.
8. **Гонка 1 Гц.** Правка между последним тиком и входом в
   `MakeDocument` может не дать тоста/отмены: тик ещё не увидел
   расхождение, а `MakeDocument` уже начал job. Снапшот при этом
   консистентен (заморожен), поэтому печатать безопасно; окно <1 с
   принимается и документируется в аудите, cross-thread чтение
   `src_doc->content_version` с пула не добавляем.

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
- Правка + смена бумаги в flyout до Print → layout строится из
  замороженного снапшота, не из правленого документа.
- Системный Cancel во время job → job останавливается (не игнорируется).
- Повторный Ctrl+P после завершения работает.

Запуск `bred4.exe` — только по явному разрешению автора (AGENTS).

### 3.4. Документация

- `docs/REQUIREMENTS.md` T16: заменить «правка во время задачи → тихая
  отмена + тост» на «правка до старта печати (flyout/preview) → тихая
  отмена + тост; после старта `MakeDocument` правка не отменяет —
  печатается снапшот, изменение только в логе».
- `docs/PLAN.md` M8.5: статус шага.
- `docs/ARCHITECTURE.md` §13 (`1066`) и
  `docs/notes/design_print_threading_2026-12-01.md` §4/§5.2: старый
  контракт «mismatch → Cancel + тост» заменить на снапшот-политику;
  зафиксировать, что ключ layout'а — `(content_version, geom)`, а
  relayout'ы строятся из замороженного клона.
- `src/platform/win32/win_print.h:42-46`: убрать «content mismatch» из
  списка дверей `style_changed`; после старта job mismatch не делает
  teardown.
- Аудит: новый ID A21 «правка после старта job и заморозка снапшота» —
  статус после реализации.

**Выход:** поведение по таблице §0; relayout не читает живой документ;
fast/gate зелёные; в логе ровно одна INFO-строка на правку во время
job, без повторных тостов.

**Статус — СДЕЛАНО 2026-12-02.** Заморозка (`ctx->snapshot`),
`content_version` в `LayoutEntry`/поиске, `job_started` после
`brd_print_job_begin`, mismatch-блок удалён, тик с INFO-логом; T16,
ARCHITECTURE §13, design §4, `win_print.h`, PLAN M8.5 и аудит A21
обновлены. Debug-сборка, `test_print_win32` 16/16, fast 58/58. Ручная
приёмка снапшот-политики — за автором (нужен запуск exe).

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

1. **Порядок `MakeDocument`** (совместно с шагом 14): options → dims →
   `ensure_layout` → перечитывание `entry` → `page_count` →
   `read_ranges`/`job_pages` → проверка пустого списка → `job_started`
   → `job_begin`. `job_pages` должен строиться по **новому** `entry`,
   иначе диапазоны у старого конца документа станут пустыми/сдвинутся.
2. Если `pages.empty()` — `win_log(WIN_LOG_WARN, "print: job has no
   pages")` и `return E_INVALIDARG` **до** `job_begin` и до
   `job_started`. Это fatal-ошибка `MakeDocument`: после появления
   `teardown_async` (шаг 12) поставить teardown, чтобы не ждать
   60-минутный backstop при потерянном `Completed`; до шага 12 —
   осознанно полагаться на completion/backstop.
3. Ввести `bool canceled = false;` и `bool page_failed = false;`.
   В ветке `ctx->cancel` вызвать `brd_print_job_cancel` и выставить
   `canceled = true`; при `FAILED(add_hr)` от paint/AddPage —
   `page_failed = true` и `Cancel`, если
   `!canceled && !ctx->cancel.load(...)` (teardown мог уже отменить job
   во время paint/AddPage; двойной Cancel и двойной лог не нужны).
   `Close` вызывается всегда после цикла. Возврат:
   `page_failed ? add_hr : (FAILED(hr_close) ? hr_close : add_hr)`.
   Успешный `Close` **не** делает частичное задание успешным.
4. `win_print_direct`: ввести `bool page_failed = false;`; при ошибке
   страницы вызвать `brd_print_job_cancel(machine)` **до**
   `brd_print_job_close`; убрать ветку «release the broken job» без
   Cancel. После Close:
   ```cpp
   ok = SUCCEEDED(hr) && !page_failed;
   ```
   и при `!ok` не писать `--out` (файл не открывать), даже если
   поздний Cancel проиграл гонку и Close вернул `S_OK`. В лог — факт
   гонки `Cancel`/`Close`.
5. Заменить литерал на `HRESULT_FROM_WIN32(ERROR_PRINT_CANCELLED)` в
   `win_d2d_print.cpp` и в комментарии заголовка (SDK: ошибка 63 =
   `0x3F`; проверено).

### 4.3. Тесты и приёмка

- `test_print_win32/job_cancel_and_reuse` остаётся: cancel → Close
  падает → машина принимает новый job. Это уже проверяет контракт
  Cancel→Close из probe A2.
- Добавить в `test_print_win32` кейс на пустой диапазон/`job_pages`,
  если удастся проверить его без frontend-кода: `brd_print_resolve_range`
  уже тестируется в core; для `job_pages` (static в `win_print.cpp`)
  шва нет — либо вынести чистую функцию в тестируемое место, либо
  оставить ручную приёмку через системный UI (диапазон за пределами
  документа).
- Фейковый package target, падающий на N-й `AddPage`, — не бэклог, а
  желаемый тест P1: он проверяет, что `page_failed` сильнее успешного
  `Close` и что частичный поток не пишется в `--out`. Если fake
  требует отдельного шва, добавить test-only фабрику в
  `win_d2d_print.h`/`test_print_win32.c` (mem target уже есть).
- Ручная приёмка: direct-печать на принтер с ошибкой страницы (или
  `--out` с заведомо сломанным target) — job отменён, не отправлен
  частичным; пустой `--pages` — exit 1 до `begin`.

### 4.4. Документация

- Аудит: A22 «усечённое задание / пустой диапазон» — статус после
  реализации.
- T16: добавить, что пустой диапазон в flyout — ошибка задания, а не
  пустой job.
- `docs/notes/checklist_print_ranges_2026-12-02.md` сценарий 5:
  out-of-range selection теперь даёт `E_INVALIDARG` до `begin`, а не
  «0 страниц в MakeDocument».
- `PLAN.md` M8.5: статус шага.

**Выход:** ни один путь ошибки не отправляет частичное задание и не
пишет частичный `--out`; пустой диапазон — `E_INVALIDARG` без `begin`;
direct при ошибке страницы делает Cancel→Close и возвращает false даже
при успешном Close.

**Статус — СДЕЛАНО 2026-12-02.** `MakeDocument` читает `ranges`/
`job_pages` до `begin`, пустой список → `E_INVALIDARG`; `page_failed`
force-ит провал даже при успешном `Close`; при ошибке paint/AddPage
делается Cancel (с учётом уже выставленного `ctx->cancel`); direct
делает Cancel→Close, не пишет `--out` при ошибке страницы; литерал
`0x8007003F` заменён на `HRESULT_FROM_WIN32(ERROR_PRINT_CANCELLED)`.
Debug, `test_print_win32` 16/16, fast 58/58. Ручная приёмка пустого
диапазона/ошибки страницы — за автором.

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
   если `ctx->closed` — no-op; если
   `GetCurrentThreadId() == ctx->ui_tid` — вызвать teardown сразу;
   иначе положить в `ctx->queue` задачу, захватившую **`weak_ptr`**
   (не сильный `shared_ptr`, иначе контекст держит сам себя), и
   `PostMessage(ctx->msg_wnd.load(), kPrintDispatch, 0, 0)`.
   При NULL `msg_wnd` или неудачном `PostMessage` — лог и выход
   (weak-capture не даёт цикла; задача доживёт до drain в teardown).
2. `on_print_task_requested`: создать `task_handler` и вызвать
   `add_Completed` **сразу после** `CreatePrintTask`, до
   `put_IsPreviewEnabled` и `get_Options`. Fatal — только
   `CreatePrintTask`, `get_Options`, `add_Completed`; при их провале
   `teardown_async(ctx, "task init failed")` и вернуть ошибку.
   `put_IsPreviewEnabled`, `put_MediaSize`, page-range options,
   `PrintTaskOptionDetails`, `CreateToggleOption`, `add_OptionChanged`
   остаются best-effort: ошибка логируется, печать продолжается с
   дефолтами (не отключать печать на системах без option-details).
   `task_handler` сам вызывает `teardown_async`, а не teardown
   напрямую (на случай не-UI потока — см. шаг 13); `submitted` сделать
   `std::atomic<bool>`, чтобы запись из handler'а и чтение в UI-teardown
   не были гонкой.
3. `show_handler`: захватить `weak_ptr`; при
   `status != abi::Completed || FAILED(op_hr) || !shown` —
   `teardown_async(ctx, "show ui failed")`. Если `ctx->closed` — no-op.
   Проверять `Callback.Get()`, `show_action` и результат
   `put_Completed`: при провале handler не придёт, поэтому сразу
   teardown, а не ждать backstop.
4. Порядок `s_sess`: присвоить `s_sess = ctx` после успешного
   `add_PrintTaskRequested`, до создания show-action. После
   `put_Completed` проверить `ctx->closed`/`ctx->msg_wnd`: handler мог
   выполниться синхронно и уже уничтожить окно/контекст; тогда
   `win_print_show` возвращает false и не вызывает `SetTimer` на
   уничтоженном окне.
5. Busy-ветка `win_print_show`: **не** считать пустой `task` признаком
   мёртвой сессии — это нормальный flyout до нажатия Print. Заменять
   сессию только если она явно мертва (`s_sess->closed`) или не имеет
   `show_action` (show не создавался/провалился); иначе лог
   `session already active` и `return false`. Живой flyout не рвать.
6. После `add_PrintTaskRequested` все отказы (включая ошибку
   `ShowPrintUIForWindowAsync`) проводить через teardown/revoke, без
   отдельного `DestroyWindow` после teardown. Отказы до подписки
   (`source`, `GetForWindow`) остаются с `DestroyWindow`: подписки ещё
   нет. В `print_session_teardown` добавить ранний `if (ctx->closed)
   return;`, обменять/выполнить `ctx->queue` при `closed=true`, чтобы
   разрешить ожидающие promise, и не вызывать `DestroyWindow` повторно.
7. Watchdog: `kNoTaskIdleMs = 2 * 60 * 1000` вместо `kSessionIdleMs`;
   idle-teardown только при `!ctx->task && !job_started`; при живой
   задаче сессию закрывает `Completed`, owner close или замена
   документа. `last_activity`/`touch_session` остаются.
   **Tradeoff:** flyout без задачи, не приславший ни одного callback
   дольше 2 минут, будет закрыт — это цена устранения 15-минутного
   зависания; активные действия (preview/тумблеры) обновляют
   `last_activity`. Длинный backstop 60 минут — принято автором 02.12:
   `kSessionBackstopMs = 60 * 60 * 1000`; при
   `idle >= kSessionBackstopMs` teardown срабатывает независимо от
   task/job_started (закрывает потерянный `Completed`).

### 5.3. Приёмка

- Открыть flyout, полистать/переключить тумблеры — сеанс жив; закрыть
  без печати — повторный Ctrl+P не должен упираться в
  `session already active` дольше 2 минут (teardown по idle, если
  `Completed(Abandoned)` не пришёл).
- Сессия без задачи и без show-action (искусственно/после сбоя show)
  закрывается за 2 минуты.
- В логе нет `session already active` после Cancel (с учётом 2-мин
  окна).
- Сбой show (например, закрыть окно во время показа) не оставляет
  подписку и не блокирует повторную печать.
- Тихий flyout без событий >2 мин закрывается — принятый tradeoff,
  зафиксировать в логе `session idle timeout`.

### 5.4. Документация

- Аудит: A23 «жизненный цикл сеанса и watchdog» — статус после
  реализации.
- `design_print_threading_2026-12-01.md` §6: три двери teardown,
  watchdog без задачи, backstop.
- `ARCHITECTURE.md` §13 — если там описан 15-минутный cap.

**Выход:** нет 15-минутного зависания; нет утечки подписки; повторная
печать работает; `Completed` любого статуса закрывает сеанс.

**Статус — СДЕЛАНО 2026-12-02.** `add_Completed` регистрируется сразу
после `CreatePrintTask`; fatal только `CreatePrintTask`/`get_Options`/
`add_Completed`; optional details/toggle/media/range остаются
best-effort. `teardown_async` кладёт weak-capture в очередь и проверяет
`PostMessage`; teardown drain'ит очередь, `submitted` стал atomic,
show-handler проверяет `Callback.Get`/`put_Completed` и делает teardown
при неудаче; `s_sess` ставится после подписки, `SetTimer` — только на
живом окне. Busy-ветка не рвёт живой flyout (stale только `closed`/нет
`show_action`), watchdog: 2 мин без задачи + 60 мин backstop. Debug,
`test_print_win32` 16/16, fast 58/58. Ручная приёмка flyout/Cancel —
за автором.

## 6. Шаг 13 — аффинность потоков control-plane

### 6.1. Действия

1. Добавить лог в каждый control-plane handler:
   `GetCurrentThreadId()`, `ctx->ui_tid`, `is_ui` — для
   `PrintTaskRequested`, `SourceRequested`, `OptionChanged`,
   `Completed`, show-handler и `GetPreviewPageCollection`. Для
   сравнения — лог tid в `MakeDocument`/`Paginate` (ожидается пул);
   `MakePage` вызывается каждые 6–15 мс, поэтому его tid логировать
   один раз на сеанс или rate-limit на DEBUG, иначе лог заливается.
   Также логировать `kPrintDispatch`/`WM_TIMER`, чтобы подтвердить, что
   очередь control-plane исполняется на UI.
2. Прогнать вручную: открыть flyout, превью, тумблеры, Print, Cancel,
   закрытие окна; собрать `bred4_dbg.log`. Запуск exe — только с
   разрешения автора.
3. Если всегда UI — зафиксировать допущение в design §1 (таблица
   потоков) и, при желании, добавить `assert`/Debug-лог в
   control-plane; маршалинг не делать.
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

**Статус — ЛОГИРОВАНИЕ СДЕЛАНО 2026-12-02, проба за автором.** Добавлен
`log_tid` и вызовы в `PrintTaskRequested`, `SourceRequested`,
`OptionChanged`, `Completed`, `ShowUI`, `GetPreviewPageCollection`,
`MakeDocument`, `Paginate`, первом `MakePage`, `kPrintDispatch`, первом
`WM_TIMER` и teardown. Debug, `test_print_win32` 16/16, fast 58/58.
Ручной прогон flyout/превью/тумблеров/Print/Cancel/закрытия окна и
вывод по маршалингу — после разрешения автора на запуск exe.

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
   `wait_for(100ms)`; `future` получить **один раз** до цикла (повторный
   `get_future()` бросает `future_error`); на каждой итерации проверять
   `closed`/`cancel`; перед `PostMessage` проверять `msg_wnd != NULL`
   (иначе лог и NULL, без поста в никуда) и результат `PostMessage`
   (при неудаче — лог; weak-capture в задаче не даёт цикла, promise
   разрешится при drain в teardown); по таймауту — NULL с логом
   `print: relayout wait timed out`.
2. Вынести чтение `PageDims` из options в общий хелпер (сейчас код
   `Paginate` `713-728`); использовать в `Paginate` и `MakeDocument`.
   В `MakeDocument` для `GetPageDescription` использовать
   `JOB_PAGE_APPLICATION_DEFINED`, как в `Paginate` (`720-721`), не
   номер документной страницы. После чтения собрать `quant_key` и
   сравнить с `entry->key` (плюс `version == snapshot_version`); при
   расхождении вызвать `ensure_layout(ctx, dims)`. В flyout-пути
   недоступные options/`GetPageDescription` — `E_FAIL`/`E_ABORT`, **не**
   работа со старым `entry`: иначе печатается старая бумага (A10).
3. `style` снимать один раз на входе в `MakeDocument`; после
   `ensure_layout` перечитывать только `entry` и использовать новый
   `entry` для `page_count`, `dims` и цикла страниц. При NULL —
   `E_FAIL` (или `E_ABORT`, если `closed/cancel`). Тумблер во время
   relayout не должен менять стиль уже начатого job (design §5.2).
4. `build_and_publish` из очереди после таймаута не должен публиковать
   layout для закрытого контекста: после создания layout и перед
   `atomic_store` повторно проверить `closed/cancel` под
   `layout_mutex`; при закрытом контексте — уничтожить entry.
5. Снапшот-источник: все relayout'ы строятся из `ctx->snapshot`
   (замороженный клон шага 10), а не из `src_doc`; в ключ/entry входит
   `content_version`. Если версия не совпала со `snapshot_version`,
   `ensure_layout` возвращает NULL.

### 7.3. Приёмка

- Большой документ, смена бумаги → сразу Print: геометрия совпадает,
  первый `Paginate` не падает по 1,5-с таймауту.
- В логе нормального большого файла нет `relayout wait timed out`.
- Повторная печать после смены бумаги использует новый layout, но
  содержимое — замороженный снапшот сеанса, не правки после старта.

**Статус — СДЕЛАНО 2026-12-02.** `ensure_layout` — 30-с цикл по 100 мс,
hoisted future, проверки `closed`/`cancel`/`msg_wnd` и результата
`PostMessage`; `build_and_publish` не публикует layout закрытого
контекста. `dims_from_options` вынесен и использует
`JOB_PAGE_APPLICATION_DEFINED`; `Paginate` и `MakeDocument` берут
геометрию из options; при расхождении ключа `MakeDocument` делает
relayout, перечитывает только `entry`, `style` остаётся снятым один
раз. Debug, `test_print_win32` 16/16, fast 58/58. Ручная приёмка
«большой документ + смена бумаги → сразу Print» — за автором.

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
- `n == 0` от `brd_lex_line_view` — **нормальный** результат для
  plain-текста, пустой и whitespace-строки: `emit()` в
  `brd_lex_scan_b.h:57-68` выдаёт спаны только для не-plain участков,
  а `brd_lex_line_view` не различает «нет спанов» и OOM
  (`brd_lex_b.c:306,316,419`). Поэтому retry/`ERROR` на `n == 0` из
  первого варианта плана отменён: он пометил бы почти каждую
  обычную страницу ошибкой и снял бы всю подсветку.
  Принят вариант C: вернуть из `win_print_page_spans` не `bool`, а
  `BrdPrintSpansResult` (`BRD_PRINT_SPANS_OK`,
  `BRD_PRINT_SPANS_NO_LEXER`, `BRD_PRINT_SPANS_ERROR`):
  - `OK` — страница валидна; `spans` может быть `NULL`/0 (plain,
    пустая страница) — это не ошибка.
  - `NO_LEXER` — `!doc->lex`/нет table (язык не подключён или документ
    выше лимита): `spans = NULL`, plain, без ERROR-лога.
  - `ERROR` — реально наблюдаемый сбой: `push_span` OOM, `l == NULL`,
    `page == 0`/out-of-range. ERROR-лог с page/row, `spans = NULL`,
    страница печатается plain. Текст не теряется (спаны — только
    подсветка), падение задания из-за косметики отвергнуто.
  - `n == 0` остаётся `OK`; повторного вызова нет.
- Вызовы (`MakeDocument:665-669`, `MakePage:794-798`, direct
  `1523-1527`) переключаются с `if (!...)` на разбор результата;
  `ERROR` не меняет ход печати, только лог. Тесты
  `test_print_win32.c:734,771-782,805,828` обновляются под enum;
  добавляется регрессия: plain-строка/табы/escape'ы дают `OK` и
  `n == 0` не считается ошибкой, пустая/whitespace-строка — `OK`,
  NULL out-параметры не падают.

### 8.2. Direct I/O

- `win_print_direct` (`1557-1577`): проверять не только
  `fwrite`/`fclose`, но и `output->Seek`/`output->Read` (HRESULT и
  короткие чтения); при любой ошибке `ok = false` и не писать `--out`.
  Запись — через штатный `win_file_write_atomic` (fs policy запрещает
  прямой `_wremove`/`fwrite` в platform-модулях; атомарная замена
  удаляет временный файл сама и не оставляет частичный `--out`).
- Разные сообщения: layout не создан (OOM/ошибка) → отдельный тост/лог
  «Print layout failed»; пустой документ → «Nothing to print» (сейчас
  оба пути дают «Nothing to print», `win_print.cpp:1325-1327`,
  `1482-1484`).

### 8.3. Preview и мелочи

- `brd_print_machine_draw_preview` (`win_d2d_print.cpp:908-953`):
  `dc->Clear(white)` перед `DrawImage` (битмап premultiplied, без
  очистки поля неопределены). `Flush` не добавляем, пока preview не
  рвётся: `dc` локален для draw_preview, и `Flush` нужно вызывать до
  release/return, а не в `DrawPage`. Белая заливка страницы в painter
  (`paint_page`) остаётся обязательной для preview/replay; если её
  убирать из печати — отдельное решение с белым `Clear` в
  preview/replay и правкой тестов.
- `FakeXpsTarget::factory_` — **реальный** uninitialized-member:
  user-provided конструктор (`win_d2d_print.cpp:1047-1056`),
  `new (nothrow) FakeXpsTarget(...)` value-init не применяет,
  `CoCreateInstance` при ошибке не гарантирует NULL; деструктор и
  `GetXpsOMFactory` могут разыменовать мусор. Инициализировать
  `factory_ = nullptr` в списке инициализации.
- Явные `= nullptr` полям `BrdPrintMachine` (fac/d3d/dev/dw/wic/fmt/
  pkg/ctl) — гигиена; `new (std::nothrow) BrdPrintMachine()` уже
  value-initialized (`win_d2d_print.cpp:118`), это не живой баг.
- `option_handler`: слить две одинаковые ветки `kToggleMono`/
  `kToggleNums`; включить `<mutex>` явно в `win_print.cpp`.
- Проверить `fwrite`/`fclose` и удаление частичного файла тестом CLI
  (`test_cli_win32`) на путь с недоступным каталогом/ошибкой записи,
  если удастся без принтера; иначе — ручная приёмка.

### 8.4. Документация

- Аудит: A26 «spans guard/enum», A28 «direct I/O, preview, мелочи» —
  статусы после реализации.
- `PLAN.md` M8.5: статус шага.

**Статус — СДЕЛАНО 2026-12-02.** `win_print_page_spans` возвращает
`BrdPrintSpansResult` (`OK`/`NO_LEXER`/`ERROR`); out-параметры
проверяются до записи, `end <= start` отбрасывается, `n == 0` — `OK`,
`NO_LEXER` — только отсутствие лексера, `ERROR` — невалидные аргументы/
страница/OOM. Call sites разбирают результат и логируют `ERROR`, но
печатают plain. Direct проверяет `Seek`/`Read` и пишет `--out` через
`win_file_write_atomic`; layout-ошибка и пустой документ различаются.
`draw_preview` делает белый `Clear`; `FakeXpsTarget::factory_`
инициализирован; `BrdPrintMachine` — explicit nullptr; ветки
`option_handler` слиты, `<mutex>` включён. Тесты `test_print_win32`
обновлены (OK/NO_LEXER/ERROR, plain/tabs, NULL out-параметры). Debug,
`test_print_win32` 16/16, fast 58/58.

## 9. Шаг 15b — `LoadLibraryEx` для system DLL

- Добавить общий хелпер `win_load_system_dll(const wchar_t *name)`:
  `GetSystemDirectoryW` → полный путь → `LoadLibraryExW(path, NULL, 0)`
  (работает на Win7 без KB2533623; bare-имя не использовать).
  Разместить как `static inline` в новом
  `src/platform/win32/win_dll.h`, чтобы не плодить дубликаты символов
  в object-библиотеках; альтернатива — отдельная static-библиотека,
  если inline не нравится. Проверять возврат `GetSystemDirectoryW`
  на усечение (буфер `MAX_PATH`); при нехватке — NULL и лог.
- Три call site: `combase` (`win_print.cpp:1222`), `prntvpt`
  (`win_d2d_print.cpp:679`), `dbghelp` (`win_log.c:167`). В
  `win_log.c` include/вызов helper'а держать под тем же `_DEBUG`, где
  нужен dbghelp, иначе Release `/W4 /WX` может дать C4505 на
  неиспользуемую static-функцию.
- `third_party/darkmodelib/src/ModuleHelper.h` уже использует SYSTEM32
  без фолбэка — чужой код, отметить, не патчить без необходимости.
- Импорт-аудит exe после изменений: `dumpbin //imports` — WinRT/
  combase по-прежнему не в статических импортах; helper добавляет
  только `GetSystemDirectoryW` в KERNEL32, новых DLL не ожидается
  (`LoadLibraryExW` и `WINSPOOL.DRV` уже в импортах).

**Выход:** все три загрузки идут по полному system32-пути; import
audit чистый; Release-сборка без C4505.

**Статус — СДЕЛАНО 2026-12-02.** Добавлен header-only
`src/platform/win32/win_dll.h` (`win_load_system_dll`:
`GetSystemDirectoryW` → полный путь → `LoadLibraryExW(path, NULL, 0)`,
проверка усечения `MAX_PATH`). Переведены combase (`win_print.cpp`),
prntvpt (`win_d2d_print.cpp`), dbghelp (`win_log.c`, include под
`_DEBUG`). Импорт-аудит `bred4.exe`: combase/runtimeobject/
api-ms-win-core-winrt/documenttarget отсутствуют, `WINSPOOL.DRV` на
месте, добавлен только `GetSystemDirectoryW`; `LoadLibraryExW` уже был.
Debug, `test_print_win32` 16/16, fast 58/58.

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
   страница не падает. `n == 0` — норма, не ошибка. Детали — §8.1.
5. **Белая заливка.** Убирать из печати только вместе с белым
   `Clear` в preview/replay; иначе поля предпросмотра/тестов станут
   неопределёнными.
6. **Заморозка снапшота — обязательна.** Без неё relayout читает живой
   `src_doc`, и шаг 14 печатает правки после старта job. Реализуется в
   шаге 10 (`ctx->snapshot` + `content_version` в ключе).
7. **Гонка 1 Гц.** Правка в окне <1 с между тиком и `MakeDocument`
   может не дать тоста/отмены; снапшот консистентен, окно принято и
   задокументировано.
8. **Direct: `page_failed` сильнее `Close`.** Успешный Close после
   позднего Cancel не должен делать частичный `--out` успешным.
9. **Тесты P1.** Для frontend-состояния (`job_started`, teardown,
   watchdog) и `job_pages`/`page_failed` нужны тестовые швы; A15 —
   бэклог, но шаг 11/12 без тестов слаб.
10. **A14/A15** остаются: preview+ranges — приёмка автором;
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
`plan_print_fix_*`), строку аудита, `PLAN.md` M8.5 и
`memo/facts-windows.md`; запись в `memo/log-windows.md` — по ритму
проекта. Коммит/пуш — автоматически после логической правки.

Соответствие ID аудита:

- A21 — снапшот-политика, заморозка снапшота и mismatch-блок (шаг 10);
- A22 — усечённое задание и пустой диапазон (шаг 11);
- A23 — жизненный цикл сеанса и watchdog (шаг 12);
- A24 — аффинность control-plane (шаг 13);
- A25 — `ensure_layout` и геометрия в `MakeDocument` (шаг 14);
- A26 — spans guard/enum (шаг 15a);
- A27 — `LoadLibraryEx` для system DLL (шаг 15b);
- A28 — direct I/O, preview, мелочи (шаг 15a).

## 14. Итог серии — СДЕЛАНО 2026-12-02

Шаги 10, 11, 12, 13 (логирование), 14, 15a, 15b реализованы. Финальный
`gate.bat`: **59/59 + perf 3/3**; после каждого шага — Debug +
`test.bat fast` 58/58. `test_print_win32` 16/16, включая новые
spans-кейсы (OK/NO_LEXER/ERROR, plain/tabs, NULL out-параметры).
Импорт-аудит exe чист (combase/WinRT/documenttarget отсутствуют,
`WINSPOOL.DRV` на месте, добавлен `GetSystemDirectoryW`).

Ручная GUI-проверка 02.12 (computer use, `bred4.exe`):

1. **Снапшот-политика — ПРОЙДЕНО.** 187-страничный документ,
   Print на Microsoft Print to PDF; во время `MakeDocument`/`Close`
   введён маркер `EDITDURINGJOB`. PDF: 187 страниц A4, маркера нет;
   в логе `document changed during the job; printing the snapshot`,
   `task completion 3` (`Submitted`), тоста нет.
2. **Жизненный цикл — ПРОЙДЕНО.** Закрытие flyout без печати дало
   `task completion 1` (`Canceled`) + teardown; повторный Ctrl+P сразу
   открыл новый flyout.
3. **Tid-проба A24 — ПРОЙДЕНО.** Control-plane
   (`PrintTaskRequested`/`SourceRequested`/`OptionChanged`/`Completed`/
   `ShowUI`/dispatch/timer/teardown) — UI (`is_ui=1`); data
   (`GetPreviewPageCollection`/`Paginate`/`MakePage`/`MakeDocument`) —
   поток пула (`is_ui=0`). Маршалинг не нужен.
4. **Шаг 14 — ПРОЙДЕНО.** 187-страничный документ, снят «Let the app
   change my printing preferences», бумага Legal, Print: preview
   пересчитался на 154 страницы, PDF — 154 страницы, 612×1008 pt
   (Legal), в логе нет `relayout wait timed out`.
5. **Direct `--out` — ПРОЙДЕНО.** `bred4 --print ... --printer
   "Microsoft Print to PDF" --out ...`: exit 0, PDF 4 страницы Letter,
   `out=52025`, `win_file_write_atomic`.
6. Осталось: pre-start тост/отмена (в GUI недостижим из-за модального
   flyout; проверяется только синтетически), системный Cancel во время
   job, 2-мин idle/60-мин backstop (не ждали), чек-лист диапазонов
   `checklist_print_ranges_2026-12-02.md`, Release/Asan — по указанию
   автора.
