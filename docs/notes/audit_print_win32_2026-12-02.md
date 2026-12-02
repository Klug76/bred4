# Аудит Win32-печати (M8.5, frontend B) — 2026-12-02

Область: `core/brd_print`, `d2d_com/win_d2d_print`, `win_print_spans`,
`win_print` (WinRT-frontend), проводка в `win_main`/`win_main_menu`/
`win_main_save`/`win_cli`, prefs `[print]`, тесты печати. Сверка с
`docs/PLAN.md` (M8.5), `docs/ARCHITECTURE.md` §13,
`design_print_threading_2026-12-01.md` и отчётами проб A/B.

Метод: статический разбор кода и контрактов; Debug-сборка и `test.bat
fast`; импорт-аудит собранного `build/bred4.exe`. GUI-сценарии (flyout,
печать на принтер) не запускались — для них указано, что требует
приёмки.

Статус на 02.12: шаги 1–9 закрыли A1–A13 (A13 — шаг 2), A16–A20;
A19 — частично (шаги 8–9); A14 (preview с диапазонами) и A15
(автотесты frontend) остаются приёмкой/бэклогом. Подробности —
«Статус исправлений» в конце.

## Краткий вывод

- **A1 (P0): печатный снапшот размещён в пуле документа, который
  уничтожается при File → New/Open/Reload.** После печати и открытия
  другого файла layout остаётся в освобождённом FloPool: доступ из
  колбэков (если задача ещё идёт) или `flo_free` при разрушении
  утечённого контекста на выходе дают use-after-free. Сценарий
  «напечатал → открыл другой файл → закрыл программу» — гарантированный
  крэш/порча heap.
- **A2 (P1): общий глифовый движок экрана не потокобезопасен**, а печать
  рисует им из пула. `GridGlyphRenderer::g_target` и статические
  scratch-векторы делятся между UI-отрисовкой и печатью: возможна
  отрисовка глифов в чужой target и порча std::vector.
- **A3 (P1): утечка сеанса.** `print_session_teardown` не уничтожает
  message-окно, а его `box` держит `shared_ptr<PrintJobContext>` до
  конца жизни процесса: каждая печать оставляет machine (D3D11/D2D/
  WIC/DWrite) и до трёх клонов документа. Повторные печати копят
  блоки FloPool, исчерпание пула фатально.
- **A4 (P1): сеанс не закрывается на `PrintTask.Completed`** (вопреки
  плану §2.10): после `Submitted` он живёт до 10 с / 5 мин, молча
  блокирует повторный Ctrl+P и даёт ложный тост «Printing canceled»
  на первую же правку.
- **A5 (P1): `src_doc` — сырой указатель**, который 1 Гц-таймер и
  `OptionChanged` читают после подмены документа → UAF (в том же окне
  A4; в т.ч. при auto-reload).
- **A6 (P1): `brd_print_job_cancel` берёт machine-lock**, который
  `Close` держит ~10 с на 100 страницах: teardown (отмена по правке,
  выход) блокирует UI-поток, хотя контракт требует неблокирующий
  Cancel.
- **A7 (P1): layout может разрушаться на пуле**, а `brd_doc_close`
  делает `flo_free` в пул UI-потока; FloPool не потокобезопасен.
  Плюс `app_shutdown` уничтожает пул, не дожидаясь печатного колбэка.
- **A8 (P1): прямой CLI-путь продолжает работу при NULL print ticket**
  после ошибки `brd_print_default_ticket`; по контракту заголовка
  (наблюдение probe A) это крэш внутри драйвера/фабрики.
- P2: A4-жёсткость direct-пути, тихий возврат старой геометрии при
  таймауте relayout, неблокирующий логгер (`win_log`), гонка
  `preview`-ComPtr, гонка кэшей клона в `brd_print_row_at`, отсутствие
  автотестов на frontend/direct.
- Ядро, painter, spans, CLI-грамматика, prefs, меню и импорт-гейт — в
  порядке; fast 58/58, print/cli-тесты прошли (не skip).

## Реестр находок

| ID | Приоритет | Где | Суть | Статус |
|---|---|---|---|---|
| A1 | P0 | `brd_print.c:59`; `win_main.c:68-75,620`; `win_main_save.c:59`; `brd_doc.c:786-787` | layout-клон живёт в `doc->pool`; замена документа уничтожает этот пул | подтверждено кодом |
| A2 | P1 | `win_d2d_wrap.cpp:322-326,482,519-522,1511-1545`; `win_d2d_print.cpp:310,347` | печать из пула и экран на UI одновременно используют `g_target` и статические scratch-векторы | исправлено (шаг 3, 02.12): thread_local + atomic once-лог |
| A20 | P2 | `win_d2d_wrap.cpp:854-857,883-912` | глобальные `s_dw_factory`/`s_dw_factory_refs` без синхронизации; с шага 2 machine может освобождаться на потоке пула | исправлено (шаг 7, 02.12): `s_dw_mutex` |
| A3 | P1 | `win_print.cpp:1210-1224,984-1020,1071-1078` | message-окно не уничтожается в teardown; `box` держит контекст (machine + клоны) до выхода | подтверждено кодом |
| A4 | P1 | `win_print.cpp:959-978,1022-1035,1061-1068,211-217` | нет teardown на `Completed`; после `Submitted` сеанс висит 10 с / 5 мин | подтверждено кодом |
| A5 | P1 | `win_print.cpp:142,941-943,1028-1033`; `win_session.c:284-294,339-363` | `src_doc` сырой; замена/auto-reload документа освобождает его под таймером | подтверждено кодом |
| A6 | P1 | `win_print.cpp:999`; `win_d2d_print.cpp:699-715,717-726` | `Cancel()` ждёт mutex, удерживаемый `Close()` (~10 с) на UI-потоке | исправлено (шаг 4, 02.12): отдельный `cancel_mutex` + `job_open`, page-lock не берётся |
| A7 | P1 | `win_print.cpp:130-133,399-405`; `brd_print.c:40-46,126-134`; `win_main.c:1594,1608-1611` | `brd_doc_close`/`flo_free` на пуле в общий пул; пул уничтожается без quiesce | подтверждено кодом |
| A8 | P1 | `win_print.cpp:1370-1376`; `win_d2d_print.h:136-146` | при ошибке ticket печать продолжается с NULL (документированный крэш драйвера) | исправлено (шаг 5, 02.12): direct завершается ошибкой, `_named` требует ticket (`E_POINTER`) |
| A9 | P2 | `win_print.cpp:221-231,1343` | direct-путь всегда A4, бумага принтера из DEVMODE не читается | исправлено (шаг 6, 02.12): `printer_dims` из DEVMODE+DC, A4-фолбэк |
| A10 | P2 | `win_print.cpp:412-453,447-452`; plan §2.3 | таймаут relayout возвращает старую геометрию, `Paginate` отвечает S_OK (план: ошибка) | исправлено (шаг 6, 02.12): таймаут → NULL → E_FAIL |
| A11 | P2 | `win_log.c:273-306`; `win_d2d_print.cpp:505,712`; `win_print.cpp:537` | `win_log` без синхронизации вызывается из пула (FILE*/g_size/ротация) | исправлено (шаг 7, 02.12): рекурсивный CS + `g_closed` |
| A12 | P2 | `brd_print.h:18-20`; `win_print.cpp:571-586,692-713`; `brd_grid.c:288-318` | `brd_print_row_at` из spans (`work_mutex`) и paint (machine-lock) одновременно пишет кэши клона | исправлено (шаг 7, 02.12): spans+paint под одним `work_mutex` |
| A13 | P2 | `win_print.cpp:1014`; `win_print.cpp:659-663,695-701` | `preview.Reset()` без `layout_mutex`, читатели — под ним | подтверждено кодом |
| A14 | P3 | `win_print.cpp:646-647,560-600` | preview при диапазоне: job-page count полный, MakePage трактует job page как документную | приёмка: `docs/notes/checklist_print_ranges_2026-12-02.md` |
| A15 | P2 | `CMakeLists.txt:517-520,865-876` | `win_print.cpp` не линкуется ни в один тест: lifetime/ticket/CLI-direct без автотестов | подтверждено |
| A16 | P3 | `win_print.cpp:372-380` | `(uint32_t)(0.5f + floorf(x))` — no-op; `body_h < 0` → float→unsigned UB | исправлено (шаг 8, 02.12): float-кламп до cast |
| A17 | P3 | `brd_print.c:59-66` | клон получает tab_size 4, а не `geom.tab_size`; `end_cell` одиночных строк считается по другому tab | исправлено (шаг 8, 02.12): `brd_doc_set_tab_size(clone)` + тест |
| A18 | P3 | `win_d2d_print.cpp:386-485,781-822` | при C++ exception `rt`/`dc` не освобождаются | исправлено (шаг 8, 02.12): release в catch |
| A19 | P3 | `test_print_win32.c:57-62`; `win_print_spans.h:30-32`; `win_print.cpp:1190-1194,1336-1340`; `win_cli.c:29-39` | сломанный неиспользуемый `HR_OK`; неверный комментарий про пустую страницу; обрезка пути только по `\`; значения с `-`; MRU-кодировка CLI; 5-мин cap | частично (шаги 8-9, 02.12): HR_OK/комментарий/`doc_basename`/RoInitialize, `--encoding`, idle-cap; остальное принято |
| A21 | P1 | `win_print.cpp:468,633-638,1051-1056,1152` | `option_handler` ставит `mismatch` и глушит тик; `build_and_publish` клонирует живой `src_doc`, relayout после правки печатает новое содержимое; нет `job_started` | исправлено (шаг 10, 02.12): замороженный `ctx->snapshot`, `content_version` в `LayoutEntry`/поиске, `job_started` перед `job_begin`, mismatch-блок удалён |
| A22 | P1 | `win_print.cpp:643-699,1545-1548` | при ошибке paint/AddPage job закрывался частичным; пустой `job_pages` создавал пустой job; direct `Close` без Cancel | исправлено (шаг 11, 02.12): ranges/`job_pages` до `begin`, пусто → `E_INVALIDARG`, `page_failed` сильнее успешного `Close`, Cancel перед Close в flyout/direct, `ERROR_PRINT_CANCELLED` |
| A23 | P1/P2 | `win_print.cpp:949-1087,1283-1286,1386-1405,224` | `add_Completed` после `get_Options`; show только логирует; busy не различает мёртвую сессию; `DestroyWindow` без revoke; 15-мин cap | исправлено (шаг 12, 02.12): early `add_Completed`, `teardown_async` (weak queue), show-failure teardown, `submitted` atomic, stale-busy по `show_action`, 2 мин без задачи + 60 мин backstop |
| A24 | P2 | `win_print.cpp` control-plane handlers | аффинность потоков не подтверждена логами; маршалинг проектировать нельзя | проверено (шаг 13, 02.12): `PrintTaskRequested`/`SourceRequested`/`OptionChanged`/`Completed`/`ShowUI`/dispatch/timer/teardown — UI (`is_ui=1`); `GetPreviewPageCollection`/`Paginate`/`MakePage`/`MakeDocument` — поток пула (`is_ui=0`); маршалинг не требуется, `teardown_async` остаётся страховкой |
| A25 | P2 | `win_print.cpp:519-535,633-638` | `ensure_layout` ждёт 1,5 с и может `PostMessage(NULL)`; `MakeDocument` не сверяет геометрию options | исправлено (шаг 14, 02.12): 30-с цикл с closed/cancel/msg_wnd, hoisted future, `dims_from_options` + `JOB_PAGE_APPLICATION_DEFINED`, relayout в MakeDocument, publish-recheck |
| A26 | P3 | `win_print_spans.c:31-44` | out-параметры пишутся до проверки; `end - start` без guard; `n == 0` смешивает plain и сбой | исправлено (шаг 15a, 02.12): `BrdPrintSpansResult` (`OK`/`NO_LEXER`/`ERROR`), guard до записи, `end <= start` skip, `n == 0` = OK, тесты plain/tabs/NULL |
| A28 | P3 | `win_print.cpp:1557-1577,1325-1327,1482-1484`; `win_d2d_print.cpp:908-953,1047-1056` | не проверялись Seek/Read/fwrite/fclose; одинаковые тосты для layout/пустого; preview без Clear; `FakeXpsTarget::factory_` uninitialized | исправлено (шаг 15a, 02.12): проверки I/O, `win_file_write_atomic` (fs policy), разные сообщения, белый `Clear`, `factory_ = nullptr`, explicit nullptr, ветки option_handler |
| A27 | P3 | `win_print.cpp:1222`; `win_d2d_print.cpp:679`; `win_log.c:167` | `LoadLibraryW` по bare-имени (поиск в cwd/PATH) для combase/prntvpt/dbghelp | исправлено (шаг 15b, 02.12): header-only `win_load_system_dll` (полный system32-путь, `LoadLibraryExW(...,0)`), импорт-аудит чист |

## Детали

### A1 (P0). Снапшот печати в пуле документа

`brd_print_layout_create` клонирует документ в **пул исходного документа**:
`brd_doc_from_snapshot(blob, blob_len, doc->pool)` (`brd_print.c:59`).
Клон владеет не только malloc-текстом: массив `BrdLine`, история и прочее
живут блоками FloPool, а `brd_doc_close` освобождает их через
`flo_free(doc->pool, ...)` (`brd_doc.c:781-789`). При этом
`win_pool_replace` **уничтожает** прежний пул (`win_main.c:68-75`) после
`win_session_install_*`, а он вызывается на каждом File → New/Open
(`win_main_save.c:59`, `win_main.c:620`, `win_main_save.c:87` — reload и
auto-reload идут через тот же `doc_load_enc`).

Последствия:

1. **Задача ещё идёт** (MakeDocument/MakePage на пуле) — открытие
   файла освобождает VA пула под ногами: чтение `*doc->lines_handle`
   (`brd_doc.h:217-220`) в `brd_print_row_at`/`brd_print_layout_line_bytes`
   даёт AV. Это не теоретический race: `Close` на 100 страницах идёт
   ~10 с, и окно всё это время интерактивно.
2. **Задача уже закончилась**, но утечённый контекст (A3) держит layout
   до выхода. При `DestroyWindow(g_main)` в `app_shutdown`
   (`win_main.c:1589-1594`) дочернее печатное окно разрушается,
   `LayoutEntry::~LayoutEntry` вызывает `brd_print_layout_destroy`, а тот —
   `flo_free`/`brd_doc_line` по уже освобождённому пулу. Сценарий
   «печать → File → Open → выход» гарантированно ломается (крэш при
   выходе или порча heap). `flo exit` этого не покажет: утечённые
   context'ы освобождаются раньше строки `flo exit`.

Замечание: `flo_pool_destroy` не проверяет живые блоки (`flo_pool.c:695-708`),
поэтому «долг» клона перед пулом ничем не ловится.

Рекомендация: развязать время жизни снапшота и пула документа —
собственный `FloPool` у layout/сеанса (размер оценить по `blob_len`),
либо refcount-обёртка пула, которую layout держит, а `win_pool_replace`
только отпускает. Это же закрывает A7. Минимальный паллиатив — явный
`win_print_abort_doc()` перед заменой документа и ожидание колбэков, но
без фикса A3/A7 use-after-free пула остаётся.

### A2 (P1). Общий глифовый движок: печать из пула против UI

`brd_dw_draw_grid_text` — общий код экрана и печати. Внутри:

- `GridGlyphRenderer::g_target` — статический `ID2D1RenderTarget*`
  (`win_d2d_wrap.cpp:322-326`), ставится в `1511` и чистится в `1545`.
  Комментарий `517-518` прямо фиксирует допущение «renderer is
  single-threaded».
- `static std::vector<FLOAT> adv` (`482`), `new_advances`/`new_offsets`/
  `glyph_pos`/`piece_anchor` (`519-522`) — разделяемая scratch-память.

Печать вызывает этот код из callback'ов пула (`win_d2d_print.cpp:310,347`:
MakePage/MakeDocument), а UI в это время перерисовывает редактор (курсор,
скролл, тост). Пересечение даёт: `g_target`, выставленный одной стороной,
перетирается другой → `DrawGlyphRun` уходит в чужой render target (печать
в swapchain экрана или экран в command list печати) с чужого потока;
параллельные `assign`/`resize` на одном `std::vector` — порча heap.
При 100-страничной печати окно интерактивно все ~10 с `Close`, так что
пересечение — штатный сценарий, не экзотика.

Доказательство кода: других локов между экранной отрисовкой
(`win_edit_renderer_d2d.c`) и `brd_print_machine_*` нет — у машины свой
`m->lock`, у экрана свой; общий статик не защищён ничем.

Рекомендация: `thread_local` для `g_target` и всех scratch-векторов
(минимум), либо убрать `g_target` из статики, передавая target через
`GridContext`/`IDWriteTextRenderer`-инстанс. Проверка — стресс
«печать 100 стр. + прокрутка/мигание каретки», лучше под Application
Verifier/ASan.

### A3 (P1). Сеанс печати утекает целиком

- `box = new shared_ptr<PrintJobContext>(ctx)` создаётся при
  `CreateWindowExW` и живёт в `GWLP_USERDATA` (`win_print.cpp:1210-1224`).
- `print_session_teardown` (`984-1020`) снимает подписки, роняет
  `s_sess`, но **не вызывает `DestroyWindow(ctx->msg_wnd)`** и не чистит
  `ctx->cache` (только `current`).
- `delete box` происходит только в `WM_DESTROY` окна (`1071-1078`), а
  окно — `WS_CHILD` главного и умирает лишь вместе с ним.

Итог: каждый `File → Print` оставляет до конца процесса
`PrintJobContext` с `BrdPrintMachine` (D3D11-девайс, D2D-девайс, DWrite/
WIC) и кэш до 3 layouts, в каждом — полный клон документа (FloPool).
При повторных печатях больших файлов пул 512 МБ исчерпывается, а
исчерпание FloPool по контракту фатально (`abort()`). Плюс это и есть
причина, по которой A1 доживает до выхода.

Рекомендация: в teardown уничтожать message-окно (после `s_sess = NULL`
и с защитой от реентрантного `WM_DESTROY`), очищать `cache`; либо не
держать `shared_ptr` в окне (raw + явное владение до teardown).

### A4 (P1). Нет двери (a): `Completed` не закрывает сеанс

По плану §2.10 дверь (a) — `PrintTask.Completed` — должна делать
revoke и ронять UI-ссылки. Фактически обработчик (`win_print.cpp:959-978`):

```
if (completion != Submitted) sess->cancel = true;
persist_style(sess);
SetTimer(sess->msg_wnd, kTimerShowCap, 10 s);
```

Teardown не вызывается; 10-секундный таймер (`1061-1068`) при
`ui_done == true` лишь снимает себя, а `ui_done` выставляется
completion'ом `ShowPrintUIForWindowAsync` — который для unpackaged
приложения может не прийти. Отсюда два режима:

- completion пришёл (штатно): сеанс висит до 5-минутного cap
  (`1024`); повторный Ctrl+P всё это время молча no-op (`1158-1161`,
  лог без тоста), а первая же правка документа даёт ложный тост
  «Document changed. Printing canceled.» уже **после** `Submitted`;
- completion не пришёл: teardown через 10 с после задачи — терпимо, но
  всё равно с ложным окном для правки.

Это же окно — вход в A5 и A1. Рекомендация: закрывать сеанс по
`Completed` (для `Submitted` — без выставления cancel и без
`brd_print_job_cancel`, чтобы не рвать ещё идущий `Close`), остановить
mismatch-проверку после завершения задачи, а `kTimerShowCap` оставить
только как страховку от не пришедшего completion'а `ShowPrintUI`.

### A5 (P1). `src_doc` после подмены документа

`PrintJobContext::src_doc` — сырой `BrdDoc*` (`win_print.cpp:142`).
Его читают: 1 Гц `print_session_tick` (`1028-1033`) и `OptionChanged`
(`941-943`). Документ освобождается в `session_release`
(`win_session.c:284-294`) при New/Open/Reload/auto-reload. В окне A4
(до 5 мин после печати) это UAF: таймер читает `doc->content_version`
из освобождённой памяти, что может дать ложный mismatch, ложный тост
или AV, если пул документа уже отдан.

Рекомендация: не хранить сырой указатель; получать версию/актуальность
через сессию окна и/или явный хук «документ заменяется» из
`win_main_save`/`win_main` (например, `win_print_abort()` перед
`win_pool_replace`). Хук одновременно защищает A1.

### A6 (P1). Блокирующий Cancel на UI-потоке

`print_session_teardown` вызывает `brd_print_job_cancel(ctx->machine)`
(`win_print.cpp:999`). `brd_print_job_cancel` берёт `m->lock`
(`win_d2d_print.cpp:720`), а `brd_print_job_close` держит его вокруг
блокирующего `ctl->Close()` (`702-704`). Probe A/B: `Close` 100 страниц —
~10 с. Значит отмена по правке (1 Гц timer → teardown) и закрытие окна
во время задачи замораживают UI до конца `Close`. Это прямое нарушение
design §5.4/§6.3 («Cancel обязан быть неблокирующим», «UI не ждёт пул»)
и сценария приёмки «правка во время задачи → Cancel + тост».

Рекомендация: вызывать `IPrintDocumentPackageTarget::Cancel()` без
machine-lock (probe A2 подтвердил Cancel из чужого потока), храня
указатель на target отдельно (atomic/отдельный mutex, не пересекающийся
с `Close`).

### A7 (P1). Разрушение layout на пуле и пул без quiesce

Layout'ы разрушаются в двух местах: LRU-эвикция в `build_and_publish`
(`win_print.cpp:399-405`) и деструктор контекста (`130-133`). Второй по
плану выполняется «на каком-то из потоков»; первый — на UI, но
эвиктируемая запись может держаться локальной копией в MakeDocument
(`542-546`) и умереть на пуле при выходе из колбэка. `brd_doc_close`
освобождает блоки в **общий** FloPool документа/пула (`brd_doc.c:781-789`),
а `FloPool` не имеет синхронизации (`flo_pool.h`/`flo_pool.c`): UI в это
время редактирует документ и аллоцирует/освобождает в том же пуле.
Получаем гонку и порчу heap; на x86 часть полей переживает по
счастливой случайности, но полагаться на это нельзя.

Отдельно: `app_shutdown` после `DestroyWindow(g_main)` сразу вызывает
`win_session_destroy` и `flo_pool_destroy` (`win_main.c:1589-1611`), не
дожидаясь печатного колбэка, который ещё сидит в `Close`; если он
вернётся после уничтожения пула — UAF (и его собственный `LayoutEntry`
разрушится уже поверх мёртвого пула).

Рекомендация: собственный пул у layout/сеанса (тогда разрушение на пуле
безопасно), либо маршалинг разрушения на UI-поток; на выходе — короткое
quiesce-ожидание сеанса (с таймаутом), а не немедленный `flo_pool_destroy`.

### A8 (P1). NULL print ticket в direct-пути

`win_print.cpp:1370-1376`:

```cpp
ComPtr<IStream> ticket;
if (FAILED(brd_print_default_ticket(printer, &ticket)) || !ticket)
    win_log(WIN_LOG_ERROR, "print: default ticket failed");
HRESULT hr = brd_print_job_begin_named(..., output.Get(), ticket.Get(), ...);
```

`win_d2d_print.h:136-146` прямо предупреждает: ticket «may be NULL, but the
driver-side code crashes without one». То есть при отказе prntvpt/
OpenPrinter (драйвер без print ticket, offline-принтер, битое имя)
CLI-печать не завершается ошибкой, а идёт в
`CreateDocumentPackageTargetForPrintJob` с NULL и падает внутри драйвера/
фабрики. Рекомендация: `return false` (лог + код 1) сразу после ошибки
ticket; NULL-ticket допустим только если появятся данные, что конкретный
target это переживает.

### A9 (P2). Direct-печать всегда A4

`win_print_direct` строит геометрию `dims_a4()` (`win_print.cpp:1343`),
а ticket — из DEVMODE принтера (`brd_print_default_ticket`). Для
физического принтера с бумагой по умолчанию Letter (или нестандартной)
страницы AddPage будут A4 при тикете Letter: драйвер может отмасштабировать,
отказать или обрезать. Flyout-путь корректен (Paginate читает
`GetPageDescription`), direct — нет. Рекомендация: брать page size/
imageable из DEVMODE (`dmPaperWidth/dmPaperLength` или
`DocumentProperties` + `dmPaperSize`), с A4-фолбэком; как минимум
задокументировать ограничение. Проверить на принтере с Letter.

### A10 (P2). Таймаут relayout молча оставляет старую геометрию

`ensure_layout` после 1500 мс возвращает `ctx->current`
(`win_print.cpp:447-452`), который может быть построен под другую бумагу;
`Paginate` затем делает `SetJobPageCount` и возвращает S_OK (`646-649`).
Комментарий функции («the caller fails the pagination round», 409-411) и
план §2.3 («таймаут → Paginate возвращает ошибку») расходятся с кодом:
пользователь сменил бумагу, UI был занят, и задание молча печатается в
старой геометрии. Рекомендация: вернуть признак «пересборка не удалась»
и отдать E_FAIL из Paginate (система повторит/покажет ошибку), как и
задумано.

### A11 (P2). `win_log` не потокобезопасен, а печать логирует из пула

`win_log` (`win_log.c:273-306`) без локов пишет в глобальный `FILE*`,
меняет `g_size`, может вращать файл (`rotate_file`). Печать добавляет
первые в проекте рабочие потоки: `print: MakeDocument`, `CreatePrintControl`,
ошибки страниц, `job close` идут с пула (`win_print.cpp:537`,
`win_d2d_print.cpp:505,712`), одновременно UI логирует команды/клавиши.
Гонка на `FILE*` даёт рваные строки, утечку второго `FILE*` при
одновременном `ensure_file`, в худшем случае — крэш. При `WIN_LOG_OFF`
(Release по умолчанию) не проявляется, но Debug/`-v` — штатный режим
разработки. Рекомендация: SRWLOCK/mutex вокруг записи (или
`_fsopen` + `flockfile`).

### A12 (P2). `brd_print_row_at` вызывается параллельно разными колбэками

`brd_print.h:18-20` требует «one thread at a time» для layout'а, но
frontend сериализует не всё: spans собираются под `work_mutex`
(`win_print.cpp:571-578,692-701`), а paint — под machine-lock
(`win_d2d_print.cpp:387` и далее), и оба вызывают `brd_print_row_at`.
Для одиночной строки `brd_wrap_visual_to_row` идёт в
`brd_grid_line_cells` → `brd_cells_publish` (`brd_grid.c:288-318`),
которая пишет `line->cells/flags`, `doc->max_cells/max_cells_row`.
MakeDocument и MakePage могут идти параллельно (design §5.3), часто по
одной и той же странице. Значения детерминированы, на x86 запись
выровненных 32-битных полей не рвётся, но это формальный data race и
нарушение контракта. Рекомендация: один мьютекс на все чтения layout'а
(включая paint), либо прогреть `cells/deriv` клона на UI при создании и
сделать `row_at` строго read-only.

### A13 (P2). Гонка `preview` ComPtr

`print_session_teardown` делает `ctx->preview.Reset()` (`win_print.cpp:1014`)
без `layout_mutex`; `MakePage`/`Paginate` копируют `preview` под
`layout_mutex` (`659-663`, `640-644`). Компилятор/аллокатор shared_ptr
одновременно читают и пишут один объект → UB (в лучшем случае лишний
AddRef/Release). Мелочь по вероятности, но фикс дешёвый: сбрасывать
`preview` под тем же мьютексом.

### A14 (P3). Preview и диапазоны страниц

`Paginate` всегда объявляет `SetJobPageCount(FinalPageCount, page_count)`
по всему документу (`646-647`), `MakePage` трактует `desired_job_page`
как документную страницу, а `MakeDocument` печатает только пересечение
с `CustomPageRanges` (`560-600`). При выборе диапазона счётчик/навигация
превью и фактическое задание расходятся. План §4 уже помечал
preview-with-ranges как непроверенный; это не подтверждённый дефект
(поведение системного UI может быть именно таким), но требует пункта
GUI-приёмки: «диапазон 2-2 → превью, счётчик, N/M в PDF».

### A15 (P2). Frontend не покрыт автотестами

`win_print.cpp` входит только в `bred4_print_fe_objs` (exe,
`CMakeLists.txt:517-520`); ни один тест его не линкует. Проверены
головами: core-пагинация и range (`test_brd_print`), painter/job/spans
(`test_print_win32`), грамматика CLI (`test_cli_win32`), prefs. Не
покрыты: сеанс/lifetime/teardown, direct-путь и ticket, A4/ticket
mismatch, отмена и повторная печать. Учитывая A1/A3-A8, это самая
рискованная часть этапа. Рекомендация: выделить из `win_print.cpp`
headless-ядро сеанса (без WinRT) с тестовым seam'ом, либо добавить
тест direct-пути на in-memory target через подстановку имени принтера.

### A16-A19 (P3)

- **A16**: `(uint32_t)(0.5f + floorf(x))` (`win_print.cpp:372-380`)
  равен `floorf(x)` — сложение с 0.5 ничего не округляет. При
  `img_h < line_h + 8` `body_h < 0`, и приведение отрицательного float к
  `uint32_t` — UB; результат потом клампится к 1, но UB уже есть. Считать
  `columns/rows` в целочисленной арифметике после `floorf`, кламп до
  минимума в float-домене.
- **A17**: `brd_print_layout_create` не выставляет клону
  `tab_size = g->tab_size`; `brd_doc_from_file` ставит 4. Wrap меряется
  с `geom.tab_size`, а `brd_grid_line_cells` для одиночной строки
  считает `end_cell` по 4. Painter использует `start_cell`/байты, поэтому
  вывод не страдает; но API `brd_print_row_at` и тесты-оракулы при
  tab_size != 4 расходятся. Добавить `brd_doc_set_tab_size(clone, ...)`
  (публичная функция, `brd_doc.c:389`).
- **A18**: в `brd_print_machine_paint_page`/`replay_page` при исключении
  из `std::vector::assign/resize` catch возвращает ошибку, не освобождая
  уже созданные `rt`/`dc`. OOM-путь, но утечка на каждый bad_alloc.
  RAII или `Release` в catch.
- **A19**: неиспользуемый сломанный макрос `HR_OK`
  (`test_print_win32.c:57-62`); `win_print_spans.h:30-32` обещает
  `false` на пустой странице, реализация возвращает `true` с `{NULL,0}`
  (вызывающий обрабатывает одинаково; поправить комментарий); `doc_name`
  режет путь только по `\` (`win_print.cpp:1190-1194,1336-1340`);
  `take_value` (`win_cli.c:29-39`) не принимает значение, начинающееся с
  `-` (файл/принтер `-x` не передать); CLI: шаг 9 добавил `--encoding
  <name>`, MRU не читается осознанно; `win_print_available` проверяет
  только `RPC_E_CHANGED_MODE`, прочие ошибки `RoInitialize` игнорирует;
  шаг 9 заменил 5-минутный cap на idle-timeout 15 мин с обновлением по
  активности; relayout после правки снимает новое содержимое, но
  `snapshot_version` не обновляет (в худшем — лишний mismatch-тост).

## Что проверено и замечаний нет

- **Импорт-гейт подтверждён на собранном `build/bred4.exe`**: в
  ASCII-строках импорта нет `combase.dll`, `runtimeobject.dll`,
  `api-ms-win-core-winrt-*`, `documenttarget.dll`; `RoInitialize` —
  только как строка для `GetProcAddress`. Новый статический импорт —
  `WINSPOOL.DRV` (`OpenPrinterW`/`DocumentPropertiesW`/`ClosePrinter`,
  Vista+/Win7+ in-box) — допустим.
- **Сборка/тесты**: Debug-сборка актуальна (бинарники новее исходников);
  `test.bat fast` — 58/58; `ctest -R "print|cli"` — 4/4, включая
  `test_print_win32` (0.20 с, не skip).
- **Ядро `brd_print`**: пагинация/остаток последней страницы, пустота по
  Σ non-EOL байт, изоляция снапшота от правок, хуки прогресса/отмены,
  range-резолвер — тесты на месте; математика страниц совпадает с
  эталонным wrap.
- **Painter**: row-relative draw-кластеры (фикс wrap-x), footer
  `N / M` с абсолютным N, mono/color, детерминированный replay,
  begin/add/close/cancel против in-memory XPS-таргета, preview-текстура
  и повторный `draw_preview` — покрыто.
- **Spans**: line-relative координаты и scoping по строке, whole-line
  один раз на страницу, per-slice для мега-строк, конвертация
  `style = kind + 1`, отсутствие lexer'а → plain ink — покрыто.
- **CLI**: грамматика (`--`, регистр, missing value, bad pages, overflow,
  `--print-exit` как unknown, strict print-команда), `--pages`-резолвер,
  `--out`-захват, exit 0/1 — покрыто тестами; headless-ветка не создаёт
  окно/цикл и не трогает recovery/MRU.
- **Prefs/UI**: `[print]` defaults (mono/numbers = on), запись/чтение/
  merge, круглый тест; пункт меню и Ctrl+P, серый по
  `win_print_available() && has_text`; светлая палитра обоих путей.

## Рекомендуемый порядок работ

1. **A1+A7**: собственный пул (или refcount пула) для снапшота; затем
   A5-хук «документ заменяется» и quiesce на выходе.
2. **A3+A4**: уничтожать message-окно в teardown; делать teardown на
   `Completed` (для `Submitted` — без cancel), гасить mismatch после
   завершения задачи.
3. **A2**: `thread_local`/per-call target и scratch в глифовом движке;
   прогнать стресс «печать + прокрутка».
4. **A6**: неблокирующий Cancel вне machine-lock.
5. **A8**: ошибка ticket = немедленный exit 1 (direct).
6. **A9+A10**: геометрия direct из DEVMODE; таймаут relayout → E_FAIL.
7. **A11-A13, A15**: лог-лок, единый layout-мьютекс/read-only клон,
   `preview` под мьютексом, headless-тесты сеанса/direct.
8. P3-гигиена (A14, A16-A19 и пункты приёмки).

## Приёмка, которую этот аудит добавляет

- Печать 100+ страниц → **File → Open** (и File → New, auto-reload) →
  выход: без крэша и без «LEAK» в `flo exit` (ловит A1/A3/A7).
- После `Submitted`: Ctrl+P сразу и через 1 мин — второй сеанс стартует;
  правка документа **не** даёт тост «Printing canceled» (A4/A5).
- Правка во время 100-страничного `Close`: UI не замирает, тост
  появляется, задание отменяется (A6).
- Печать из пула при активной прокрутке/каретке — без артефактов и
  крэшей (A2).
- Direct-печать на принтер с Letter по умолчанию — страница/тикет
  согласованы (A9); принтер без print-ticket-провайдера — exit 1, не крэш
  (A8).

## Статус исправлений

| ID | Статус | Что сделано / проверка |
|---|---|---|
| A1 | исправлено (шаг 1, 02.12) | `brd_print_layout_create` принимает `VMemOps` и строит клон в приватном `FloPool` layout'а; пул документа к снапшоту отношения не имеет. Регрессия `test_brd_print/LayoutOutlivesDocumentPool` (документ и его пул уничтожаются до использования layout'а). План/аудит: `plan_print_fix_pool_2026-12-02.md`, `audit_plan_print_fix_pool_2026-12-02.md` |
| A7 | исправлено (пул, шаг 1) | `brd_doc_close`/`flo_free` клона идут в приватный пул без других пользователей — разрушение с потока печати безопасно; `app_shutdown` больше не освобождает память клона. Quiesce не требуется: колбэк после shutdown трогает только свой пул/machine, лог подавлен (`g_level = OFF`). Остаётся A3 (утечка контекста) — шаг 2 |
| A3 | исправлено (шаг 2, 02.12) | teardown уничтожает `Bred4PrintCtl` (box отпускает контекст) и чистит `cache`/`current`; утечка machine и клонов на каждую печать снята. План/аудит: `plan_print_fix_lifetime_2026-12-02.md`, `audit_plan_print_fix_lifetime_2026-12-02.md` |
| A4 | исправлено (шаг 2, 02.12) | `PrintTask.Completed` вызывает teardown (для `Submitted` — без Cancel, `MakeDocument` дорабатывает `Close`); удалены `ui_done` и 10-секундный show-cap, 5-мин cap остался страховкой. Повторный Ctrl+P работает сразу, ложного тоста на правку после печати нет |
| A5 | исправлено (шаг 2, 02.12) | замена документа идёт через хук `WinSession` → `win_print_session_abort` до `brd_doc_close`; после teardown `s_sess`/таймер/подписки мертвы, `build_and_publish` отсечён `closed` — `src_doc` не читается после освобождения. Тест шва `test_session_win32/ReplaceHookRunsBeforeClose` |
| A2 | исправлено (шаг 3, 02.12) | `GridGlyphRenderer::g_target` и пять scratch-векторов `DrawGlyphRun` — `thread_local`; `static bool logged` — atomic. Новый стресс `test_print_win32/glyph_renderer_threads_isolated` (две машины, два потока, эталон на каждую машину). План/аудит: `plan_print_fix_threadsafe_glyphs_2026-12-02.md`, `audit_plan_print_fix_threadsafe_glyphs_2026-12-02.md` |
| A6 | исправлено (шаг 4, 02.12) | `pkg`/`job_open` под отдельным `cancel_mutex`; `brd_print_job_cancel` не берёт page-lock, поэтому не ждёт блокирующий `Close`; `Close` отпускает pkg только после возврата. План/аудит: `plan_print_fix_cancel_2026-12-02.md`, `audit_plan_print_fix_cancel_2026-12-02.md` |
| A8 | исправлено (шаг 5, 02.12) | `win_print_direct` при ошибке `brd_print_default_ticket` логирует hr, показывает тост и выходит до package target; `brd_print_job_begin_named` требует непустой ticket (`E_POINTER`); assert в `invalid_args_null`. План/аудит: `plan_print_fix_ticket_2026-12-02.md`, `audit_plan_print_fix_ticket_2026-12-02.md` |
| A9 | исправлено (шаг 6, 02.12) | `printer_dims`: дефолтный DEVMODE + `CreateDCW(L"WINSPOOL")` + `GetDeviceCaps` → page/imageable в DIP, A4-фолбэк с WARN; layout и ticket из одного дефолта. План/аудит: `plan_print_fix_direct_geom_2026-12-02.md`, `audit_plan_print_fix_direct_geom_2026-12-02.md` |
| A10 | исправлено (шаг 6, 02.12) | таймаут relayout возвращает NULL, `Paginate` отвечает E_FAIL вместо печати старой геометрии |
| A11 | исправлено (шаг 7, 02.12) | `win_log`: рекурсивная критическая секция (`INIT_ONCE`) вокруг записи/ротации/закрытия, флаг `g_closed` отбрасывает логи после shutdown, crash-filter `fflush` под локом; `g_level` — volatile. План/аудит: `plan_print_fix_shared_state_2026-12-02.md`, `audit_plan_print_fix_shared_state_2026-12-02.md` |
| A12 | исправлено (шаг 7, 02.12) | `MakeDocument`/`MakePage` держат `work_mutex` на spans+paint; порядок work_mutex → machine-lock, обратного нет; комментарии обновлены |
| A20 | исправлено (шаг 7, 02.12) | `s_dw_mutex` вокруг `brd_dw_factory_create/release` (refcount + создание/Release) |
| A13 | исправлено (шаг 2) | `preview.Reset()` перенесён под `layout_mutex`; гонка `msg_wnd` снята `std::atomic<HWND>` |
| A16 | исправлено (шаг 8, 02.12) | геометрия считается в float и клампится до приведения; UB при малом imageable снят. План/аудит: `plan_print_fix_p3_2026-12-02.md`, `audit_plan_print_fix_p3_2026-12-02.md` |
| A17 | исправлено (шаг 8, 02.12) | клон получает `geom.tab_size` до wrap/lex; тест `test_brd_print/CloneUsesGeomTabSize` (`"ab\t"`, tab 8 → `end_cell == 8`) |
| A18 | исправлено (шаг 8, 02.12) | `rt`/`dc`/`render` объявлены до `try` и освобождаются в catch (OOM-путь) |
| A19 | частично (шаги 8-9, 02.12) | шаг 8: удалён сломанный `HR_OK`; комментарий `win_print_spans.h`; `doc_basename` (`\` и `/`); `RoInitialize` проверяет любые FAILED. Шаг 9: CLI `--encoding <name>` (MRU не читается осознанно) и idle-timeout 15 мин вместо 5-мин cap. Приняты без кода: `-`-значения CLI, relayout-версия. План/аудит шага 9: `plan_print_fix_cli_encoding_idle_2026-12-02.md`, `audit_plan_print_fix_cli_encoding_idle_2026-12-02.md` |
| A14 | открыто (приёмка) | preview с `CustomPageRanges` — поведение системного UI не подтверждено пробой; чек-лист `docs/notes/checklist_print_ranges_2026-12-02.md` |
| A15 | открыто | автотесты frontend/direct — бэклог (headless-ядро сеанса) |

Проверки шага 1: Debug-сборка, `test.bat fast` 58/58, `test_brd_print`
15/15 (включая новый кейс). Шага 2: Debug-сборка, `test.bat fast` 58/58,
`test_session_win32` и `test_brd_print` — зелёные. Шага 3: Debug,
`test_print_win32` 16/16 (новый кейс стабилен на трёх прогонах),
fast 58/58. Шага 4: Debug (полная сборка exe временно блокирована
запущенным `bred4.exe` — LNK1168; тестовые цели собраны), `test_print_win32`
16/16, fast 58/58. Шага 5: полная Debug-сборка (exe освобождён),
`test_print_win32` 16/16, fast 58/58. Шага 6: Debug, `test_print_win32`
16/16, fast 58/58; ручной `--out`/принтер (размер листа = дефолт
принтера) — в приёмку. Шага 7: Debug, `test_print_win32` 16/16,
`test_render_win32`/`test_session_win32`/`test_brd_print` зелёные,
fast 58/58. Шага 8: полный гейт `gate.bat` — 59/59 + perf 3/3;
`test_brd_print` 16/16 (новый кейс A17), `test_print_win32` 16/16.
Шага 9: Debug, `test_cli_win32` 18/18 (кейс `EncodingFlag`),
`test_print_win32` 16/16, fast 58/58; гейт — в конце шага.
Шага 10 (A21): Debug, `test_print_win32` 16/16, fast 58/58; ручная
приёмка снапшот-политики — за автором. План серии:
`docs/notes/plan_print_snapshot_series_2026-12-02.md`; аудит плана:
`docs/notes/audit_plan_print_snapshot_series_2026-12-02.md`.

**Серия 10–15b и GUI-приёмка 02.12.** Финальный `gate.bat`: 59/59 +
perf 3/3. GUI-прогон: снапшот-политика (187 стр., правка во время job
не попала в PDF, `printing the snapshot`, `Submitted`); закрытие
flyout без печати → `Completed(Canceled)`, повторный Ctrl+P сразу;
tid-проба A24 — control-plane UI, data-путь пул (маршалинг не нужен);
Legal на 187-стр. документе — preview/PDF 154 страницы 612×1008 pt,
без `relayout wait timed out`; direct `--out` — exit 0, PDF 4 стр.
Letter, `win_file_write_atomic`. Остаток: pre-start тост/отмена
(GUI-модалка недостижима), системный Cancel во время job, 2-мин idle/
60-мин backstop, чек-лист диапазонов (A14), A15; Release/Asan — по
указанию автора.
