## 2026-12-08 — S5 mac: общий snapshot, main-thread, честный abort

**Baseline.** После pull'а (`6ea9501`→`2fcf80b`) — полная пересборка (`clean.sh` + `build.sh Debug`). Debug `ctest -LE perf` **68/68** + strict perf, DebugAsan **56/56** (в handoff ожидались 64 и 52 — счётчики выросли ещё на предыдущих этапах, все зелёные). `test_brd_print` 37/37, `test_brd_snapshot` 9/9, `test_brd_soak` 1/1, `test_print_mac` ok; core-API `create_snapshot`/`measure`/`retain`/`release` на Apple clang собирается и линкуется (в т.ч. из Swift).

**F11 (`0ac2e0a`).** `precondition(Thread.isMainThread)` в `PrintJob.update/destroy`, `PrintView.sync`, `PrintController` (входы, `didRun`, `apply`); перед `runModal` — `precondition(!operation.canSpawnSeparateThread)`. Теперь безопасность закодирована, а не держится на одном флаге.

**F16 (`b43c961`).** Мёртвая проверка `job.snapshotVersion != doc.content_version` убрана; политика «снапшот по открытию» (Т16/ARCH §13) — строкой лога, без сравнения.

**F4 (`078d9a2`).** `PrintJob` держит один `BrdPrintSnapshot` на job (`brd_print_layout_create_snapshot` в первом `update`); все геометрии — `brd_print_layout_measure` над ним, клон-в-клон ушёл. `destroy()` сначала гасит layout'ы, затем `brd_print_snapshot_release`. Новые тесты: `testSnapshotApi` (два layout'а делят клон, destroy одного не ломает второй, `brd_print_snapshot_version == brd_print_content_version`), `testJobSharesSnapshot` (две геометрии job — один `brd_print_layout_doc`).

**F13/H6–H8 (`bea6c5d`).** Кэш ключуется `BrdPrintGeom` (`columns/rows_per_page/tab_size`), а не округлёнными `imgW/imgH`; LRU-хит перемещается в конец (`testJobLRURefresh` считает relayout'ы — адрес освобождённого layout'а может переиспользоваться); `snapshotVersion` берётся из `brd_print_content_version(layout)`; `destroy()` обнуляет `geometry`; диагностика `print: start/relayout` печатает `columns×rows` с реальным `tab` (`PrintPageGeometry.description(tabSize:)`); второй `update` для `operation.printInfo` проверяется, при отказе — ошибка и teardown, кадр и лог — от финальной геометрии (H7).

**F12 (`63a8d11`).** `abort()` реально освобождает job и флаг занятости; поздний `didRun` сверяет `NSPrintOperation` по идентичности (не тронет новую сессию), `deinit` контроллера — запасной владелец. `NSPrintOperation` **не имеет API отмены** — sheet принадлежит AppKit; после abort `PrintView.sync` возвращает false, draw пустой.

**Гейты.** Debug 68/68 + strict perf, DebugAsan 56/56, `test_print_mac` 137 ok. Утечки: `leaks --atExit --` на этой машине «not debuggable» (виден только счётчик) — `test_print_mac` 450/74 448 Б идентично базе до S5 (собрана отдельным worktree `2fcf80b`), `test_render_mac` 0; регресса нет. Release не запускался (по указанию автора). Не закрыто: GUI-приёмка mac (лист/превью/PDF, тёмная тема, Split, `flo exit: 0`) в прежнем объёме, физический принтер Q10; spans-кэш `(layout,page)` из плана S5 — не делался (perf, вне handoff).
## 2026-12-08 — Живая приёмка mac-печати после S5

**Условия.** `open -n build/bred4.app --args assets/acceptance/print_wrap_pages.txt`, шрифт 18 pt (пользовательская настройка; при 13 pt документ даёт 5 страниц — baseline 03.12 снят при 18), `Dummy_PDF_Printer`, A4, тема System. Настройки и MRU бэкапились в `/tmp` и восстановлены после выхода (тема возвращена в System, шрифт 18).

**Панель и данные.** Sheet показывает 10 страниц; range 2–2 → PDF 1 лист A4, footer `2 / 10`, текста первой страницы нет (`pdfinfo`/`pdftotext`). Page Setup → Landscape: панель и PDF 842×595, footer `1 / 10`. Cancel закрывает sheet, повторный Print открывается снова (10 стр.).

**Тема и Split.** View → Appearance → Dark: панель печати тёмная, превью/PDF — белая бумага. Split + Focus Other Pane → печать из второй панели даёт те же 10 страниц.

**Диагностика.** В unified log видны строки S5: `print: relayout 71x49 tab=4`, `print: snapshot policy, edits after open are not printed`, `print: start pages=10 geometry=img 783.0x559.0pt paper 842x595pt columns 72 rows 25 tab 4`; при открытии панели AppKit отдаёт второй `operation.printInfo` с чуть другим imageable (`relayout 74x25`) — лишний relayout по геометрии, страницы те же. После Cancel/PDF — `print: done success=false/true`. Выход — `flo exit: 0 live blocks, 0 bytes`. Временные PDF удалены из `docs/`, рабочее дерево чистое (кроме давнего untracked `docs/mac_end_session.md`). Физический принтер Q10 остаётся непроверенным.
## 2026-12-08 — Spans-кэш превью печати (последний пункт S5-плана)

**Код.** `PrintJob` кэширует спаны одной страницы (`pageSpans(_:)`, поля `spansPage/spansPtr/spansCount`): core `brd_print_page_spans` каждый вызов заново собирает malloc-массив, а панель превью перерисовывает ту же страницу. Кэш сбрасывается, когда `update` меняет текущий layout (и в `destroy`), поэтому страница 1 новой геометрии не получает спаны старой. `PrintPainter.PageContext` теперь несёт `spans/spanCount`; painter их больше не запрашивает и не освобождает — владелец job, для монохрома спаны не запрашиваются. Тестовый `render()` в `test_print_mac` собирает спаны сам (как раньше painter).

**Тест и числа.** `testSpansCache` (120 строк C, 3+ страницы): повторный запрос той же страницы отдаёт тот же указатель; другая страница и смена геометрии пересобирают массив (у узкой страницы меньше строк — другой счётчик). Замер там же: 100 хитов — 0.01 мс против 0.78 мс у 100 прямых `brd_print_page_spans` (~78×, Debug, 120 строк). Debug 68/68, strict perf 2/2; `test_print_mac` — all ok. Коммит `c812c30`.
## 2026-12-08 — Удаление docs/mac_end_session.md

Заметка удалена как superseded: сверенные с SDK факты уже в §2 `plan_mac_end_session_2026-11-30.md`, реализация — `QuitPolicy.swift`/`RecoveryStore.swift`, сводка — `memo/facts-macos.md`. Ссылка «документ-основание» в плане обновлена.

## 2026-12-08 — Перенос work-каталога из Documents

Каталог `work` перенесён с `/Users/gladiator/Documents/work` на `/Users/gladiator/work` (macOS TCC постоянно запрашивал доступ к Documents). `tests/test_session_mac.swift:48` — путь-фикстура обновлён на новый.
**ZCode-хранилища (дополнение к переносу).** Список проектов ZCode живёт не в `setting.json`, а в двух базах: `~/.zcode/v2/tasks-index.sqlite` (`project_roots.root_path`, `tasks.workspace_key` — ключ равен пути!, `task_group_admissions`, `task_group_view_node_orders` — node_key это JSON `["путь","id"]`) и `~/.zcode/cli/db/db.sqlite` (`session.directory/path/owner_project_path` + слаг-форма project_id `proj_users-gladiator-<путь-через-дефисы>`, permission-правила в `local_setting`). Редактировать файлы на ходу бесполезно — приложение держит их в памяти и перезаписывает; править базы только при закрытом ZCode. При рассинхроне ключей сессий падает `project.session-lineage-invalid`. Рабочий скрипт сохранён: `~/.zcode/tmp/fix-zcode-paths.sh`.
