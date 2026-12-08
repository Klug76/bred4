# Аудит системы печати — 2026-12-08

Аудит по коду `main` (08.12), включая только что добавленные бюджеты
derived-кэшей. Проверены ядро печати, оба Windows-бэкенда (GDI и WinRT),
macOS-путь, снапшот-формат, контракт потоков из
`docs/notes/design_print_threading_2026-12-01.md` и общая память/globals,
к которым прикасается печатный поток. Пункт §6 аудита аллокаций
(«печать без 2×») — часть этого документа. Использованы также
`print_probe_a_2026-12-01.md`, `print_probe_b_2026-12-01.md`,
`print_probe_mac_2026-12-03.md` и факты `memo/facts-windows.md`
(«Print probe …»).

## 0. Вердикт

Архитектура в целом правильная: печать читает **замороженный клон**,
исходный `BrdDoc` после создания снапшота не трогается; WinRT-контекст
живёт на `shared_ptr` и переживает поздние колбэки; D2D-машина
сериализует свои вызовы мьютексом; GDI-воркер join'ится до
освобождения объектов; mac-путь целиком на main-потоке. Блокеров
дизайна нет.

Найдено четыре класса проблем:

1. **Гонки на общем `BrdPrintLayout` и на `shared_ptr`** (HIGH):
   GDI-превью и печатный воркер читают/пишут один layout без
   сериализации, а `brd_print_page_spans` мутирует лексический кэш
   клона (`realloc`) — возможен use-after-free; WinRT-teardown
   сбрасывает `ctx->current` неатомарно при `atomic_load` у читателей
   (рваный `shared_ptr` → UAF/double-free, F18). Плюс формальные гонки:
   relayout-снапшот vs pool-рисование (F6), preview-COM без лока (F21),
   control-plane ComPtr'ы без синхронизации (F19).
2. **Жизненный цикл и shutdown** (HIGH/MEDIUM): закрытие print-окна во
   время `PrintDlgExW` освобождает `PrintSession`, в которую функция
   продолжает писать; отмена job'а навсегда оставляет GDI-сессию мёртвой;
   teardown может блокировать UI на драйвере. WinRT: вторая задача
   ломает открытый job, поздний `Completed` гасит живую сессию (F22),
   а выход процесса не ждёт `Close` (F23); исключения из COM-колбэков
   ведут к terminate (F24).
3. **Память и отзывчивость** (MEDIUM): пик подготовки печати ≈ 2× текста
   сверх клона (blob + копия), кэш геометрий держит 3–4 клона документа,
   а измерение раскладки идёт на UI-потоке без возможности отмены.
4. **Регрессия от byte-budget wrap** (MEDIUM): на узкой печатной
   геометрии скан упирается в 64 МиБ, часть строк остаётся estimate, и
   пагинация молча считается неверно (страницы теряются).

## 1. Модель потоков «как есть»

| Путь | Кто создаёт layout | Кто вызывает use-функции | Синхронизация |
|---|---|---|---|
| WinRT (`win_print.cpp`) | UI/STA (`win_print_winrt_show` → `build_and_publish`) | thread pool: `Paginate`, `MakePage`, `MakeDocument` (разные tid, могут идти параллельно) | `ctx->work_mutex` вокруг `brd_print_page_spans` + paint; `ctx->layout_mutex` вокруг кэша/current; D2D-машина — свой `m->lock`; стиль — `atomic<shared_ptr>` |
| GDI (`win_print_gdi*`) | UI (открытие диалога и relayout в `PrintDlgEx`) | UI (превью) **и** один `CreateThread` воркер (печать) | только `job_active`/`cancel` (Interlocked); объекты печати общие |
| macOS (`print/*.swift`) | main (`printDocument`, `PrintView.sync`) | main (`NSPrintOperation`, `canSpawnSeparateThread = false`) | не нужна; но привязка к main нигде не проверяется, а лист window-modal (Find-панель может править документ) |

Контракт `brd_print.h` («use-функции вызывает один поток за раз,
платформа сериализует») WinRT соблюдает, GDI — нет (§2, F1).
`brd_print_layout_create` требует потока-владельца документа; все три
платформы вызывают его на UI/main — соблюдено.

## 2. Находки

### F1. HIGH. GDI: превью и печатный воркер делят один layout без блокировки

`paint_preview` (`win_print_gdi_window.c:95-151`) не проверяет
`job_active` и вызывает `win_print_gdi_paint_page(... s->layout ...)` на
UI-потоке, пока `job_thread` (`:214-240`) печатает страницы **того же**
`a->layout` (передан из `start_job`, `:407`). `WM_PAINT`
(`preview_proc`, `:161`) приходит при перекрытии окна, смене темы
(`WM_SETTINGCHANGE` делает `InvalidateRect(dlg, NULL, TRUE)`, `:524`) и
т.п.; диалог на время печати не скрывается (кнопка IDOK становится
Cancel, `:65`).

Что портится одновременно: `brd_print_page_spans` →
`brd_lex_scan_to`/`brd_lex_line_view` пишут состояние tier-A в строки
клона и `realloc`'ят внутренний буфер спанов (`BrdLexSpans.spans`,
`brd_lex_a.c:698`, `brd_lex_b.c:305-316`), из которого другая сторона в
этот момент читает; `brd_print_row_at` → `brd_grid_line_cells` →
`brd_cells_publish` (`brd_doc.c:580-594`) пишут `line->cells/flags` и
`doc->max_cells`; на layout'ах с незавершённым сканом (F3) row-lookup
ещё и лениво измеряет строку и мутирует общий `BrdWrap`
(`brd_wrap.c:766-796`, `w->scratch`). Два потока на одном `BrdDoc` —
вне любого контракта ядра.

Сценарий: нажать «Print» и во время печати 100-страничного документа
перекрыть окно или сменить тему → use-after-free в кэше спанов (падение
или мусорные цвета). Существующий тест `test_print_win32`
(`glyph_renderer_threads_isolated`) гоняет **разные** layout'ы и эту
гонку не ловит.

Лечение: в `paint_preview` при `s->job_active` либо не рисовать текст
(только лист/«printing…»), либо брать `CRITICAL_SECTION` и
сериализовать `win_print_gdi_paint_page` с воркером; дополнительно —
guard в `preview_proc`. Оценка S.

### F2. MEDIUM. Подготовка печати блокирует UI без отмены и без видимого прогресса

`brd_print_layout_create` делает снапшот и **полное измерение** на
вызывающем потоке (`brd_print.c:57-175`). Замер на 1M строк — 0.8–2.8 с
CPU (наш замер 08.12), на 256 МБ minified-документе — секунды; всё это
внутри обработчика меню (WinRT/GDI) или перед показом панели (mac).
`BrdPrintHooks.cancelled` существует, но **все production-вызовы
передают NULL**: `win_print_gdi.c:77`, `win_print.cpp:506`,
`PrintJob.swift:64` (mac вообще без hooks). Прогресс Win — тост
«Preparing the layout…» после 300 мс; он действительно виден
(`toast_push` делает `UpdateWindow`, `win_toast.c:245`), но окно печати
и приложение до конца измерения не отвечают, и отменить подготовку
нельзя; на mac прогресса нет вообще. Дизайн
(`design_print_threading` §6.1) обещал токен отмены.

На mac хуже по месту вызова: `PrintView.sync()` дёргает `job.update`
из `draw`/`knowsPageRange`/`rectForPage` (`PrintView.swift:32,46,52,61`),
т.е. клон + полное измерение могут случиться **внутри render-колбэка**
при смене бумаги; второй `update` для `operation.printInfo`
(`PrintController.swift:66`) вообще игнорирует результат.

Разделение: снапшот обязан быть на UI (читает `BrdDoc`), но **измерение
wrap'а можно унести на воркер** — клон приватный. Предлагаемое API:
`brd_print_layout_create_snapshot()` (UI, O(T), копия) +
`brd_print_layout_measure(layout, hooks)` (любой поток, прогресс/отмена).
Это же снимает F4 для relayout (переизмерение без повторного клона).
Оценка M.

### F3. MEDIUM. Byte-budget wrap молча ломает пагинацию

После введения `BRD_WRAP_BYTES_MAX` (64 МиБ) `brd_wrap_scan_step` при
исчерпании бюджета ставит latch и докладывает `done`
(`brd_wrap.c:1497-1505`, `:1528-1535`). `brd_print_layout_create`
крутит скан до `done` и **не проверяет, что все строки exact**
(`brd_print.c:117-134`): `rows = brd_wrap_total_rows()` считает
неизмеренные строки как 1, `pages` и `brd_print_row_at` строятся на
этих суммах — часть документа не попадёт на бумагу, номера страниц
неверны. Печать — единственный потребитель wrap'а, которому estimates
противопоказаны.

Достижимо: колонки печати = `img_w / cell_w`; при крупном шрифте
(шрифт редактора переносится в печать) и длинных строках (minified)
бюджет в 64 МиБ на 256-МБ документе упирается. Пример: Letter, ~21
колонка, minified → ~97 МБ точек > 64 МиБ.

Лечение: `brd_wrap_scan_blocked()` (или счётчик exact-строк) и отказ
`brd_print_layout_create` с логом, когда layout не полностью exact;
альтернатива — отдельный budget для печати (например, «столько же,
сколько клон»). Молча печатать неполный документ нельзя. Оценка S.

### F4. MEDIUM. Кэш геометрий держит 3–4 полных клона документа

- WinRT: `ctx->snapshot` — замороженный layout (клон №1); каждый
  relayout строит **новый layout из клона снапшота**
  (`win_print.cpp:505-535`, `src = brd_print_layout_doc(ctx->snapshot->layout)`),
  LRU кэширует до 3 записей (`:524-533`). После 3+ смен геометрии
  снапшот вытесняется из LRU, но жив в `ctx->snapshot` — итого до 4
  клонов; на 256 МБ документе это ~1.2 ГБ committed.
- mac: ровно та же схема — `base` + до 2 `extras`, каждый relayout из
  `brd_print_layout_doc(base)` (`PrintJob.swift:39-75`), т.е. до 3
  клонов.
- Каждый новый layout — ещё и полный снапшот клона (blob + копия, F5):
  пик при смене бумаги ≈ 1.8 ГБ для 256-МБ документа (WinRT).

Клон контента один и тот же; менять надо только `BrdWrap`. Предложение:
layout получает **общий immutable-клон** (refcount) и свой wrap per
geometry; кэш хранит wrap'ы, а не клоны. Это убирает и повторный
снапшот при relayout (время), и множитель памяти. Оценка M.

### F5. MEDIUM. 2× текст: blob + копия тела (пункт §6 аудита аллокаций)

Путь печати: `brd_doc_snapshot` malloc'ит `32 + 8·lines + body`
(`brd_snapshot.c:53-124`), затем `brd_doc_from_snapshot` malloc'ит тело
ещё раз и копирует (`:134-230`), причём проходит
`brd_sesc_audit` по всему телу. Пик подготовки = текст (источник) +
blob (T + 8 Б/строка) + тело клона (T) + массив строк клона.

Цифры для 256 МБ / 1M строк: blob ≈ 264 МБ, тело клона ≈ 256 МБ,
итого транзиентно +564 МБ сверх источника (~300 МБ), после создания
остаётся клон ~300 МБ. Фикс — прямой клон: собрать `BrdFile`
(индекс + тело) из живого документа без промежуточного blob и без
audit'а (источник доверенный, внутренние байты). Практически это
`brd_file_from_mem` по склеенным строкам (он сам строит индекс по EOL)
плюс копирование `encoding/bom_len/is_binary/odd_tail/escape_count` из
источника; транзиентно остаётся только сам клон (300 МБ): экономия
~264 МБ и один O(T)-проход. Оценка S.
Blob-формат остаётся для recovery/session (внешний ввод, там валидация
нужна).

### F6. MEDIUM (формально). Relayout читает клон снапшота параллельно с рисованием

`build_and_publish` на UI делает `brd_doc_snapshot` **с клона**
(`src = brd_print_layout_doc(ctx->snapshot->layout)`), пока pool-поток
может выполнять `MakePage` по тому же клону под `work_mutex`
(`win_print.cpp:780`, `:912`). Воркер пишет `line->cells/flags` и
lex-состояние, снапшот читает `line->flags` (`doc_line_len_fast`) и
`text_len`. Поля не пересекаются по смыслу, но формально это гонка на
`BrdLine.flags` (RMW `&= ~CELLS_STALE`), плюс в Debug `brd_doc_verify`
внутри снапшота читает `cells` во время их публикации. Сейчас
практически безвредно, но контракт «клон immutable» нарушен.
Рекомендация: брать `work_mutex` в `build_and_publish` на время
снапшота клона, либо (после F4) строить relayout из общего клона без
снапшота. Оценка S.

### F7. LOW. `g_walk`-счётчики wrap/grid не атомарны и теперь реально межпоточные

`static BrdWrapWalkStats g_walk` (`brd_wrap.c:24`) и
`BrdGridWalkStats g_walk` (`brd_grid.c:19`) инкрементируются обычными
`++/+=`. Печатный воркер дёргает `brd_grid_line_cells` (через
`brd_print_row_at` → `brd_wrap_visual_to_row` для однорядных строк),
пока UI-поток считает свои правки. Это тот самый остаток B3b из фактов
(«атомарность debug-счётчиков … после B3/TSan»); печать делает его
конкретным. Фикс — atomics или отдельные counters на layout; до этого
не запускать TSan-гейт по печати (будет красным). Оценка S.

### F8. LOW. OOM-хук вызывается из печатного потока

`brd_oom_report` держит ring под spinlock, но `g_hook` — обычный
указатель, читается вне блокировки (`brd_oom.c:47-78`), а сам хук
зовётся из того потока, где случился OOM, т.е. из pool-потока печати
(например, malloc в `brd_print_page_spans`). Сегодня оба хука
терпимы к чужим потокам: `app_oom_report` → `win_log` (под своим
спинлоком), mac `defaultOom` → os_log/stderr. Но контракт не записан;
тестовый `MacLog.oomSink`/`test_hook` не обязан быть потокобезопасным.
Рекомендация: задокументировать «hook вызывается на любом потоке,
только логирование», `g_hook` сделать atomic. Оценка S.

### F9. MEDIUM. GDI: после отмены job'а сессия остаётся мёртвой

Флаг `cancel` только выставляется (`win_print_gdi_window.c:424,441,491,730`)
и нигде не сбрасывается; `start_job` (`:278-304`) его не очищает.
`update_ui` не включает IDOK обратно — единственные `EnableWindow(IDOK)`
стоят в `:442` и `:492` и оба выключают кнопку. После CANCELED
`job_finished` оставляет окно (`:270-275`), `update_ui` возвращает текст
«Print…», но кнопка серая, а `cancel` остаётся 1; если бы кнопка
включилась, `print_command` на `s->closing || s->cancel` (`:356`) просто
уничтожил бы окно. Нормальный путь «Cancel» тупиковый (только Close).

Лечение: сбрасывать `cancel` перед `CreateThread`, включать IDOK в
`update_ui` при `!busy`, явно решить, закрывает ли CANCELED окно или
сбрасывает сессию. (Сам по себе `volatile LONG` против
`InterlockedExchange` здесь достаточен — переделывать доступ не нужно.)
Оценка S.

### F10. INFO. Контракт «клон const после создания» — логический, не физический

`brd_print_page_spans`/`brd_print_row_at` **пишут** в клон (lex tier-A
состояние, кэш спанов, `cells`, `max_cells`). Это memoization; она
корректна только при сериализации вызовов, что и записано в шапке
`brd_print.h:26-31`. Стоит переформулировать: «клон принадлежит
layout'у; use-функции мемоизируют и требуют один поток за раз», иначе
код читается как допускающий параллельные вызовы. В GDI это уже
привело к F1.

### F11. MEDIUM (латентный HIGH). mac: привязка печати к main-потоку нигде не проверяется

`PrintController`, `PrintJob`, `PrintView` — обычные классы без
`@MainActor` и без блокировок (`PrintController.swift:7`,
`PrintJob.swift:9`, `PrintView.swift:8`); мутабельное состояние
(`sourceDoc/base/extras/current/style/geometry`) правится из draw- и
accessory-колбэков. Сегодня безопасность держится **только** на
`operation.canSpawnSeparateThread = false` (`PrintController.swift:68`).
Если флаг снимут (или AppKit начнёт рисовать off-main), `draw` на
потоке P пойдёт одновременно с `apply(style:)` и `printOperationDidRun`:
`PrintJob.update` уничтожает старый extra и лишь потом меняет
`current` (`PrintJob.swift:73-79`) — рисующий поток может взять
освобождённый layout; `NSView` тоже не потокобезопасен.
Лечение: `@MainActor` на три класса и/или `precondition(
Thread.isMainThread)` в `update`/`destroy`/`sync`/`apply`; явный
assert на `canSpawnSeparateThread == false`. Оценка S.

### F12. MEDIUM. mac: teardown зависит только от `printOperationDidRun`, `abort()` — no-op

`abort()` (`PrintController.swift:96-99`) лишь логирует, хотя шапка
обещает «marks the session replaced»; ресурсы освобождает только
`didRun` (`:101-107`). Call-site'ы `abort()` — `applicationShouldTerminate`,
`install`, `closeSession` (`AppController.swift:222,1555,1624`). Если
AppKit завершит лист без делегата (программное закрытие, исключение в
draw-колбэке, регрессия ОС), `active` навсегда останется занятым:
Print/Page Setup отключатся до конца процесса, а base+extras (полные
клоны с приватными FloPool) утекут. Это defense-in-depth, а не
доказанная утечка; тем не менее нужен запасной владелец (deinit/owner
объект) или teardown в `applicationWillTerminate`, и честный текст
`abort()`. Оценка S.

### F13. LOW (mac). Мелочи

- Ключ кэша округляется до целых единиц (`PrintJob.swift:45`), а
  пагинация считается по неокруглённым double (`brd_print_geom_fit`);
  кэш может вернуть layout с `rows_per_page/columns` на единицу
  отличными от запрошенных — косметика, но инвариант «layout
  соответствует нарисованной геометрии» не проверяется. Ключевать по
  `BrdPrintGeom`.
- `destroy()` не обнуляет `geometry` (`PrintJob.swift:86-95`).
- Второй `update` для `operation.printInfo` игнорирует результат
  (`PrintController.swift:66`) — при отказе layout'а job молча остаётся
  на первой геометрии.
- Диагностика геометрии считает `brdGeom(tabSize: 1)`
  (`PrintGeometry.swift:51-53`), а реальный layout — с `job.tabSize`;
  лог `print: start geometry=…` может расходиться с фактом.
- `brd_print_page_spans` вызывается на каждую перерисовку страницы
  (`PrintPainter.swift:36`) без кэша на `(layout,page)`; для превью это
  повторный лексинг/аллокации (только perf).

### F14. HIGH. GDI: use-after-free `PrintSession`, если окно печати закрыть во время `PrintDlgExW`

`print_command` выставляет `s->in_dialog = true`, зовёт `PrintDlgExW`, и
**первым же действием после возврата** пишет `s->in_dialog = false`
(`win_print_gdi_window.c:332`); проверка живости `if (g_sess != s)` стоит
позже (`:350`). Окно Bred4 Print — отдельный modeless-диалог с
`owner = main` (`:702-704`); `PrintDlgExW` блокирует только owner (main
window, `:320`), а print-окно остаётся активным. `close_request` при
`job_active == 0` (`:436-439`) сразу делает `DestroyWindow` → `WM_DESTROY`
→ `session_teardown` → `free(s)`, `g_sess = NULL`. После возврата из
системного диалога `print_command` пишет в освобождённую память, затем
логирует и только потом проверяет `g_sess`.

Сценарий: открыть системный Print-диалог, закрыть окно Bred4 Print
(крестик), затем нажать Print/Cancel в системном диалоге — запись в
освобождённый `PrintSession` (при переиспользовании блока — произвольная
порча). Лечение: проверять `g_sess == s` до первого разыменования `s`;
на время `PrintDlgExW` либо запрещать закрытие (`s->in_dialog` в
`close_request`), либо явно блокировать print-окно. Оценка S.

### F15. MEDIUM. GDI: неограниченный join в teardown может подвесить UI

`session_teardown` (`:420-432`), вызываемый из `WM_DESTROY`
(`:518-520`), делает `WaitForSingleObject(s->job_thread, INFINITE)`
(`:247`). Если закрыть редактор во время печати на offline/сетевом
принтере, `DestroyWindow(main)` уничтожает owned print-диалог, и
UI-поток встаёт в join, пока драйвер не вернётся из
`StartDoc/StartPage/EndDoc/AbortDoc`; `job_abort_proc` (`:184-190`)
опрашивается только самим драйвером. Приложение выглядит зависшим,
DC/layout не освобождаются. Нормальный путь завершения (`WM_APP_PRINT_DONE`)
короткий, проблема — внешний destroy.

Лечение: не join'ить на UI в teardown (модель WinRT §5.1: cancel +
освобождение по последнему держателю), либо bounded wait и отложенное
освобождение/reaper (`MsgWaitForMultipleObjects`). Оценка M.

### F16. MEDIUM. GDI и mac: политика «документ изменился» не enforced — печатается устаревший снапшот

WinRT сравнивает `content_version` и **отменяет печать до старта job**
(`win_print.cpp:1319-1329`); GDI и mac молчат:

- GDI: `brd_print_content_version` не вызывается нигде в
  `win_print_gdi_window.c`; layout создан из источника в `:687`, все
  relayout'ы — из старого клона (`:372-383`), окно modeless, main не
  блокируется → правки во время открытого окна печати игнорируются, на
  бумагу уходит снапшот до правки.
- mac: проверка есть, но мертва — `PrintController.swift:80` сравнивает
  версии сразу после клона в том же синхронном вызове (`:45`), поэтому
  всегда равно; лист **window-modal**, и правка из плавающей Find-панели
  (`AppController.swift:1437-1447`) во время листа не блокируется.

Нужна единая политика: либо «Print — снапшот на момент команды»
(задокументировать и убрать мёртвую проверку на mac), либо сравнение
`brd_print_content_version(layout)` с живой версией в последней точке
перед стартом job (GDI — перед `StartDoc`, mac — в первом
`knowsPageRange`/`draw`) с отменой и тостом. Оценка S.

### F17. LOW (GDI). Мелочи

- Воркер читает `&s->style` (`:225`, `win_gdi_page.c:179,244`); UI
  правит стиль в `WM_COMMAND` (`:477-480`) под защитой только
  `EnableWindow` (`:63-64`). Скопировать стиль в `GdiJobArg` (как
  `setup`) — design §5.2 требует immutable snapshot.
- `ResumeThread` (`:302`) и `PostMessageW(WM_APP_PRINT_DONE)` (`:238`)
  не проверяются: при отказе воркер не запустится / DONE потеряется, и
  `close_request` не сможет закрыть окно (ждёт DONE при `job_active`).
- `StartDoc`/`EndDoc`-отказ при взведённом cancel рапортуется как
  FAILED, а не CANCELED (`win_print_gdi_job.c:15-16,32-33`).
- `WM_APP_PRINT_PROGRESS` (`:19,506-512`) обрабатывается, но никогда не
  постится — мёртвый код; статус «Printing page X of Y» не работает.
- Воркер создаётся `CreateThread`, а вызывает CRT (`malloc`, `realloc`,
  `vsnprintf`); по контракту CRT — `_beginthreadex`/`_endthreadex`.
- `PrintDlgExW` failure path (`:337-342`) выходит до `GlobalFree`
  `hDevMode`/`hDevNames`; по документации структура при ошибке
  неопределена — зафиксировать контракт комментарием или не трогать.
- Комментарии `:14-16` и `:212-213` утверждают, что воркер «владеет»
  DC и layout; на деле владелец — сессия/UI (освобождает после join) —
  переформулировать.

### F18. HIGH. WinRT: teardown пишет `ctx->current` неатомарно, а читатели — `std::atomic_load`

`print_session_teardown` сбрасывает `ctx->current = NULL` обычным
присваиванием (`win_print.cpp:1272-1276`), тогда как `MakeDocument`/
`MakePage` читают `std::atomic_load(&ctx->current)` (`:709`, `:883`), а
публикация идёт `std::atomic_store` (`:849`). `std::shared_ptr` — два
слова; обычный `operator=` меняет оба без спинлока MSVC-атомика, и
параллельный `atomic_load` может увидеть рваную пару → AddRef/Release
чужого control block → use-after-free/double-free `LayoutEntry` (а с ним
клона и приватного `FloPool`). Teardown достижим в любой момент:
закрытие flyout/owner, замена документа, `Completed`, таймеры;
`MakeDocument` живёт на пуле весь job.

Фикс: `std::atomic_store(&ctx->current, nullptr)` в teardown (или все
читатели под `layout_mutex`). Оценка S.

### F19. MEDIUM (латентный HIGH). WinRT: control-plane ComPtr'ы без синхронизации и без проверки UI-потока

`on_print_task_requested`/`SourceRequested`/`OptionChanged` читают и
пишут `ctx->source/task/task_handler/details/opt_mono/opt_nums/…`
(`win_print.cpp:1064-1202`) без лока; teardown сбрасывает те же члены
(`:1261-1270`). Единственные проверки tid — в `teardown_async` и
`ensure_layout`. Дизайн прямо говорит, что гарантий потоков нет
(design §1). Если событие придёт не на UI, WRL-ComPtr read (`As`/copy)
гонится с `Reset()` → AddRef освобождённого указателя или двойной
Release. Фикс: assert `GetCurrentThreadId() == ctx->ui_tid` в этих трёх
обработчиках и маршалинг в очередь `kPrintDispatch` (либо снимок нужных
COM-членов в момент подписки). Оценка S.

### F20. MEDIUM. WinRT: `ensure_layout` возвращает непроверенный `current`

Queued-задача relayout'а игнорирует результат `build_and_publish` и
всегда делает `set_value(true)` (`:581-590`); ожидающий проверяет только
truthiness и возвращает `atomic_load(&ctx->current)` без проверки `key`
(`:602-610`). `Paginate` публикует этот entry обратно (`:846-858`) и
отдаёт `SetJobPageCount`; `MakeDocument` принимает `next` без ре-проверки
(`:728-744`). Если сборка новой геометрии упала (OOM/сбой измерения),
вернётся старый entry с другой бумагой; при двух параллельных
`Paginate` старый раунд может перезаписать `current` нового. Проверки
`version` этого не ловят — все клоны несут один `content_version`.
Фикс: promise с `shared_ptr<LayoutEntry>`/ошибкой, проверка `key` после
ожидания, убрать `atomic_store` из `Paginate`. Оценка S.

### F21. MEDIUM. WinRT: вызовы preview-таргета не сериализованы

`preview->SetJobPageCount` (`:857-858`), `DrawPage` (`:939`),
`InvalidatePreview` (`:970`) вызываются после отпускания `layout_mutex`
(он защищает только копию ComPtr) и вне `work_mutex`; `MakePage`
отпускает `work_mutex` до `DrawPage` (`:927`). Параллельные
`Paginate`/`MakePage` и `OptionChanged`→`InvalidatePreview` — ровно
случай design §1/§5.3; free-threaded контракт таргета нигде не заявлен.
Фикс: `preview_mutex` (или `work_mutex`) вокруг целой операции, включая
COM-вызов. Оценка S.

### F22. MEDIUM. WinRT: вторая задача ломает открытый job; поздний `Completed` гасит живую сессию

`on_print_task_requested` перезаписывает `ctx->task` без проверки
(`:1074-1075`), а `brd_print_job_begin` на каждом старте освобождает
`m->ctl` без `Close` (`win_d2d_print.cpp:452-456`). Две задачи на одну
сессию → `MakeDocument #1` продолжает `AddPage` уже в `ctl #2`, затем
`Close #1` закрывает чужой control: испорченный/обрезанный job.
`Completed`-обработчик держит только `weak` к контексту, не к задаче
(`:1083-1097`); поздний `Completed` первой задачи вызывает
`teardown_async` и убивает вторую, ещё идущую. Фикс: отклонять вторую
задачу (`job_started`/`job_busy` под `cancel_mutex`), в `Completed`
сравнивать `IPrintTask*` с `ctx->task`. Оценка S.

### F23. MEDIUM. WinRT: выход из приложения не квиесцирует воркер

`app_shutdown` (`win_main.c:1599-1633`) уничтожает owner (ctl получает
`WM_DESTROY` → teardown), затем документ/пул/лог и возвращает
управление, не дожидаясь pool-колбэков. Teardown намеренно не отменяет
уже отправленный job (`win_print.cpp:1229`, `:1253-1254`), поэтому пул
может быть внутри `Close` (~10 с). `~PrintJobContext` →
`brd_print_machine_destroy` освобождает `m->ctl` без `Close`
(`win_d2d_print.cpp:142`), а выход процесса убивает поток: spool
обрезан, D2D-объекты рвутся под вызовом. Фикс: bounded wait за
in-flight job на shutdown либо держать процесс до возврата
`MakeDocument`; при destroy машины с открытым `ctl` — логировать и
закрывать. Оценка M.

### F24. MEDIUM. WinRT: C++-исключения могут выйти за COM-границу

`std::make_shared<LayoutEntry>` (`win_print.cpp:524`),
`make_shared<std::promise>` (`:576`), `std::deque::push_back`
(`:581`, `:1296`), `std::vector` в `job_pages` (`:751`) и вызовы
`std::function` в `dispatch_queue` (`:623-628`) не под `try/catch`; ни
`MakeDocument`/`Paginate`/`MakePage`, ни wndproc исключения не ловят.
При `bad_alloc` на большом документе исключение выходит из
`IFACEMETHODIMP`/оконной процедуры → terminate; при throw в
`make_shared` сырой `BrdPrintLayout*` (`:509`) утекает вместе с
приватным пулом. Фикс: `try/catch` на границах колбэков
(`E_OUTOFMEMORY`), `unique_ptr`/deleter для сырого layout. Оценка S.

### F25. LOW (WinRT). Мелочи

- `Paginate` при неудаче `dims_from_options` молча падает на A4
  (`:844-845`), а `read_ranges` при ошибке отдаёт пустой вектор →
  печать всех страниц (`:387-409`, `:749-751`), тогда как `MakeDocument`
  тот же отказ считает фатальным (`:722-725`); ошибка QI не-agile
  объекта спрячется. Логировать HRESULT и возвращать `E_FAIL` в
  `Paginate`.
- `PostMessage` по `msg_wnd` (`:571`, `:592`) может попасть в
  переиспользованный `HWND`: очередь держит `weak_ptr`, поэтому это
  только чужая работа, не UAF; нужен epoch/проверка.
- `GetPreviewPageCollection` может записать `ctx->preview` после
  teardown (`:671` vs `:1273`): re-check `closed` под `layout_mutex`.
- Teardown: ранний return по `closed` не чистит `s_sess` (`:1222-1223`,
  сейчас недостижимо); при отказе `PostMessage` (`:1302-1303`) teardown
  висит до idle/backstop-таймера — выполнить inline на UI.
- `dispatch_queue` держит ссылку на heap-`shared_ptr`, который
  вложенный teardown освобождает (`:1349-1355`, `:1369-1377`); сейчас
  безопасно только потому, что после цикла нет обращений — взять
  локальную копию `shared_ptr`.
- Гейт WinRT (`static int state`, `:1398-1401`) и выбор backend'а
  (`win_print.c:22-42`) не потокобезопасны — латентно (сейчас входы
  UI/CLI).

## 3. Что проверено и признано корректным

- **Lifetime WinRT-контекста**: колбэки берут локальный
  `shared_ptr<PrintJobContext>`; teardown ставит `closed` и роняет
  ссылки, освобождение — по последнему держателю; join'а на UI нет
  (`win_print.cpp:1215-1300`). Layout'ы живут в `shared_ptr<LayoutEntry>`,
  кэш под `layout_mutex`; клон освобождается после последнего колбэка.
- **WinRT: создание/уничтожение layout'ов**: `build_and_publish`
  вызывается только с UI (прямо или из очереди `kPrintDispatch`, там же
  `ui_tid`-проверка), никогда из pool-колбэка; `LayoutEntry`/
  `BrdPrintLayout` можно уничтожать на любом потоке — клон владеет
  приватным `FloPool`, `brd_lex_free` трогает только per-doc память, а
  грамматика процесса immutable после mutex-сборки; `preview`/`cache`
  под `layout_mutex`; `work_mutex` покрывает spans+paint (старая гонка
  `brd_print_row_at` убрана); порядок локов `work_mutex → m->lock`, без
  инверсии; DWrite-фабрика под `s_dw_mutex`, glyph-рендерер thread_local;
  failure-пути `MakeDocument`/`MakePage`/`job_begin` освобождают cl/pkg
  ровно один раз.
- **Порядок замены документа**: `win_session` зовёт `replace_hook`
  **до** `brd_doc_close` (`win_session.c:269-282`), хук —
  `win_print_session_abort` (`win_main.c:328-333`), т.е. к моменту
  освобождения `BrdDoc` печатная сессия уже закрыта. Рантайм-чтение
  `ctx->src_doc->content_version` (`win_print.cpp:1322`) делается только
  в UI-tick'е и после `closed` не выполняется.
- **D2D-сериализация**: `BrdPrintMachine::lock` берётся в
  `job_begin/job_close/cancel-совместимых путях`, `paint_page`,
  `preview_texture` (`win_d2d_print.cpp:452,642,648,796,834…`);
  `Close` под тем же локом (известный tradeoff: превью ждёт Close до
  ~10 с, дизайн §5.5 это принимает), `Cancel` не ждёт `lock`
  (`cancel_mutex`).
- **GDI teardown**: перед освобождением layout/painter/сессии воркер
  join'ится (`session_teardown` → `join_worker`, `win_print_gdi_window.c:245-256,424-433`);
  HDC удаляется на UI после join; воркер общается с окном только
  `PostMessage`; нормальное завершение job'а join'ится коротко (воркер
  постит DONE, уничтожив свой scratch). HDC/DEVMODE/DEVNAMES: DEVMODE и
  DEVNAMES не удерживаются (`:344-345`), printer DC создаётся на UI и
  используется только воркером, `DeleteDC` — после join (GDI-хэндлы не
  привязаны к потоку); `EndDoc`/`AbortDoc` выдаются ровно один раз
  (`win_print_gdi_job.c:32-36`), `win_log` под CRITICAL_SECTION.
- **GDI: исходный `BrdDoc` воркер не трогает**: layout строится на UI
  (`:687`), relayout — из клона (`:372-383`), воркер доходит только до
  `brd_print_layout_doc()` → приватный клон; CLI-путь
  (`win_print_gdi_direct`) однопоточный.
- **mac**: `canSpawnSeparateThread = false`, `runModal` — рисование и
  relayout на main-потоке; layout'ы уничтожаются после
  `printOperationDidRun`; AppKit после этого не рисует, а поздний draw —
  no-op (`destroy()` обнуляет указатели, `sync()` возвращает false).
  `destroy()` идемпотентен (двойной вызов покрыт `test_print_mac`,
  `testDestroyTwice`). Закрытие сессии/документа при живом снапшоте
  безопасно: клон владеет своим `BrdFile` и приватным `FloPool`;
  `sourceDoc = nil` сразу после первого клона. Все ранние return
  `printDocument` освобождают job; `spans` из malloc освобождается один
  раз через `defer`. Остаточная проблема — окно **window-modal**, а не
  app-modal: правка из Find-панели во время листа уходит в печать
  устаревшей (F16).
- **Стиль печати**: WinRT публикует `atomic<shared_ptr<BrdPrintStyle>>`,
  снапшот стиля берётся на задачу/страницу (`win_print.cpp:161-177`),
  тумблеры посреди job не рассинхронизируют страницы. GDI передаёт
  `&s->style` в воркер (F17): доступ прикрыт только `EnableWindow`, не
  immutable-снапшот, как требует design §5.2.
- **Ошибки/отмена**: все пути WinRT-teardown идут через `closed`;
  GDI `start_job` при отказе освобождает аргументы; cancel между
  страницами проверяется до `start_page`; `AbortDoc`/`EndDoc` в одном
  месте (`win_print_gdi_job.c:32-37`).

## 4. Пробелы тестов

- Нет теста, где два потока читают **один** layout (GDI превью+воркер) —
  отсюда F1 прошёл незамеченным; `glyph_renderer_threads_isolated`
  изолирует layout'ы.
- Нет теста «печать на документе, где wrap-скан упёрся в бюджет» (F3).
- Нет теста видимости прогресса/отмены подготовки (F2) — только
  ручная приёмка.
- Окно GDI (`win_print_gdi_window.c`) вообще не покрыто: в
  `test_print_gdi_win32` `win_print_gdi_show` заглушена, а файл окна
  компилируется только в приложение. Поэтому F1/F9/F14/F15/F17 не
  ловятся тестами; нужен хотя бы стресс «принудительный WM_PAINT во
  время job'а» и «close во время PrintDlgExW».
- `test_print_win32`/`test_print_gdi_win32`/`test_print_mac` —
  однопоточные smoke'и ядра и painter'а; потоковая часть WinRT
  проверена только живыми прогонами и логами `print: … tid`.
- mac: `test_print_mac` (`testDestroyTwice`) покрывает двойной destroy,
  но не «draw после didRun» и не window-modal правку (F16).

## 5. Рекомендации по порядку

| # | Что | Оценка | Закрывает |
|---|---|---|---|
| 1 | GDI: liveness-проверка до разыменования + запрет закрытия print-окна в `PrintDlgExW` | S | F14 |
| 2 | GDI: не рисовать превью при `job_active` (или лок вокруг paint) | S | F1 |
| 3 | Печать: отказ layout'а при wrap-latch (или свой budget) | S | F3 |
| 4 | Прямой клон для печати без blob/audit'а | S | F5 (−264 МБ на 256 МБ) |
| 5 | GDI: сброс `cancel` перед job'ом и re-enable IDOK после отмены | S | F9 |
| 6 | GDI: bounded teardown / отложенное освобождение вместо UI-join | M | F15 |
| 7 | Единая политика stale snapshot (GDI+mac): отмена по версии или «снапшот по команде» | S | F16 |
| 8 | Общий клон + wrap-per-geometry, кэш wrap'ов вместо клонов | M | F4, F6, часть F2 |
| 9 | Разделить snapshot (UI) и measure (воркер, cancel/progress) | M | F2 |
| 10 | mac: `@MainActor`/`precondition` на print-классы, assert `canSpawnSeparateThread` | S | F11 |
| 11 | mac: запасной teardown и честный `abort()` | S | F12 |
| 12 | `g_walk` → atomics; `g_hook` atomic + контракт потоков | S | F7, F8 |
| 13 | GDI-мелочи: style-копия в job, проверки `ResumeThread`/`PostMessage`, CANCELED-маппинг, прогресс, CRT-поток | S | F17 |
| 14 | mac-мелочи: ключ по `BrdPrintGeom`, `geometry=nil`, проверять второй `update`, tab в логе | S | F13 |
| 15 | Уточнить контракт-комментарии (клон «const», владелец DC/layout) | S | F10 |
| 16 | WinRT: `atomic_store(&ctx->current, nullptr)` в teardown | S | F18 |
| 17 | WinRT: assert UI-tid + маршалинг control-plane в `kPrintDispatch` | S | F19 |
| 18 | WinRT: promise с entry/ошибкой, проверка `key` после ожидания | S | F20 |
| 19 | WinRT: `preview_mutex` вокруг preview-COM | S | F21 |
| 20 | WinRT: одна задача на сессию; `Completed` сверяет `IPrintTask*` | S | F22 |
| 21 | WinRT: bounded wait на shutdown / `Close` при destroy машины | M | F23 |
| 22 | WinRT: `try/catch` на COM/wndproc-границах, `unique_ptr` для layout | S | F24 |
| 23 | WinRT-мелочи: options/range-ошибки, epoch `PostMessage`, preview re-check, teardown robustness, gate-atomics | S | F25 |

Пункты 1–2 и 16 — HIGH (обе гонки/UAF, S); 3–7, 17–20, 22 — независимые
S-правки; 8–9 и 21 — архитектурный срез «общий клон + measure отдельно» и
shutdown (M); 10–15, 23 — гигиена. Release/тег не затрагиваются: это
только документ, код не менялся.
