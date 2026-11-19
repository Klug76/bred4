# Журнал: macOS (bred4)

Только записи этой машины; новые — в конец файла.
Предыдущий журнал (до 19.11.2026) — `archive/memo-log-macos-2026-11-19.md`.

## 2026-11-19 — M9.6: NSTextInputClient, IME и клавиатура

**Композиция.** Новый `EditState+Composition.swift`: marked text — реальный текст документа в одной undo-группе; `setMarkedText` (первый вызов открывает `openGroup` с pre-snapshot, удаляет stream-выделение, материализует виртуальный паддинг), обновления заменяют диапазон в той же группе, `commitMarkedText`/`unmarkText`/`cancelMarkedText`; BLOCK схлопывается в каретку. Вложенные команды `EditState` (`insertNewline` и др.) закрывают внешнюю группу, поэтому состав вставляется низкоуровневым `composeInsert` (`brd_doc_insert_external_bytes`, `brd_doc_enter`, Tab → пробелы до стопа). Отмена состава оставляет нетто-нулевую запись истории — известное ограничение.

**Input client.** `EditView` реализует `NSTextInputClient` (insertText/setMarkedText/unmarkText/hasMarkedText/markedRange/selectedRange/attributedSubstring/validAttributesForMarkedText/firstRect/characterIndex/doCommand). Координатное пространство — байтовые смещения документа с якорным кэшем строк (`byteOffset`/`bytePosition`/`substring`, EOL LF/CR/CRLF, кап 4 КиБ); `firstRect` отдаёт кандидатное окно IME в экранных координатах. `keyDown`: F8 и Command/Control-аккорды приоритетнее IME (с предварительным `unmarkText`), при активном составе всё уходит в `interpretKeyEvents`, без состава прямые Windows-биндинги навигации/правки сохраняются; обычный ввод, раскладки, dead keys и Option-альтернативы идут через системный input context. `Esc` отменяет состав или снимает выделение, окно не закрывает; `⌥Delete`/`⌥Fn+Delete` удаляют слово (`deleteWordBackward/Forward`, `clearSelection`). Commit-точки: mouseDown, меню Edit, F8, `resignFirstResponder`, AppController (save/saveAs/confirm/find/settings/split).

**Рендер и wrap.** `PaintRow.cellBase` + `markedCell0/1`; `RowPainter` вычитает `cellBase` в глифах, EOL-марках и зигзагах и рисует подчёркивание marked-текста. Попутно исправлен дефект M9.4b: wrap-продолжения рисовались со сдвигом на `start_cell` (кластеры слайса line-absolute, painter не перебазировал) — глифы/EOL/зигзаги теперь начинаются от левого края текстовой области. Документ — `docs/keys_mac.md` (mac-биндинги и соответствие Windows).

**Проверка.** После stale-инкремента Swift (тест ссылался на старый memberwise-init `PaintRow`) — clean build без предупреждений; `ctest -LE perf` — 40/40. Новые тесты: композиция (вставка/замена/commit/cancel/равный текст/мультистрочный/виртуальная каретка/BLOCK/одна undo-запись/восстановление выделения), байтовые координаты (LF/CRLF/кириллица/round-trip/substring), word delete; пиксельно — wrap-продолжение от левой границы и marked-подчёркивание. GUI-приёмка не запускалась — нужно отдельное разрешение автора.

**Осталось.** GUI-приёмка M9.6, затем M9.7 (monkey-перенос, швы `mac_edit_debug_*`, численные рендер-тесты, CI build-job) и M9.8. Коммит `e858082`.
## 2026-11-19 — GUI-приёмка M9.6 и активация input context

**Стенд.** Временный `.app` `com.bred4.accept.m96` (копия `build/bred4_mac`), `sample.txt`; `settings.ini`/`mru.ini` сохранены в `/tmp/m96-accept/backup` и восстановлены после прогона (diff чистый). Активная раскладка — RussianWin, IME в системе нет (включены ABC, RussianWin, CharacterPaletteIM).

**Проверено.** Ввод ASCII и кириллицы через `interpretKeyEvents`/`insertText` («Xпривет hello world», статус `Ln/Col` корректен); `⌥E` в русской раскладке даёт `ў` (Option-альтернатива), `⌥8` в первой сборке — `•`; Esc после `⌘A` снимает выделение, документ не заменяется; `⌥Delete` удаляет слово (`ў тест` → `ў `); `⌘Z` отменяет ввод; `⌘A`/`⌘C` копируют документ (сверено `pbpaste`/`od`); `⌘Q` с вопросом о сохранении и «Don’t Save» закрывает приложение, `pgrep -fl bred4_mac` пуст, файл на диске не изменён.

**Найдено и исправлено.** `NSTextInputContext` не активировался при получении фокуса: `interpretKeyEvents` работал по key-binding пути, а Cocoa Text Input требует активированного контекста («communicates primarily with the client of the activated input context»). Добавлены `inputContext?.activate()` в `becomeFirstResponder`, `deactivate()` в `resignFirstResponder` и `invalidateCharacterCoordinates()` в `afterCommand`; коммит `e348e9e`. После фикса сборка и `ctest -LE perf` — 40/40.

**Ограничение приёмки.** Dead keys живьём не проверить: активна RussianWin без dead keys, CUA не переключает input source (Ctrl+Shift через Karabiner не срабатывает на синтетические события, input-меню в строке меню нет), японского/китайского IME в системе нет. Механика marked text покрыта headless-тестами; при случае проверить на раскладке ABC/IME.

**Итог.** M9.6 закрыт: clean build, 40/40, GUI-приёмка пройдена с указанным ограничением. Коммит фикса `e348e9e`.

## 2026-11-19 — M9.7: швы, скрытый view, monkey и численные тесты

**Швы.** `EditView+Debug.swift`: фокус без окна (`debugFocusOverride`), виртуальное время (`debugAdvanceMs` — scan/blink/seal без запуска run loop), клавиши без `NSEvent` (`KeyStroke` + общий `handleKey`; `keyDown` сохранён), клики/драг/колесо/зум в клетках, установка stream/BLOCK/каретки, wrap/vspace, paste через fake-буфер, чтение `BrdView`/wrap/viewport. `mouseDown`/`mouseDragged`/`scrollWheel` расщеплены на NSEvent-обёртку и `perform*`. `⌃`+колесо — зум (было обещано в `keys_mac.md`, но не реализовано).

**Скрытый view.** `EditView`, `EditView+Debug`, `StatusBarView` добавлены в `bred4_add_test_mac`. Новый `test_view_mac` создаёт view без `NSApplication` и без окна (проверено — AppKit-вью работает headless), гоняет клавиши/Esc/Cmd-аккорды, клики/shift/option-drag, колесо/зум, resize, wrap/vspace и виртуальное время (seal undo разделяет прогоны, lex/diag-сканы завершаются, битый JSON даёт diagnostic).

**Monkey.** `tests/test_monkey_mac.swift` — Swift-перенос оп-стрима: xorshift RNG, цепочки base/BLOCK/split, ввод ASCII/кириллицы/катаканы/CJK/emoji, Enter/Tab, Backspace/Delete/word-delete, движение, клики/колесо, stream/BLOCK, paste с отступами, undo/redo, overwrite, vspace, wrap, zoom, resize; split — две панели с fan-out как в `AppController`. Инварианты: каретка/края на границах кластеров, BLOCK без wrap, wrap-раскладка, последняя строка без EOL, `brd_sesc_audit` каждой строки; финал — undo до конца и побайтовое совпадение с загруженным файлом. Env: `BRED4_MONKEY_OPS`, `BRED4_MONKEY_SEED`, `BRED4_MONKEY_CHAIN`, `BRED4_MONKEY_TRACE`.

**Найдено monkey (исправлено).** (1) `overwritePasteStream` продвигал конец замены по длине байтов клипа, а не по кластерам документа — разрезал CJK/эмодзи, оставляя continuation-байты (core abort «invalid internal text»). (2) То же в `columnInsert` для column overwrite-paste. Оба шагают `brd_doc_col_step`. (3) `clampToDocument` после чужой правки не привязывал каретку/края stream-выделения к границам кластеров (соседняя панель могла остаться внутри UTF-8) и превращал BLOCK в stream; теперь `brd_doc_snap_col`, BLOCK клэмпится по строкам/клеткам. Регрессионные тесты в `test_edit_mac` (overwrite-paste stream/column, sibling BLOCK mapping).

**Рендер и policy.** Численная сетка `A你🚀x`: ink каждого кластера в своей клетке, CJK/emoji по 2 клетки, h-scroll slice от левого края, escape → `×` в одной клетке. `check_test_hermetic` сканирует `tests/*.swift` (запрет `NSApplication.shared`, `NSApp.`, окон, `NSScreen`/`CGEvent`/`NSPasteboard`/`NSWorkspace`/`UserDefaults`). `bred4_mac_smoke` без `NSApplication` и в ctest; CI `macos-core` уже собирает Swift-таргеты и гоняет ctest — отдельный job не понадобился.

**Проверка.** Clean build без предупреждений; `ctest -LE perf` — 43/43 (было 40: +`test_view_mac`, +`test_monkey_mac`, +`bred4_mac_smoke`). Monkey stress: 8000 опов seed 12345 и 6000 опов seed 424242 — все три цепочки зелёные. GUI не запускался (этап headless; окна не показываются, clipboard не читается). Коммит `6baa43a`.

## 2026-11-19 — CI: почему macOS core отменялся

**Симптом.** Письма «All jobs were cancelled»; в `gh run list` часть прогонов завершалась failure ровно через 15m02s, у job `conclusion=cancelled`, `steps=[]`, `runner_id=0`, `runner_name=""` — GitHub так и не выдал macOS-раннер и отменил джоб по таймауту очереди.

**Причина.** `macos-core.yml` запускался на каждый push в main, включая Windows-only UI, memo и docs. При серии быстрых пушей (Windows-линия + mac M9.6/M9.7) очередь macOS-джобов приватного репо упиралась в лимит параллельности; хвост ждал раннер >15 минут и отменялся. Сборка и тесты ни при чём: успешные прогоны зелёные, локально 43/43.

**Фикс.** В workflow добавлены `paths` для push и pull_request: `src/platform/mac/**`, `src/core/**`, `src/platform/win32/render/win_edit_glyphs.*` (mac линкует glyph-модуль), `tests/**`, `CMakeLists.txt`, сам workflow; job timeout 30 мин. Windows-only/docs/memo пуши больше не запускают mac CI. `concurrency: cancel-in-progress` намеренно не добавлен: при двух коммитах на этап он генерировал бы новые cancelled-уведомления. Коммит `41de65e`.

## 2026-11-19 — CI: push-триггеры mac CI временно отключены

**Решение автора.** Mac-разработка идёт только на этой машине, тесты гоняются локально; автоматические прогоны на push создавали очередь macOS-раннеров и cancelled-письма. Workflow `macos-core.yml` оставлен, но блоки `push`/`pull_request` закомментированы (path-фильтры сохранены для быстрого восстановления); остался ручной `workflow_dispatch`, job timeout 30 мин сохранён. Включить обратно — раскомментировать блок; коммит `c08e2ea`.

**Проверка.** После пуша `c08e2ea` новый run не создался; очередь пуста, последние прогоны (M9.7: 43/43) зелёные.

**Windows в CI.** `release.yml` запускается только по тегам `v*` и вручную, за всё время — 0 запусков (тегов нет). Он собирает Release MSBuild и гоняет `ctest -L core -LE slow` + `-L policy`; win32-тесты (`fast;win32`) в CI не входят. Windows-линия проверяется локальным `gate.bat`; mac — локальным `cmake --build` + `ctest -LE perf`. Per-push CI на Windows не было и нет.

## 2026-11-19 — Handoff M9.7 и политика CI

**Handoff.** `docs/notes/handoff_mac_m9_7b_2026-11-19.md` — закрывающий снимок сессии: M9.7 (швы `mac_edit_debug_*`, скрытый view, Swift-monkey, численный рендер, hermetic/policy), три реальных фикса по находкам monkey (overwrite-paste stream/column по кластерам, cluster snap после чужой правки), `⌃`+колесо, состояние CI (push/PR mac-триггеры отключены, `workflow_dispatch`; Windows `release.yml` только теги, 0 запусков, win32-тесты не входят), инварианты, M9.8 и backlog, верификация (43/43, monkey stress 8000/6000), коммиты. Коммит `db5784f`.

**Итог.** M9.7 закрыт. Следующий этап — M9.8: `.app` bundle и иконка, меню в native-стиле, перф-гейты, ручная приёмка; для тег-сборки понадобится отдельный workflow. CI включать только осознанно — очередь macOS-раннеров приватного репо чувствительна к частым пушам.

## 2026-11-19 — M9.8 (срез 1): .app bundle, иконка и native-меню

**Bundle.** `bred4_mac` переведён на `MACOSX_BUNDLE`: выход — `build/bred4.app` (`Contents/MacOS/bred4`, `Contents/Resources/bred4.icns`), Info.plist из нового шаблона `src/platform/mac/app/Info.plist.in` (`com.bred4.app`, 0.1.0/1, `LSMinimumSystemVersion` 14.0, `NSHighResolutionCapable`, `NSPrincipalClass`, copyright MIT). Иконка в ресурсах — source-файл таргета с `MACOSX_PACKAGE_LOCATION Resources`. Тестовые таргеты (`bred4_add_test_mac`, `bred4_mac_smoke`) остались plain executable; ctest и policy-тесты не менялись.

**Иконка.** `tools/make_icon_mac.swift` рисует master 1024×1024 (squircle-подложка, страница с загнутым углом, строки, красная закладка с «4» — мотив Win32 `ico1.ico`), собирает iconset и `.icns` через `iconutil`. В репозитории — `res/bred4_1024.png` и `res/bred4.icns`; все 10 размеров проверены обратным `iconutil -c iconset`.

**Меню.** App-меню доведено до native-вида: About bred4, Settings… ⌘,, Services, Hide/Hide Others/Show All, Quit; меню Tools расформировано, `⌘,` по-прежнему открывает Settings. Меню строится в `applicationWillFinishLaunching` (до окна), имя приложения берётся из `CFBundleName`. `docs/keys_mac.md` обновлён.

**CMake-чистка.** Из списка исходников `bred4_add_test_mac` убраны девять продублированных строк `EditState+*`; CRLF файла сохранены.

**Проверка.** Clean build без предупреждений, `plutil -lint` Info.plist OK, структура бандла на месте, `ctest -LE perf` — 43/43. GUI-приёмка (иконка/Finder/About/Services/Hide) — за автором; приложение не запускалось.

**Дальше.** Второй срез M9.8: перф-гейты (аналог bench) и tag-workflow с артефактом `.app`.

## 2026-11-19 — M9.8 (срез 1): GUI-приёмка bundle

**Приёмка.** По разрешению автора запущен `open -n build/bred4.app` (Untitled, файлов не открывалось). CUA подтвердил: окно и статус-бар на месте; app-меню native — About bred4, Settings…, Services с системным содержимым, Hide bred4/Hide Others/Show All, Quit bred4; Settings открывается из app-меню (окно «Settings» с master-чекбоксами и per-extension редактором); About-панель показывает новую иконку, `bred4`, Version 0.1.0 (1) и copyright MIT; в Dock — иконка с красной закладкой «4» и индикатором запуска. Выход через Quit bred4, процесс завершился (pgrep пуст), окно не редактировалось.

**Итог.** Срез упаковки закрыт полностью. Следующий срез M9.8 — перф-гейты (аналог bench) и tag-triggered workflow с артефактом `.app`.

## 2026-11-19 — M9.8 (срез 2): перф-гейты и tag-сборка .app

**Перф-гейты.** `tests/mac_perf.swift` — Swift-аналог `test_timing.h`: `MacPerf.strict()` читает `BRED4_STRICT_TIMING`, `measure`/`median`, `check` печатает `perf <name>: … ms (budget …)` и падает только в strict-режиме. `tests/test_perf_mac.swift` — пять гейтов без окон и системного clipboard: h-scroll мега-строки `sample_minified.js` (offscreen 1920×1280, Retina scale 2, 16 позиций до 1.5M клеток), v-scroll `sample_lang.json` (40 строк × 6 стартов), ввод 120 символов в мега-строку + 200 шагов каретки + undo, paste 64 КиБ + undo, полный lex-скан 2.35 МБ через production-путь `debugAdvanceMs(15)`. CTest: `test_perf_mac` в fast/core печатает baseline; `test_perf_mac_strict` (LABELS perf, strict env, TIMEOUT 300) — блокирующая проверка. Список исходников mac-тестов вынесен в `BRED4_MAC_TEST_SOURCES`.

**Калибровка.** Debug-baseline: hscroll median 10.4 мс (бюджет 100), worst 12.6 (250); vscroll 7.6 (100); typing median 6.0 (30), worst 20.8 (150); caret move 0.01 (10); typing undo 6.0 (300); paste 64 КиБ 13.6 (150); lex 209.5 мс, 1 тик, 10.7 МБ/с (3000). Strict-прогон стабилен: 5/5 по 1.29 с.

**Находка при калибровке.** Первый прогон дал 213 мс на шаг каретки: `debugSetCaretCell(row: 0, cell: 0)` на мега-строке мапится в EOL (весь line-map не строится, `cells = c`), после чего каждый `brd_doc_col_step` идёт `brd_doc_snap_col → brd_cluster_walk` от начала 2.35 МБ. Профиль `sample` подтвердил горячий путь. В Win32 `set_caret_cell`/`col_of_cell` имеют тот же fallback (отказ карты → EOL), это не mac-регресс; тест-фикстура переведена на каретку в начале строки (Home/стрелки вправо), продукт не менялся.

**Версия и CI.** `BRED4_APP_VERSION`/`BRED4_APP_BUILD` — cache-переменные CMake (0.1.0/1), Info.plist собирается из них; проверено переопределением (`9.9.9`/`42` в plist, затем сброс). Новый `.github/workflows/macos-release.yml`: `push` по тегам `v*` и `workflow_dispatch` с версией, Release + Ninja, `ctest -LE perf`, `ditto`-zip `bred4-<version>-macos.zip`, upload-artifact; push-триггеры mac-core не включались. YAML проверен `ruby -ryaml`.

**Release-проверка.** Отдельный `build-release`: сборка 334 шага без предупреждений, `ctest -LE perf` сначала упал на `test_render_mac` — вставка 8500 символов стояла внутри `assert(...)`, а Swift в `-O` не вычисляет автоклоужер, документ оставался пустым. Вызов вынесен из `assert`; Release 44/44, strict perf 0.45 с. Каталог `build-release` удалён.

**Проверка.** Debug 44/44; strict perf 5/5; версия в plist; workflow валиден. Изменений UI нет — приложение не запускалось.

## 2026-11-19 — Фикс: cell-first каретка при неизвестном счёте клеток

**Проблема.** Отказ line-map на мега-строках (`BRD_GRID_LINE_LIMIT=8000`, `BRD_GRID_MARK_CELLS=65536`) — штатный сигнал «счёт неизвестен», но mac-слой трактовал его как «каретка за EOL»: `setCaretCell` подставлял `cells = cell`, а `colOfCellWrapped` превращал `UINT32_MAX` в `line_len`. Клетка 0 на мега-строке уводила каретку в конец, после чего каждый шаг шёл `snap_col → cluster_walk` от начала (213 мс на 2.35 МБ).

**Core.** `brd_grid_col_of_cell` больше не вызывает unbounded `brd_grid_line_cells`: сначала `brd_grid_line_cells_bounded`, затем goal-окно. `line_len` возвращается только при доказанном конце (известный счётчик или последняя запись окна дошла до конца строки), иначе `UINT32_MAX`; контракт описан в `brd_grid.h`. Для известных счётчиков поведение прежнее, Win32-файлы не тронуты.

**Mac.** `colOfCell`/`colOfCellWrapped` → `UInt32?`. `setCaretCell`: известный счётчик — прежние ветки; неизвестный — byteCol, клетка 0 или goal-окно, при неудаче `false` (каретка не двигается), без подстановки EOL. `placeCaret` при nil не двигает каретку; vspace использует `lineCellsBounded`; вертикальные переходы сохраняют колонку при nil; wrap Home/End берут `start_byte`/`end_byte` напрямую; tooltip при nil пуст; IME `characterIndex` отдаёт байтовый offset текущей каретки.

**Тесты.** `test_brd_grid`: `col_of_cell_mega_line_stays_bounded` (окно без whole-line счёта) и `col_of_cell_stale_mega_line_refuses` (end-of-line правка >64 КиБ делает счёт stale; далёкая клетка → `UINT32_MAX`, `line_cells_clusters` не растёт). `test_edit_mac`: `testMegaLineCellFallbacks` (cell 0 → колонка 0 и не virtual, cell 5 → 5, неразрешимая клетка не двигает каретку, byteCol приоритетнее, vspace cell 0 без padding). `test_perf_mac`: гейт `mega_caret` — установка клетки + шаг влево, медиана 0.01 мс (до фикса ~213 мс).

**Проверка.** Debug 44/44; strict perf зелёный (1.5 с); Release-сборка и ctest 44/44, strict perf 0.45 с; `build-release` удалён.

**Осталось.** `lineCells` сохраняет unbounded fallback для edit-путей (clipboard/axis/history) — навигация его больше не использует; Win32 cell-first fallback (`set_caret_cell`) остаётся собственным backlog-пунктом Windows-линии.

## 2026-11-19 — M9.9: backlog-полировка (⌘W, Save As, autoscroll)

**Закрытие через responder chain.** File → Close переведён с target-AppController на `performClose:` (target nil): `⌘W` закрывает key window — Settings и FindPanel закрываются штатно, окно документа остаётся; `closeDocument(_:)` удалён. Dirty-флоу документа не менялся (delegate `windowShouldClose`).

**Save As с кодировкой.** В `NSSavePanel` — аксессуар: popup из `brd_enc_list`/`brd_enc_name` и чекбокс «Write BOM». UTF-16 форсирует BOM и блокирует чекбокс, cp1251/cp866/koi8-r выключают BOM, UTF-8 оставляет выбор. `MacSession.save(to:encoding:bom:)` принимает override, после успешной записи усыновляет path/encoding/bom и пересчитывает язык. Тесты `test_session_mac`: UTF-16LE с BOM → байты FF FE, re-open декодирует текст, сессия усыновляет метаданные; cp1251 → точные байты и сброс BOM.

**Autoscroll.** `EditView` получил направление drag-autoscroll и таймер 0.05 с: при уходе курсора за `[v_scroll, v_scroll+rows)` / `[h_scroll, h_scroll+cells)` viewport сдвигается на строку/клетку за тик, выделение или BLOCK-угол тянется к краю; `mouseUp`/`stopTimers`/смена сессии гасят таймер. В тестах — seam'ы `debugAutoscrollStep`/`debugEndDrag`; `test_view_mac` проверяет, что drag сам по себе не скроллит, два тика двигают viewport и растягивают выделение, drag внутри области скролла не даёт.

**Проверка.** Debug 44/44; strict perf зелёный (1.5 с); Release-сборка и ctest 44/44, strict perf 0.45 с; `build-release` удалён. GUI-приёмка 19.11 (`sample_lang.json`): Settings закрывается через File → Close, документ остаётся; Save As показывает Encoding UTF-8 и Write BOM; autoscroll живьём не подтверждён — CUA-драг короче 50-мс тика, поведение покрыто headless-тестом. Приложение закрыто через Quit, PID не остался.

**Handoff.** `docs/notes/handoff_mac_m9_9_2026-11-19.md` — M9.8 закрыт, M9.9 выполнен, инварианты, остаток backlog (IME-долги, per-type diag tips, split tier-A, unbounded `lineCells` для edit-путей, Win32 cell-first fallback, необкатанный release-workflow, выключенные push-триггеры mac CI).

**Итог.** Mac-линия: мастер-план M9.0–M9.8 закрыт; дальше — только backlog и опциональные живые проверки.

## 2026-11-19 — M9.10: IME-долги 1 (отмена состава, replacementRange)

**Отмена состава.** `cancelMarkedText` теперь закрывает composition-группу, откатывает её через history и удаляет redo-хвост: marked-текст, удалённое при старте выделение и pre-caret возвращаются из `group_pre`-снимка, нетто-нулевой undo-записи не остаётся, отменённый состав не redoable. Если undo не удался — прежнее ручное удаление marked-диапазона как fallback. `compositionMark` запоминает `brd_doc_history_pos` при старте состава.

**Core.** Добавлены `brd_history_discard_redo(pool, h)` (освобождение payload'ов redo-хвоста, `count = pos`, seal верхней записи), `brd_doc_history_pos` и `brd_doc_discard_redo`; контракт — после `end_group`, без открытой группы. Windows-файлы не тронуты.

**replacementRange вне состава.** `EditView.insertText` при валидном replacementRange без состава зовёт `EditState.replaceText(byteRange:with:)`: байтовый диапазон переводится в `(row,col)` через `bytePosition`, удаляется `brd_doc_delete_range` и заменяется через `composeInsert` внутри одной группы. `composeInsert` выбран потому, что newline/Tab-команды `insertText` закрывают внешнюю группу.

**Тесты.** `test_brd_history::DiscardRedoDropsUndoneGroup`; `test_edit_mac::testCompositionCancel` (cancel поверх selectAll возвращает текст и выделение, `canUndo/canRedo == false`; prior edit + cancel — один undo, лишнего шага нет); `test_edit_mac::testReplacementRange` (ASCII, многострочный диапазон, замена с `\n`, undo/redo); `test_view_mac::testReplacementRangeRoute` (маршрутизация и ⌘Z).

**Проверка.** Debug 44/44; strict perf зелёный (1.6 с); Release-сборка и ctest 44/44, strict perf 44/44; `build-release` удалён.

**Handoff.** `docs/notes/handoff_mac_m9_10_2026-11-19.md` — срез, инварианты, остаток (клаузулы IME, live dead keys, replacementRange внутри setMarkedText, per-type diag tips, split tier-A, unbounded `lineCells`, необкатанный release-workflow, выключенные push-триггеры mac CI).

**Итог.** Два верхних IME-долга закрыты headless; живых IME на машине по-прежнему нет.

## 2026-11-19 — Фикс: стрелка влево залипает на флагах в foo4

**Симптом.** В emoji-строке `foo4.txt` (флаги `🇯🇵`, `🇨🇳`, …) каретка на конце флага не двигалась влево: каждая стрелка возвращала её в ту же колонку.

**Причина.** `brd_doc_join_col` (вызывается из `setCaret` после каждого шага) использует контекстно-свободный `brd_cluster_cp_joins_left`: он истинен для любого регионального индикатора, включая ПЕРВЫЙ RI пары. Шаг влево приходил на позицию перед флагом (граница кластера), `join_col` видел RI и сдвигал вперёд на конец пары — ровно туда, откуда пришли. `brd_doc_col_step` сам по себе корректен; залипание создавала пост-обработка `setCaret`.

**Фикс.** `brd_doc_join_col` при срабатывании предиката проверяет `brd_doc_snap_col(doc, row, col) == col`: если точка уже на границе кластера (первый RI флага, изолированная метка в начале строки), она остаётся; вперёд уходит только точка ВНУТРИ кластера (между двумя RI, перед Extend/ZWJ). Для обычного текста предикат не срабатывает — поведение и стоимость прежние.

**Тесты.** `test_brd_doc::JoinColKeepsFlagClusterBoundary` (`a🇯🇵 b`: join_col(1)=1, join_col(5)=9, join_col(9)=9); `test_edit_mac::testEmojiFlagCaret` — шаги влево по `a🇯🇵 b` дают 11→10→9→1→0, а вся emoji-строка `foo4` проходит до 0 строго монотонно. До фикса оба падали на залипании.

**Crosshair.** В mac-версии есть: View → Crosshair, по умолчанию выключен, состояние persist в `settings.ini` (`crosshair=1`), рисуется в `RowPainter` (строка + колонка, alpha 5–6 % — намеренно бледно); пиксельный тест `crosshair row tint` в `test_render_mac`.

**Проверка.** Debug 44/44; strict perf зелёный; Release 44/44; `build-release` удалён.

## 2026-11-19 — Фикс: autoscroll работал только вниз и вправо

**Симптом.** При протяжке мышью за край viewport автоматический скролл срабатывал только вниз и вправо; вверх и влево ничего не происходило.

**Причина.** `performMouseDragged` определял направление по абсолютной строке/клетке из `pointCell`, а `EditGeometry.row`/`cell` клиппят результат `max(0, …)`. Для курсора выше/левее viewport локальная координата отрицательна, но после клиппинга давала ровно `v_scroll`/`h_scroll`, поэтому условия `< top` / `< left` не выполнялись и `dy/dx < 0` не выставлялись. Вниз/вправо координаты положительные и не клиппились.

**Фикс.** `EditGeometry.row`/`cell` получили параметр `clamped` (по умолчанию true, все прежние вызовы не меняются); `performMouseDragged` берёт точку с `clamped: false`. Цель drag'а по-прежнему клампится к крайнему видимому ряду/клетке, так что выделение не уезжает за viewport.

**Тесты.** `test_view_mac::testDragAutoscroll` расширен: вниз (как раньше), вверх из прокрученного viewport, влево на горизонтально прокрученной длинной строке и контрольный случай «drag внутри области не скроллит». До фикса up/left падали.

**Проверка.** Debug 44/44; strict perf зелёный; Release 44/44; `build-release` удалён.

## 2026-11-19 — Анализ split/tier-A pinning и handoff перед подсветкой sh/Swift

**Анализ.** `docs/notes/split_tier_a_pinning_2026-11-19.md` — разбор backlog-пункта «split имеет один range tier-A пиннинга»: tier A/B, direct-mapped row-хранилище (1024 слота + 1 МиБ арена), один `a_pin_first/a_pin_last` в core, eviction-проверка и `republish_rows`. На mac обе панели split живут на одном `BrdDoc`, каждая со своим 15-мс таймером и своим `brd_lex_pin_rows`; последний тик перетирает пин, непиненная панель может временно уйти в tier B и чинится republish'ом; при unsplit вторая `EditView` отсоединяется. На Windows — те же два `HWND`-контрола на одном документе, тот же core и такой же per-pane `lex_step`/`lex_repair_visible`; дополнительно скрытая после unsplit панель (`ShowWindow(SW_HIDE)`) сохраняет doc и таймеры, не гейтится по `IsWindowVisible` и во время активного скана может отбирать пин у видимой панели. Последствия — только подсветка/лишняя работа VM, не данные. План фикса — multi-range pin в core + owner id, снятие пина при detach и гашение скрытой панели на Windows.

**Handoff.** `docs/notes/handoff_mac_m9_11_2026-11-19.md` — состояние после M9.10 и двух багфиксов (RI-флаги, autoscroll во все стороны), инварианты, остаток backlog. Зафиксирована следующая задача — **подсветка sh и Swift** (актуально для mac): `tools/langdefs.py` + `gen_lang_table.py`, tier-A грамматики в `tools/grammars/{sh,swift}` + `manifest.json`/`gen_lex_vm.py` + `gen_lex_vm.py --all`, tier-B в `tools/lexdefs.py` + `gen_lex_tables.py`, новые `BrdLang` только в конец перед `COUNT`, CMake-списки types-файлов, тесты detect/lex/render, ассеты `sample.sh`/`sample.swift`.

**Проверка.** Только документация; код после последних фиксов не менялся, гейты (Debug 44/44, strict perf, Release 44/44) пройдены ранее.
