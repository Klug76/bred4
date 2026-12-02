# Аудит плана серии: снапшот-политика и остаток внешнего аудита

Дата: 2026-12-02. Предмет: `docs/notes/plan_print_snapshot_series_2026-12-02.md`
(шаги 10–15), основание — handoff
`docs/notes/handoff_print_snapshot_policy_2026-12-02.md` и аудит
`docs/notes/audit_print_win32_2026-12-02.md`. Проверка независимая: план
сверен с кодом `win_print.cpp`, `win_print_spans.{c,h}`,
`win_d2d_print.{h,cpp}`, `win_log.c`, `win_session.c`, CMake и
`test_print_win32.c`.

## Вердикт

План в целом верен по направлению и порядку работ, но в исходной
редакции были три P1-ошибки (spans-классификация, источник relayout,
усечённый direct-выход) и ряд P2-дыр жизненного цикла. После правок
план принят к реализации; ниже — реестр находок и что именно изменено.

## Реестр находок

| № | Приоритет | Находка | Коррекция | Статус |
|---|-----------|---------|-----------|--------|
| PA1 | P1 | `n == 0` от `brd_lex_line_view` — нормальный plain-текст/пустая строка, а не сбой: `emit()` в `brd_lex_scan_b.h:57-68` выдаёт спаны только для не-plain участков; OOM и «нет спанов» неразличимы (`win_print_spans.c:73-83`, `brd_lex_b.c:316,419`) | Убрать retry/ERROR на `n == 0`; считать `n == 0` нормальным. `NO_LEXER` определять по `!doc->lex`, `ERROR` — только по реально наблюдаемым сбоям (`push_span`/невалидные аргументы) | принято в план |
| PA2 | P1 | `build_and_publish` клонирует живой `ctx->src_doc` (`win_print.cpp:468`), поэтому `Paginate`/`ensure_layout` после правки строят layout из нового содержимого; ключ кэша — только геометрия (`200-209,334-344`), без `content_version`. Шаг 14 добавляет relayout внутри `MakeDocument` после `job_started` | Заморозить снапшот на старте: хранить в контексте первый `LayoutEntry` и строить все последующие layout'ы из `brd_print_layout_doc` этого снапшота, а не из `src_doc`; добавить `content_version` в `LayoutEntry`/ключ и проверять его в `ensure_layout`/`MakeDocument` | принято в план |
| PA3 | P1 | В `win_print_direct` Cancel перед Close не гарантирует провал Close: поздний Cancel может проиграть гонку, `Close` вернёт `S_OK`, и частичный поток будет записан в `--out` с успехом (`win_print.cpp:1541-1551,1569-1587`) | Держать `page_failed` независимо от `Close`; при любой ошибке страницы `ok=false`, `--out` не писать, частичный файл удалять, даже если `Close` успешен. То же — в `MakeDocument` (`add_hr` не перезаписывать) | принято в план |
| PA4 | P2 | `task == NULL` — нормальное состояние flyout до нажатия Print, а не мёртвая сессия (`win_print.cpp:949,1283-1286`). Правило «пустой task → teardown/replace» убьёт живой flyout; 2-мин idle тоже может закрыть тихий flyout | Busy-ветку не привязывать к `task`: заменять только явно мёртвую сессию (`closed`/нет `show_action`); живой flyout — busy. 2-мин idle оставить по решению автора, но описать tradeoff (тихий flyout без событий >2 мин закрывается); 60-мин backstop — страховка | принято в план |
| PA5 | P2 | «Любая ошибка после `CreatePrintTask` → teardown» сделает необязательные возможности fatal: `put_IsPreviewEnabled`, `put_MediaSize`, page ranges, `PrintTaskOptionDetails`, `CreateToggleOption` сейчас best-effort (`win_print.cpp:957-1067`) | Fatal только `CreatePrintTask`, `get_Options`, `add_Completed`, `ShowPrintUIForWindowAsync` и ошибки show; details/toggle/media/range — логировать и продолжать | принято в план |
| PA6 | P2 | Очередь `ctx->queue` хранит лямбды с сильным `shared_ptr` на `ctx`; при неудачном `PostMessage`/уничтожении окна контекст держит сам себя. `print_session_teardown` очередь не чистит; `ensure_layout` при неудачном посте не разрешает promise (`win_print.cpp:519-530,542-554,1096-1140`) | В очередь класть `weak_ptr`; `future` вынести из цикла; при teardown обменять/выполнить очередь с `closed=true`, чтобы разрешить promise; при `PostMessage` failure логировать (weak-capture уже снимает цикл) | принято в план |
| PA7 | P2 | `submitted` — plain `bool`, пишется в task-handler (возможно, не-UI) и читается в UI-teardown (`win_print.cpp:172,1080-1082,1104`) | Сделать `std::atomic<bool>`; `Closed`/`cancel` уже атомарны | принято в план |
| PA8 | P2 | Шаг 14 предлагает при недоступных options молча работать со старым `entry` и перечитывать `style` после relayout — это печать старой бумаги и смена стиля посреди job | В flyout-пути недоступные options/`GetPageDescription` → `E_FAIL`/`E_ABORT`, не старый entry; `style` снимать один раз на входе в `MakeDocument`, после relayout перечитывать только `entry` | принято в план |
| PA9 | P2 | Порядок «ranges до begin» и «page count после relayout» не определён: `job_pages` может собраться по старому count; пустой диапазон/ошибка relayout оставляет task без teardown (2-мин idle не сработает, только 60-мин backstop) | Зафиксировать порядок: options → dims → `ensure_layout` → entry → page_count → ranges/`job_pages` → empty check → `job_started` → begin. На fatal-ошибках `MakeDocument` — `teardown_async` (после появления хелпера в шаге 12) | принято в план |
| PA10 | P2 | Локальный `canceled` не видит cancel, выставленный teardown во время `paint/AddPage`: будет повторный Cancel | Проверять `!canceled && !ctx->cancel`; лог причины один раз | принято в план |
| PA11 | P2 | `job_started` по handoff ставится до проверки target/layout/style и остаётся true при провале `MakeDocument`; правка в окне между последним тиком и входом в `MakeDocument` не отменяет job (1 Гц гонка) | Ставить `job_started` после валидации target/entry/style, relayout и `job_pages`, непосредственно перед `job_begin`; на pre-begin ошибках не выставлять/сбрасывать. Гонку 1 Гц задокументировать: снапшот всё равно консистентен, но тост/отмена могут не сработать в окне <1 с | принято в план |
| PA12 | P2 | `Callback.Get()`/`put_Completed` результаты игнорируются; при их провале show-handler не придёт и сессия висит до backstop. Указания «s_sess сразу после add_PrintTaskRequested» и «не присваивать s_sess после put_Completed» противоречат друг другу | Проверять `Callback.Get()`, `put_Completed`, `show_action`; при провале — teardown. Порядок: `s_sess` после `add_PrintTaskRequested`; после `put_Completed` проверить `closed`/`msg_wnd` и не вызывать `SetTimer` на уничтоженном окне | принято в план |
| PA13 | P2 | `ensure_layout`: `PostMessage(NULL)` — пост в очередь потока пула; проверки `msg_wnd` мало (пост может не пройти); `get_future()` в цикле бросит `future_error`; публикация может пройти после teardown | Проверять `msg_wnd` и результат `PostMessage`; `future` один раз; после `build_and_publish` перепроверить `closed/cancel` перед публикацией; очередь чистить в teardown | принято в план |
| PA14 | P3 | Не указан номер страницы для `GetPageDescription` в `MakeDocument` | Использовать `JOB_PAGE_APPLICATION_DEFINED`, как в `Paginate` (`win_print.cpp:720-721`) | принято в план |
| PA15 | P3 | Контракт enum не описывает `l == NULL`, `page == 0`, out-of-range; тесты ждут `false`; не указаны обновления тестов | `NO_LEXER` — только `!doc->lex`/нет table; `ERROR` — NULL layout, page 0/out-of-range, OOM `push_span`; `n == 0` — `OK`. Обновить комментарий заголовка и `test_print_win32.c:771-828` | принято в план |
| PA16 | P3 | Direct I/O: кроме `fwrite/fclose` игнорируются `Seek`/`Read` HRESULT и короткие чтения; `_wremove` может удалить существовавший файл | Проверять `Seek`/`Read`/`got`, при ошибке `ok=false`; удаление частичного файла — только после нашей записи, поведение «перезаписать out_path» задокументировать | принято в план |
| PA17 | P2/P3 | Реальный uninitialized-member — `FakeXpsTarget::factory_` (`win_d2d_print.cpp:1047-1056,1125`): user-provided ctor, `CoCreateInstance` при ошибке не даёт NULL. `BrdPrintMachine` создаётся `new T()` и value-initialized (`:118`), это гигиена, не баг | `factory_ = nullptr` в списке инициализации; `BrdPrintMachine` — explicit nullptr как гигиена, без статуса «исправлен баг» | принято в план |
| PA18 | P3 | Step 15b: `static inline` ок, но в Release `win_log.c` может дать C4505 при неиспользуемой функции; `GetSystemDirectoryW` может усечь; путь `third_party/darkmodelib/ModuleHelper.h` неверен | Include/вызов helper'а в `win_log.c` под тем же `_DEBUG`, где он нужен; проверять размер буфера; путь — `third_party/darkmodelib/src/ModuleHelper.h`; импорт-аудит: новых DLL не ожидается | принято в план |
| PA19 | P3 | Список control-plane не включает `GetPreviewPageCollection` и очередь/таймер; лог каждого `MakePage` (6-15 мс) зальёт лог | Добавить `GetPreviewPageCollection`, `kPrintDispatch`, `WM_TIMER`; `MakePage` логировать один раз/rate-limit на DEBUG | принято в план |
| PA20 | P3 | Не отражены правки `win_print.h` (style_changed на mismatch), `design §4/§7`, `ARCHITECTURE §13` (ключ `(content_version, geom)`), чек-лист диапазонов (сценарий 5), A27 не назначен | Внести в план и выполнить при шагах; A27 — LoadLibrary | принято в план |
| PA21 | P3 | Формулировка «тик никогда не отменяет» верна только после `OptionChanged`; обычная правка без тумблера ловится тиком | Уточнить в плане/аудите: P1-баг — путь «правка + OptionChanged», после которого `mismatch` навсегда глушит тик | принято в план |

## Подтверждено

- Ссылки шага 10 на код и текущее поведение верны; удаление mismatch-блока
  из `option_handler` — правильное.
- Шаг 11: `begin` до чтения диапазонов, `break` без Cancel, `else Close`
  в direct, литерал `0x8007003F` — подтверждены; `ERROR_PRINT_CANCELLED`
  есть в SDK, `HRESULT_FROM_WIN32` даёт тот же код.
- Шаг 12: task handler после `get_Options`, show-handler только логирует,
  busy-ветка без состояния, `DestroyWindow` без revoke, 15-мин watchdog —
  подтверждены.
- Шаг 13: пять перечисленных control-plane handler'ов существуют; решение
  не проектировать маршалинг до логов — верное.
- Шаг 14: `PostMessage(NULL)` — пост в очередь потока пула; `options` в
  `MakeDocument` доступны; `quant_key` достаточен для геометрии.
- Шаг 15a: out-параметры пишутся до проверки, `end - start` без guard,
  `n == 0` пропускается, три call site, `fwrite/fclose` игнорируются,
  `draw_preview` без `Clear`, `FakeXpsTarget::factory_` не инициализирован.
- Шаг 15b: три call site, Win7-совместимость полного пути, отсутствие
  новых DLL в импортах.

## Что добавлено в план после аудита

1. Замороженный снапшот (`PrintJobContext::snapshot` + `content_version`
   в `LayoutEntry`/ключе) — обязательное условие шагов 10/14.
2. `job_started` ставится непосредственно перед `job_begin`, а не на
   входе; pre-begin ошибки не оставляют его true.
3. Порядок `MakeDocument`: options/dims → relayout → page_count → ranges →
   empty check → `job_started` → begin.
4. `page_failed` в direct/MakeDocument сильнее `Close`: успешный Close не
   делает частичное задание успешным.
5. Busy-ветка и watchdog не используют `task == NULL` как «мёртвая
   сессия»; 2-мин idle остаётся решением автора с описанным tradeoff.
6. Очередь: weak-capture, hoisted future, drain в teardown, проверка
   `PostMessage`.
7. `submitted` — atomic.
8. Spans variant C без retry/ERROR на `n == 0`; enum-контракт и тесты.
9. Документация: `win_print.h`, design §4/§7, ARCHITECTURE §13,
   чек-лист диапазонов, A27.

## Решение

План принят с правками. Реализация — в порядке 10 → 11 → 12 → 13 → 14 →
15a → 15b, с `build.bat Debug` + `test.bat fast` после каждого шага и
`gate.bat` в конце. Ручная GUI-проба шага 13 и приёмка — только с
разрешения автора.
