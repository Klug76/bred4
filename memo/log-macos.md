## 2026-11-26 — T5.3 M8: уборка, диагностика, гейты, закрытие линии

**Ритм.** План и аудит плана: `plan_macos_t5_3_m8_2026-11-26.md`,
`audit_plan_macos_t5_3_m8_2026-11-26.md`. Аудит потребовал: порядка
шагов M8a, маркера сохранения строго после записи, безопасности
OOM-хука, ступенчатого теста пула и объёма правки фактов; базовые
гейты на `HEAD` сняты до правок (Release 55/55, ASan 10/10, `leaks`
0 у пяти бинарей).

**M8a — чистка.** Dirty переехал в документ: удалены
`DocumentDirty`/`dirtyState`/`sharedDirty`/`savedOnce`/`noteSaved`/
`refreshDirty`; `EditState.dirty` — `brd_edit_dirty(doc, false)`,
маркер ставит `MacSession.save` **после** успешной записи (тест
«неудачный save оставляет dirty»), `MacSession.dirty` читает doc,
`AppController.documentDirty` — сессию. Заодно закрыта лакуна аудита
M4: вторая панель при `install` (split после открытия файла)
создавалась без clipboard-бэкенда — теперь обе панели идут через
`MacSession.makePaneState()`. `setVspace` → `brd_edit_set_vspace`
(clamp/reveal в ядре); `clampToDocument` удалён — `brd_view_apply_edit`
уже клампит каретку/выделение, ведёт vspace-клетку и снимает BLOCK;
убраны `axisHome`/`axisEnd`, `openReplaceGroup`, `blockAnchorRow/Cell`,
`debugTotalRows`, `ensureVisible`, `documentPointer`, алиасы
`blockIsAxis()`/`isBlockAxis` и `hasBlockSelection`/`blockActive`
сведены к одному имени. Шапки `EditState`/`EditView` переписаны под
оболочку ядра.

**M8b — диагностика (P4).** `MacLog.swift`: подменяемые sink'и,
OOM-хук (`brd_oom_set_hook`; `brd_oom.h` добавлен в umbrella,
вызов `MacLog.installOomHook()` в `main.swift`) пишет в stderr и
`os_log` (`com.bred4.app`), строка `out of memory: source site N bytes[: detail]`.
`MacSession.close()` считает `flo_live_state` после закрытия doc/file и
до `flo_pool_destroy`: `exitReport` + строка `flo exit: N live blocks,
M bytes[- LEAK]`. Тесты: доставка хука (source/site/bytes/detail и nil),
форматы строк; шесть путей (typing, undo, paste, wrap, composition,
replace) закрывают пул с 0 блоков.

**M8c — гейты.** Debug: `ctest -LE perf` 55/55, `test_edit_mac` 41,
view/find/session/render/monkey all ok, strict perf (typing 5.68/6.20,
paste_64k 12.76, lex 202.8, hscroll 9.97, vscroll 22.17). Release
(`build/Release`, пересобрано): 55/55, strict perf (typing 1.93 медиана
/ 9.72 худший, paste_64k 3.76, lex 66.5 = 33.8 МБ/с, hscroll 3.51,
vscroll 12.78, mega 0.02) — в бюджетах; до M8 было typing 1.64, lex
57.4 — разница в шуме прогона, бюджеты с запасом. ASan (`build/Asan`,
10 C-целей: edit_state, tty_app, doc, history, view, view_persist, wrap,
save, search, sesc): 10/10. `leaks --atExit`: 0 утечек у edit, find,
session, view, render, monkey.

**M8d — документы.** `ARCHITECTURE.md`: раздел «Общее ядро правки и
платформенные оболочки» (viewport-конвенции, ноты/fan-out, wrap-нота,
persist/dirty, find, сессии), mac-раскладка и строка tty, гейты
mac-линии в разделе тестов. `memo/facts-macos.md`: блок M9.x
(история и описания снесённых машин) заменён фактами T5.3; 80.7→61.9 КБ;
проверка — снесённые имена встречаются только в пункте «Снесено в
T5.3». `memo/facts-common.md`: пункт T5.3 с изменениями общего ядра и
списком для Windows. Журнал ротирован в
`archive/memo-log-macos-2026-11-26.md`.

**Windows (вне этой машины).** T5.3 менял общее ядро: `max_scroll_h`
учитывает каретку BLOCK и без vspace; wrap-запись undo/redo
многострочной группы (`es_wrap_rows_ei`); wrap-запись ноты транзакции —
цепочка шагов; каретка после block delete/replace — на активной строке;
аддитивно `BLOCK_PAGE_UP/DOWN`, `brd_edit_block_insert`,
`brd_edit_sel_snap/restore`. Нужен `MSYS_NO_PATHCONV=1 cmd /c gate.bat`;
подозреваемые кейсы — `test_edit_win32` Block*/Axis*/Wrap*Undo*,
monkey block/split.

**M8e — живая приёмка (разрешена автором, ограниченный CUA-smoke).**
Release-бандл открыл фикстур (ASCII/кириллица/CJK/emoji): строки,
номера, EOL-маркеры и статус `Ln/Col`, `U+XXXX`, `UTF-8`, `LF` верны.
Печать «SMOKE », три Right, Backspace, ввод `ZЖ` — текст, каретка и
статус совпали; View → Word Wrap свернул 120-символьную строку в три
visual-строки (h_scroll сброшен, номер только на первой); View → Split
дал вторую панель с вида первой (та же каретка/скролл/wrap), ввод в
активной панели синхронизировался с соседней; File → Close с правками
показал sheet Save/Cancel/Don’t Save, «Don’t Save» закрыл окно и
приложение, фикстур на диске не изменился. Итог пула виден в unified
log: `flo exit: 0 live blocks, 0 bytes`.

**Находка приёмки.** Чистое закрытие писалось `logger.info`, а
info-записи не переживают процесс — в `log show` строки не было;
переведено на `.notice` (утечка остаётся `.fault`), Release пересобран.
Второй грабль: в zsh `log` — встроенная math-функция, unified log
читать только `/usr/bin/log`. Ограничение CUA на этой машине
подтверждено: модификаторные аккорды и часть пунктов меню ненадёжны —
clipboard/IME/меню живьём не проверялись (покрыты тестами).

**Осталось.** Windows-прогон `gate.bat` (общее ядро менялось);
кандидаты T5.4: upstream `setCaretCell`-фолбэка в core, общий
clipboard-хелпер (P3), `BRED4_ASAN` для не-MSVC, зависимость
Swift-`.o` от core-заголовков.

## 2026-11-27 — файловые ошибки на mac: NSError → BrdFileErrorKind → причина в alert

**Срез** по handoff win-линии `docs/notes/handoff_mac_file_errors_2026-11-27.md` (W10 + share mode): mac подключает общий классификатор `BrdFileErrorKind` и перестаёт показывать общие alert'ы. Сначала rebase локального `main` поверх origin (6 mac-коммитов закрытия T5.3 поверх 14 win-коммитов, без конфликтов; push f314119..e7736ad), сборка Debug и зелёный базлайн `ctest -LE perf` 55/55.

**Правки.** `bridging/bred4core.h` — `#include "core/brd_file_error.h"`; новый `src/platform/mac/io/FileErrors.swift` — единственное место NSError→`BrdFileErrorKind` (сначала underlying POSIX errno, затем домен самого NSError: NSPOSIX → NSCocoa → OTHER; направление writing влияет на фолбэк EIO/unknown), тексты причин дословно win-тосты из `win_file_io.c`, unknown → `system error <N>` по errno/Cocoa-коду; `DocLoader.load` стал `throws -> Loaded` (core-сбои мапятся на errno: EFBIG/EIO/ENOMEM), `MacSession` получил `openChecked`/`saveChecked` throws с совместимыми обёртками `open`/`save` (тесты не тронуты), `AppController` — 4 точки (аргумент запуска, NSOpenPanel, MRU, write/save) через хелпер `showFileError`: lead не меняется, причина — в `informativeText`.

**Ловушки/нюансы.** Правка umbrella-заголовка → `find build -name '*.swift.o' -delete` перед пересборкой. Константа `NSFileWriteNoSuchFileError` (641) не импортируется в Swift — числовой литерал с именем в комментарии (единственная из таблицы). Политика `fs_policy_mac` не задета: FileErrors без FS-токенов. Ожидание «untitled dirty» в новом тесте было неверным — чистый новый документ не dirty; проверка стала осмысленной (правка до неудачного save).

**Тесты/гейт.** Новый `tests/test_file_errors_mac` (`bred4_add_test_mac`): sweep маппера (posix×17, cocoa×9, underlying-errno-приоритет), missing → NOT_FOUND, каталог → IS_DIRECTORY, save в dir 0555 → ACCESS_DENIED (+path/dirty не тронуты), unknown-домен → OTHER/`system error 12345`; головной тест `flo exit: 0`. Гейт Debug `ctest -LE perf` 56/56; `git ls-files --eol` — без переворотов (Serena — только CRLF-файлы). Дежурное в `facts-macos.md` обновлено (файловый контур, гейты). **Живая приёмка alert'ов (28.11, с разрешения автора).** Debug-бандл: аргумент запуска с несуществующим файлом → alert `Could not open “bred4-accept-missing.txt”.` + причина `file not found`; с каталогом → `Could not open “bred4-accept-dir”.` + `the path is a directory` — оба текста сверены автором по скриншоту/экрану. Механика потока проверена CUA: OK закрывает alert, приложение продолжает с Untitled, Quit штатный, unified log — `flo exit: 0 live blocks, 0 bytes`. Нюанс приёмки: alert, открытый до завершения активации приложения, AX-видим, но пиксели не отрисовываются (CUA `unrendered`, `screencapture` без TCC даёт чёрный кадр) — текст сверялся визуально автором; `open --args` при повторном запуске сразу после quit один раз не передал argv — пересоздать запуск через `open -a`. Save-ветка (ACCESS_DENIED при записи в dir 0555) живьём не показывалась — диалог Save As требует меню-аккордов, которых CUA на этой машине не доставляет; покрыта тестом `test_file_errors_mac`.

## 2026-11-28 — tty: причины файловых ошибок через BrdFileErrorKind

**Мотивация.** После mac-среза tty остался с locale-зависимой причиной: `session_set_error` и два settings-сообщения показывали `strerror(err)`, а `strerror` локализуется по LC_MESSAGES — на русской локали причина была бы русской. Win сознательно держит фиксированные английские фразы (отказ от `FormatMessageW`), mac их повторяет; handoff `handoff_mac_file_errors_2026-11-27.md` §5 называл переход tty «опциональным мини-срезом» — автор выбрал вариант «мини-срез tty-only» (таблица текстов остаётся третьей копией, дедупликация через core — отдельный архитектурный кандидат: core намеренно не несёт UI-текст).

**Правки.** Новый `src/platform/tty/tty_file_error.{c,h}`: `tty_file_error_kind(err, writing)` — POSIX errno→`BrdFileErrorKind` (зеркало Swift-маппера; направление нужно только для EIO), `tty_file_error_text(kind)` — фразы win-тостов; включён в `BRED4_TTY_SOURCES` (оба OBJECT-набора). `tty_session.c`: `file_reason()` + переписанный `session_set_error(a, what, path, err, writing)` — win-формат W10 `Cannot open file (file not found): путь`, причина больше не может спрятаться за длинным путём; `strerror` из tty удалён полностью (включая settings-сайты в `tty_session_commit_settings`). Обрезка длинного пути: `room = cap − leadlen − 3` (… — 3 байта).

**Тесты/гейт.** `test_tty_file_io`: `TtyFileError.KindMap` (19 маппингов, включая EIO по направлению и OTHER для 999999) и `TtyFileError.TextParity` (9 фраз + NULL у OTHER); `test_tty_app`: пин фразы `file not found` в open-тосте, `LongErrorPathKeepsReason` переключён со strerror-строки «No such file or directory» на фиксированную фразу (это и есть фикс локали). Гейт Debug `ctest -LE perf` 56/56; `fs_policy_tty` проходит (модуль без FS-токенов). Дежурное в `facts-macos.md` актуализировано (формат тоста). Полезный шов для следующих срезов: `tty_file_error_kind/text` — готовая C-сторона, если захотим унифицировать теги в логах.

## 2026-11-28 — сборка: Swift-.o пересобирается при правке core-заголовков

**Ловушка снята.** swiftc в Ninja-правиле CMake не эмитит зависимости заголовков: правка core-заголовка, читаемого Swift (`brd_doc.h` и др.), оставляла stale `*.swift.o` → layout-mismatch и `SIGTRAP` в тестах (21.11), лечение было ручным `find build -name '*.swift.o' -delete` (наступили снова 27.11 в срезе file errors). Фикс: в `CMakeLists.txt` внутри `if (BRED4_MAC_SWIFT)` появился witness — `add_custom_command(OUTPUT build/core_headers.stamp)` с `DEPENDS` на `file(GLOB)` всех core/lex/diag/bridging заголовков и modulemap; команда при срабатывании роняет все `*.swift.o` и ставит штамп; `bred4_swift_header_witness` подключён через `add_dependencies` к `bred4_mac`, `bred4_mac_smoke` и всем `bred4_add_test_mac`-таргетам. Без изменения заголовков witness — no-op, инкрементальность сохранена.

**Проверка эмпирически:** `touch src/core/brd_file_error.h` → `ninja` выдаёт `[1/16] Core headers changed: dropping Swift objects` и Swift-цели пересобираются (235 `.swift.o` восстановлены); сразу же — `ninja: no work to do`. Нюанс: GLOB читается на конфигурации — новый core-заголовок требует реконфигурации (в обычном цикле она и так происходит при правке CMakeLists; если добавить заголовок без правки CMake — сделать `cmake -S . -B build`). Дежурный факт в `facts-macos.md` переписан (было «лечение разовое…», теперь описание witness).

**Последствия.** Кандидат T5.4 «зависимость Swift-.o от core-заголовков» закрыт. Ручная команда find-delete больше не нужна и не должна использоваться (witness покрывает всё, включая modulemap). Первый билд после реконфигурации с изменённым заголовком стоит полный Swift-пересбор — это и есть корректное поведение.

## 2026-11-28 — сборка: инвалидация Swift-.o перенесена в build.sh; canCopy в core

**Доработка среза про swift.o: witness оказался гонким, заменён хуком в build.sh.** Witness-таргет в CMakeLists удалял `*.swift.o` посреди сборки Ninja — у таргетов с пропущенным компил-эджем, но запланированным линком (`bred4_mac_smoke`), линк падал «no such file main.swift.o». Вариант с `OBJECT_DEPENDS` на .swift-исходниках проверен эмпирически: Ninja-правило Swift их не хонорит (touch заголовка → 0 пересборок); swiftc депфайлы при plain `-c` не эмитит, правило CMake их не читает — план-тайм-инъекции из CMakeLists в принципе нет. Финальная механика: `build.sh` между configure и build сравнивает заголовки `src/core/**` + `src/platform/mac/bridging` (включая modulemap) со штампом `<dir>/.core_headers.stamp` и, при изменении, удаляет все `*.swift.o` **до** запуска Ninja — компил-эджи планируются уже с отсутствующими объектами, гонки нет. CMakeLists откачен к исходному. Проверено: touch → `dropped 235 Swift objects` + пересборка; без изменений — инкрементальная. Ограничение: прямой `cmake --build`/`ninja` мимо build.sh не защищён (документировано в факте). Выяснен побочный артефакт первой проверки: сборка сразу после полного дропа не всегда дочерчивала — повторный `build.sh` завершал хвост; следить при таких прогонах (окончание — только по `build.sh: ok`).

**canCopy перенесён в core** (кандидат T5.4): `brd_edit_can_copy(const BrdEditState*)` в `brd_edit_state.{c,h}` рядом с `brd_edit_copy` — has_selection, для BLOCK — `blk_c1 > blk_c0`; Swift-дубль в `EditState.swift` сведён к мосту `var canCopy: Bool { brd_edit_can_copy(core) }` (вызыватели `EditView.performCopy/performCut` и `validateMenuItem` не тронуты). Нюанс, всплывший тестом: ветка «пустой stream-selection» в старом Swift была мёртвым кодом — `brd_view_set_stream` с равными концами снимает selection, так что таких состояний через API не бывает; тест `CanCopyGates` покрывает: нет selection → false, stream → true, BLOCK нулевой ширины → false, BLOCK с колонками → true. Гейт Debug `ctest -LE perf` 56/56; Linux CI (core) зелёный на предыдущих пушах. Дежурный факт про swift.o переписан под build.sh-механику.

## 2026-11-28 — сценарный replay-тест правок: git-история как оракул

**Срез** по плану `docs/notes/plan_edit_replay_2026-11-28.md` (аудит швов выполнен до реализации — в план внесён). Новый `test_edit_replay` проигрывает над `brd_edit_state` скрипты операций, восстановленные из реальной git-истории файлов, и после каждого шага требует байт-точного совпадения с следующей ревизией (`brd_doc_serialize`, UTF-8, `EOL_NONE`), на однооперационных шагах — undo/redo-раундтрип (undo == предыдущая ревизия, redo == текущая). Корпус чек-инится в `tests/test_edit_replay_data.c` (генератор `tools/gen_edit_replay.py`: line-diff → ops, `--from-sha`/`--revs`/`--max-hunk-lines`), рантайм теста git/FS не читает; `test_hermetic` получил исключение для файла данных (токены в строковых литералах — данные).

**Конвенции, которые зафиксировал spike** (5 синтетических кейсов): paste поверх selection — одна транзакция (undo возвращает ровно предыдущую ревизию); все вставленные переносы получают `doc->paste_eol` — первый EOL загруженного файла (стиль EOL вставляемого текста нормализуется) → корпус только из файлов с однородным EOL; EOF-селекшен/каретка — сентинел `row=-1`, резолвится в интерпретаторе через живой `line_count` (передавать -1 в core нельзя — `brd_edit_set_caret` клампит в строку 0); байтовые колонки корректны на UTF-8; `set_stream` с равными концами снимает selection (пустых выделений в скриптах не бывает).

**Два бага генератора, пойманные реальным корпусом** (4 кейса / 22 шага: tty_session с окна 629f5f7, win_file_io CRLF, brd_search, ARCHITECTURE.md кириллица-CRLF): (1) чанк-разбивка строковых литералов резала двухсимвольные эскейпы → «missing terminating '\"'» — токен-наполнение чанков; (2) тест EOF (`si2 >= len(base_lines)`) сравнивал дельта-сдвинутую координату с исходным счётчиком строк — при delta>0 EOF детектился раньше, и хвостовые группы вставлялись мимо конца файла (документ «терял» начало). Правило: EOF — свойство исходных координат (`i2 == len(base_lines)`), сентинел всегда резолвится живым line_count. После фиксов — все 22 шага байт-точны.

**Гейт**: Debug `ctest -LE perf` **57/57** (+1 тест); Linux CI диспетчеризован после пуша. Дежурное — в `facts-common.md` (конвенции + команда пополнения корпуса). Что это даёт: единственный точный оракул на реалистичных траекториях правок (monkey проверяет только инварианты); пополнение корпуса — одна команда генератора. Замечено в пути: es-харнесс интерпретатора дублирует часть `test_edit_state` (осознанно, ~60 строк).

## 2026-11-30 — mac-приёмка replay-корпуса после win-фикса C4125

**Handoff `docs/notes/handoff_scenario_test_search_2026-11-30.md` исполнен на mac-линии.** `git pull` забрал фикс генератора (разрыв строкового литерала после октал-эскейпа перед цифрой) и перегенерированный корпус (`fda90ee`); `git status` чистый — незакоммиченных правок replay-теста на mac не было, доезжать/сбрасывать нечего.

**Гейт mac-линии**: инкрементальная `./build.sh Debug` пересобрала только `test_edit_replay_data.c.o` и слинковала тест; `ctest -R test_edit_replay` зелёный (все 22 шага байт-точны), полный `ctest -LE perf` — **57/57**, поведение перегенерированного корпуса не изменилось (ожидание handoff §4 подтвердилось). Win-гейт replay-теста закрыт на Windows-стороне; mac-гейт — этим прогоном.

**Идея из handoff §2.3** (расширение корпуса INSERT/CUT + кейс однострочных диффов, чтобы словарь ops не был шире фактического покрытия) — зафиксирована как кандидат на будущее, срезом не была.

## 2026-11-30 — replay-корпус: INSERT/CUT задействованы, 8 кейсов / 43 шага

**Intra-line уточнение генератора** (`tools/gen_edit_replay.py`, handoff §2.3): замена одной строки расщепляется по общему байтовому префиксу/суффиксу — добавка идёт через INSERT при typing-безопасности (валидный UTF-8, байты ≥ 0x20, ≠ 0x7F: `brd_edit_text` бросает control-байты и чинит невалидный UTF-8 в U+FFFD), иначе CARET+PASTE (сырые байты, тоже байт-точен); удалённая фраза — SELECT+DELETE_SEL; удалённая одна строка — SELECT+CUT, многострочное удаление — SELECT+DELETE_SEL. Граница расщепления — кластер-безопасная: `brd_edit_set_caret` снапит каретку через `join_col`, поэтому extend/ZWJ/ZWNJ/VS не разрываются, RI-пары и Hangul-jamo дают фолбэк SELECT+PASTE целой строки. Мёртвый импорт `re` и устаревший docstring (`--last`) убраны, генератор печатает гистограмму ops.

**Соседний шаг стал самостоятельной undo-группой**: интерпретатор вызывает `brd_doc_undo_seal` после ops шага. Без этого смежные однотипные мутации на той же строке коалесцируют (`brd_history.c`: INSERT при смежной колонке, DELETE_FWD при той же колонке, верх не запечатан — каретка/селекшн историю не запечатывают), и undo_check вернул бы не ту ревизию. На текущем корпусе латентно (одиночный DELETE_SEL не соседствовал с однотипной мутацией), на INSERT-корпусе — гарантированный сбой.

**Корпус**: 4→8 кейсов, 22→43 шага. Новые кейсы: `docs/REQUIREMENTS.md` ←436b63d (5 подряд intra-line 1+1, CRLF-кириллица), `src/platform/tty/tty_app.c` ←629f5f7 (3 построчные вставки), `tools/make_lex_a_golden.py` ←0ca345b (ASCII, вставки+удаление), `src/platform/mac/edit/EditState.swift` ←deb8404 (шаг 0 — одиночный cut, undo_check=1). Якорь добавлен и старым brd_search (`73662e3`)/ARCHITECTURE (`88e71bb`) — их старейшие коммиты, окно не меняется. Гистограмма: caret=80, select=86, paste=143, **insert=17, delete_sel=3, cut=3** — словарь больше не шире корпуса по мутационным op (SELECT_BLOCK/UNDO/REDO остаются фичами харнесса — из line-диффов не выводимы). Существующие кейсы обогатились (−111 строк ops-перекодировки, например ARCHITECTURE шаг 1 получил insert).

**Гейт**: `./build.sh Debug`, `test_edit_replay` 0.66 с — все 43 шага байт-точны с undo/redo-раундтрипами; полный `ctest -LE perf` **57/57**. Win-гейт (MSVC `/WX`) на этой машине не гоняется: эмиттер октал-эскейпов не тронут (C4125-фикс сохранён), но прогнать `gate.bat` при следующем win-проходе — новые литералы INSERT/CUT идут через тот же `c_string`. Команда корпуса обновлена в `facts-common.md`.

## 2026-11-30 — апстрим мега-строчного setCaretCell в core (T5.4)

**Контракт «unknown ≠ EOL» переехал в core.** `brd_edit_set_caret_cell` стал `bool`: `false` = отказ (каретка не тронута), вместо старого `cells = cell` → EOL-parking. Размещение — валидный byte_col (0..len включительно, паритет Swift; `es_backspace` шлёт len) или goal-окно через `col_of_cell`; виртуальная past-EOL ветка — только при доказанном конце счётчиком. Оценка с текущей строки (`caret_cell − caret_voff`) убрана: на неизвестной строке она маскировала отказ виртуальным размещением. Swift `EditState.setCaretCell` (57 строк с ветками A/B/C) сведён к мосту в 3 строки; `resolvedCol` удалён, `lineCellsBounded`/`colOfCell` остаются для hitTest/placeCaret/block. Фолбэки вызывателей: `brd_edit_move` — колонка из arms (вертикальные стрелки на stale-строке сохраняют колонку, не телепортируются в EOL); `es_place_hit` — byte-позиция hit (клик всегда двигает); `es_block_finish` — кламп `es_block_col_of_cell` (=`line_len`, сохраняет поведение осевых пинов `AxisEnterStaleMegaLineSplitsAtEnd`); restore-сайты игнорируют return (байт-размещение уже стоит до cell-уточнения); TTY-клик — no-op при отказе (якорь не перекладывается). Тем самым закрыт и win-backlog «cell-first fallback» — он был тем же core-кодом; осевые клампы к `line_len` в `es_axis_row_insert_span`/`es_axis_split_tab_at` не тронуты (осознанная семантика правки).

**Тест**: `MegaSetCaretCellFallsToEol` (пин старого EOL-fallback, общий для win/mac) переписан в `MegaSetCaretCellRefuses`: отказ на cell 5 000 000 без подсказок (каретка на месте), размещение по byte_col 12345 и по концу (byte_col == len), cell 0 → col 0. Нюанс фикстуры: `es_open` делает `brd_cells_recompute_max` → строка измерима и unknown-путь недостижим; строка делается stale явной правкой. Таб в **конец** строки (col = len, как в win-axis тесте) — гарантированный stale («tab at/after the edit byte» → отказ от пересчёта); таб в mid-line позицию на строке без других табов даёт дешёвый точный delta (префикс по окну + клетка таба, суффикс неизменен) → cells публикуются, строка остаётся измеримой — первый вариант фикстуры с вставкой на col 100 поэтому и не работал (поначалу ошибочно принят за баг `insert_bytes`, расследован до `cells_after_edit`/`cells_apply_edit`, instrumentation снят).

**Гейт**: `./build.sh Debug` (swift.o пересобраны по changed core-заголовку автоматически), полный `ctest -LE perf` **57/57**: `test_edit_state` с новым тестом, `test_edit_mac` (`testMegaLineCellFallbacks` прошёл мост без правок — семантика совпала), `test_perf_mac` (`mega_caret` в бюджете), replay-корпус не задет (каретка ops идёт через `brd_edit_set_caret`). **Win-проход**: `gate.bat` обязателен — общий тест переименован, поведение клика/стрелок на мега-строках меняется (EOL-parking → отказ/фолбэк); EditState.swift — кейс replay-корпуса заанкорен на `deb8404`, tip-правки корпус не сдвигают. Из хвостов T5.4 остались clipboard-хелпер P3 и `BRED4_ASAN` для не-MSVC.

## 2026-11-30 — T5.4 закрыт: BRED4_ASAN под clang + общий clipboard-хелпер

**Slice 1 — Asan на mac/Linux.** `BRED4_ASAN` больше не MSVC-only: clang/gcc-ветка — генексы `$<COMPILE_LANGUAGE:C,CXX>:-fsanitize=address;-fno-omit-frame-pointer>` и `$<LINK_LANGUAGE:C,CXX>:-fsanitize=address>` (два отдельных генекса, `;`-форма заменена по аудиту). `option()` перенесён выше Swift-guard; Swift-таргеты в Asan-дереве не создаются (`AND NOT BRED4_ASAN` на `:18`; все Swift-таргеты проверено лежат в одном `if (BRED4_MAC_SWIFT)`). Тесты получают `ASAN_OPTIONS=detect_leaks=0` через CMake ENVIRONMENT (хелпер `bred4_asan_test_env` в `bred4_add_test`/tty-хелперах + `test_brd_doc_stress`/`test_render_glyphs`; LSAN off — фикстуры пулы не освобождают by design). `build.sh DebugAsan|Asan` → `build/DebugAsan` (`-DBRED4_ASAN=ON`), smoke с `ASAN_OPTIONS=detect_leaks=0`. **Побочный улов чистой сборки**: новый SDK помечает `sprintf` deprecated, под `-Werror` падал `test_brd_doc_stress` (и 4 сайта `test_brd_lex_a_doc`) — в старом `build/` объекты не перекомпилировались, дефект латентный; заменено на `snprintf`. Asan-дерево **47/47** (C+tty; 57 − 8 Swift-тестов − perf_strict − smoke; стресс 23 с под Asan), Debug не задет.

**Slice 2 — clipboard-хелпер P3.** Новый core-модуль `src/core/brd_clip.{c,h}`: `brd_clip_external_bytes` (internal→external UTF-8: escape/суррогаты→U+FFFD, CRLF-пара=один разделитель, целевой EOL LF/CRLF), `brd_clip_vscode_json` (канон `vscode-editor-data`, поля win, escape→U+FFFD и JSON-эскейпы внутри строк; пустой payload = одна пустая строка) и `brd_clip_vscode_is_block` (парс `brd_json_dom`, `version==1 && isBlock`, кап 64 КБ). Win: удалены `ClipJson`/`cj_*` (~80 строк хенд-ролла) и `clip_vscode_is_block`; `clip_set` зовёт core-билдер из internal-байтов (не из залоченного UTF-16-буфера), MSDEV-маркер/CF_UNICODETEXT/`clip_units_of` остаются клеем; debug-seam `win_edit_debug_clip_vscode_json` — core. Mac: `MacClipboardBackend.writeClipboard(bytes, json, column)` (JSON приходит готовым), `SystemClipboard.isColumn` — core-проба (кап 64 КБ — win-паритет, поведенческое изменение: JSON >64 КБ больше не помечает column), Swift-дубли `externalClipBytes`/`vscodeJSON`/JSONSerialization удалены; оба сайта `externalClipBytes` (writeClipboard и `selectedText`) переведены на core (аудит-находка B1). Новый `tests/test_brd_clip.c` (EOL/разделители, escape→U+FFFD, JSON-шейп/эскейпы/пустой payload, is_block: версия/isBlock/мусор/кап).

**Гейты.** Debug `ctest -LE perf` **58/58** (+`test_brd_clip`), Asan **48/48**; `test_edit_mac` (paste/block через `pasteText(column:)`), `test_tty_clip`, `test_edit_win32` не менялись. **Win-проход**: обязателен `gate.bat` + `test.bat full Asan` (переписан `win_edit_clipboard.c`; win-тест `ClipboardVscodeJsonPayload` идёт через debug-seam с теми же байтами — паритет). Доки: факты общие/mac, ARCHITECTURE (гейты mac), AGENTS.md (mac DebugAsan), PLAN не менялся (кандидат жил в handoff'ах).

## 2026-11-30 — find-счётчик: кэш в core + mac на быстром пути; полировка mac GUI

**Кэш find-счётчика (аудит 04.11, закрыт).** `BrdFindCountCache` в `brd_search.{h,c}` — caller-owned, ключ = вся идентичность запроса: `doc_id` + `content_version` + flags + range (сравнение по полям, не memcmp — паддинг) + **байты паттерна** (копия, не хэш). Один экземпляр в `BrdEditState`: `brd_edit_find`/`_live` сеют total (и 0 на miss), новый `brd_edit_find_collect` (capped-враппер для mac-подсветки) сеет из total'а collect'а, `brd_edit_find_total` больше не сканирует при попадании и запоминает счёт даже без свежего хита (раньше — только при `find_fresh`), `find_clear`/`_total_clear`/`swap_doc`/`state_close` чистят кэш (без этого существующий `FindNextKeepsTotalPerDocumentVersion` ловил бы stale-хит после clear). **Поправка аудита по `brd_find_next`**: `NextCtx.index` точен только на завершённом скане (`scan_any` дошёл до конца) — forward-miss всегда, backward-miss — нет (sink выходит на `row > from_row`); nullable `out_total` заполняется только при завершении, поэтому forward-miss без wrap теперь отдаёт точный total из того же скана вместо `UNKNOWN`, а backward-miss остаётся UNKNOWN. Mac `FindController`: next/prev → `brd_edit_find_next` + `brd_edit_find_total` при UNKNOWN — полного прохода на навигации больше нет (было два: collect + full search). Тесты: `FindTotalCacheTracksQuery` (паттерн той же длины/префикса, flags, range, версия), `FindCollectSeedsCountCache`, `FindNextScanCompletionRules`; нюанс фикстуры — find оставляет selection, `es_install` его не снимает (ввод заменял выделение — нужен `brd_view_clear_selection`). `bench_search` без регресса (FindNextFast10MB 51.2→50.7 мс — кэш живёт в state/UI-слое, не в скане).

**Полировка mac GUI (аудит gap'ов против win).** `PathBrief` (`app/PathBrief.swift`, в app-таргете и `BRED4_MAC_TEST_SOURCES`): win-правила с `…/` — корень + хвост целыми компонентами до 60% бюджета, лист всегда целиком, конец листа при переполнении (расширение выживает), бюджет в Character'ах; баг первой версии — цикл роста начинался со слаша перед листом (пустой компонент → `…/gg//file.txt`), старт сдвинут на `lastSlash`. Recent-меню: brief-путь (65) вместо `lastPathComponent` + `toolTip` = полный путь; alert открытия — brief (60). Тесты `testSessionMac.testPathBrief`: влезает/бюджет-точный/лист-целиком/лист-длинный/компоненты/кириллица/бюджет≤3. Меню-parity: File → **Copy Full Path** (NSPasteboard, серый без пути), Edit → **Convert Indentation ▸ To Spaces/To Tabs** и **Trim Trailing Whitespace** (core `BRD_EDIT_CMD_*`, серые по `brd_doc_has_text`), **Next/Previous Undecodable Byte** (серые по `session.escapeCount`, иначе beep — у mac нет тостов). Средние gap'ы аудита оставлены предложениями (в лог ниже): reload/reload-as + внешний change-детект, save-over-newer конфликт (риск потери данных!), Go to Line, контекстное меню панели, encoding-модель Recent/Open (mac не хранит «запрошенную» кодировку), lex-cap notice.

**Гейты**: Debug `ctest -LE perf` **58/58**; Asan-дерево **48/48** (новый core-код и кэш под санитайзером); `test_find_mac`/`test_edit_mac`/`test_session_mac` зелёные. Win-проход: `gate.bat` (общий core `brd_search`/`brd_edit_state` + `brd_edit_find_total` теперь кэшированный), пометка в логе.
## 2026-11-30 — файловый цикл mac: disk state, конфликт save, Reload/Reload As

**Срез P0 закрыт** по плану `docs/notes/plan_macos_file_lifecycle_2026-11-30.md` с аудитом `docs/notes/audit_plan_macos_file_lifecycle_2026-11-30.md`. Границы: только Swift-оболочка mac, core/win32/tty не менялись, поэтому Windows-гейт не требовался. Ревизия плана после аудита: snapshot из одного дескриптора, явная кодировка через `_force`, save-конфликт в `MacSession.saveChecked`, reload без `finishCaret` на floor-viewport, `install` с per-pane restore, writer с realpath/mode, два хука активации.

**P0.1 — snapshot и кодировка.** Новый `FileState.swift` (`MacFileStat`: state ok/missing/inaccessible, size, mtime sec/nsec; `capture(path)` и `capture(descriptor:)`). `DocLoader` открывает `FileHandle`, снимает `fstat` до/после, проверяет `BRD_MAX_FILE_SIZE` до и после, делает один retry при разъехавшихся size/mtime; baseline — post-read stat. Каталог отсекается pre-check'ом (`FileHandle` на каталоге отдаёт Cocoa 512 с underlying ENOENT, а не EISDIR, поэтому `MacFileStat.isDirectory(path)` бросает EISDIR до открытия). Явная кодировка (`MacSession.openChecked(path:encoding:)`) идёт через `brd_file_from_mem_force`, auto/nil — детект + `brd_file_from_mem_enc`; чужой BOM при explicit трактуется как данные. `MacSession.disk` хранит baseline, `diskMatches` сравнивает. Тесты `test_session_mac`: stat ok/missing/change, explicit cp1251, foreign BOM vs auto, baseline после open.

**P0.2 — writer и save-конфликт.** Новый `FileWriter.swift`: POSIX temp+rename в каталоге цели, `fchmod` по mode цели без setuid/setgid, write-loop, fsync файла и каталога; `realpath` сохраняет симлинк (dangling — `ELOOP`), xattr копируются best-effort (`listxattr`/`getxattr`/`setxattr`), ACL/владелец/hardlink не переносятся. `MacSession.saveChecked(..., overwrite:)` сверяет текущий stat только для `target == path` и известного baseline, бросает `MacSaveConflict.changed/.removed`; успех обновляет `disk`, сбрасывает `lastDiskNotice`, ставит saved-маркер. `AppController.write` ловит конфликт до общего `showFileError`: Cancel — default, Reload from Disk прерывает save и оставляет окно (win-паритет), Save Over повторяет с `overwrite`; удалённый файл — Cancel/Save Over. `FileErrors` получил `ELOOP → BAD_NAME`. Тесты: changed/removed, overwrite, baseline refresh, Save As на тот же/новый путь, symlink/mode/user xattr, dangling symlink.

**P0.3 — Reload/Reload As.** `EditState.captureReloadView`/`restoreReloadView` над `brd_edit_capture_reload`/`restore_reload`; viewport — `wrapViewport` (floor, win `win_edit_wrap_viewport`), при неудаче capture — fallback `capturePersist` без `HAS_SOURCE`. `AppController.reloadDocument` создаёт новую сессию до закрытия старой (create-before-close), при dirty идёт через существующий Save/Cancel/Don’t Save, снимает анкоры всех панелей и индекс активной, затем `install(fresh, restoreViews:activeIndex:)`. `install` после attach делает `syncWrap` на реальной ширине, восстанавливает каждую панель и вызывает `EditView.settleAfterViewRestore` (row cache, `knownContentVersion`, scroll-float, status, blink/scan; без `finishCaret`, чтобы неактивная панель не reveal'ила). MRU сохраняется после восстановления. Меню File: `Reload` (текущая кодировка) и `Reload As ▸` (Auto-detect + `brd_enc_list`), серые без path. Тест reload-анкора: вставка префикса в файл, каретка следует raw-source offset (row 1 col 3), а не старой логической позиции.

**P0.4 — активация и Recent.** Новый чистый `DiskPolicy.swift` (`MacReloadMode.auto/.ask`, `MacDiskAction.none/autoReload/askClean/askDirty/missing/inaccessible`); `lastNotice` — снимок stat, а не bool. `AppController.checkDiskOnActivate` висит на `windowDidBecomeKey` и `applicationDidBecomeActive`, защищён `diskCheckInProgress` + `NSApp.modalWindow` + key window (find-панель пропускается); lastNotice ставится до UI. P0 default — `.auto`: чистый файл перечитывается, dirty — `Reload and Discard`/`Keep Changes`; missing — alert без Reload, inaccessible — тихо, неудачный auto reload ставит lastNotice. `MruStore.encoding(for:)` + `openRecent` через `_force` (невалидная/AUTO/−1 → auto); mojibake при внешней перекодировке — осознанный win-паритет. Добавлен `MacLog.event` (notice в unified log + stderr) для reload/конфликтов/фактической кодировки. Тесты: матрица политики (unchanged/auto/ask/missing/inaccessible/lastNotice), MRU encoding lookup case-insensitive и −1.

**Гейты.** Debug: `./build.sh Debug`, полный `ctest --test-dir build -LE perf` — **58/58**; целевые `test_session_mac`/`test_file_errors_mac`/`fs_policy_mac`/`test_hermetic` зелёные. Asan: `./build.sh DebugAsan` + `ctest --test-dir build/DebugAsan -LE perf` — **48/48** (Swift-таргеты в Asan-дерево не входят, поэтому writer/policy им не покрыты; для Swift — Debug + тесты). `fs_policy_mac` обновлён: `FileState`/`FileWriter` — стат-владельцы, `FileWriter` — write-владелец, tokens `stat(`, `mkstemp(`, `fchmod(`, `rename(`, `unlink(`, `fsync(`, `listxattr(`, `getxattr(`, `setxattr(`.

**Живая приёмка не выполнена:** запуск `bred4.app` требует разрешения автора. Чек-лист: внешнее изменение чистого/dirty, Keep/Reload, Save Over/Reload/Cancel, удаление файла, Reload As, Recent-кодировка, симлинк/mode. CUA на машине не умеет модификаторные аккорды, меню/диалоги проверять вручную.

**Остаточные ограничения:** TOCTOU между stat-проверкой и rename (как у win); xattr best-effort, ACL/владелец/hardlink не переносятся; auto reload без тоста (транзиентные сообщения — P2); MRU-кодировка может дать mojibake при внешней перекодировке; `MacSession.close` на reload печатает `flo exit` закрытой сессии (диагностика, не выход приложения).
## 2026-11-30 — живая приёмка P0 (mac): активация, конфликт save, reload

**Разрешение автора получено**, приложение запущено на временном фикстуре `/tmp/bred4-p0-live/accept.txt` (PID 17264), закрыто по PID. Сценарии через CUA/Accessibility и unified log (`/usr/bin/log show --predicate 'subsystem == "com.bred4.app"'`).

**Открытие и auto-reload.** После внешней правки файла (добавлена строка `four`) и реактивации приложения `MacLog.event` дал `reload: … enc UTF-8` + `reload on activate: …`, в окне появился `four`; старый пул закрылся с `flo exit: 0 live blocks, 0 bytes`. То есть чистый документ перечитывается, reload-анкор сохраняет вид, новая сессия создаётся до закрытия старой.

**Save-конфликт.** В документ введён `x` (dirty), файл изменён снаружи, File → Save: появился alert «The file has changed on disk.» с кнопками Reload from Disk / Save Over / Cancel (порядок Cancel-first в коде не подтвердился в AX — фактический NSAlert порядок Reload/Save Over/Cancel; тексты и действия верные). Save Over записал буфер (`xone/two/three/four`), Save стал disabled, в логе `save conflict: … changed`. Повторный конфликт с Cancel оставил диск (`external-2`) нетронутым; Reload from Disk перечитал `external-2`, каретка встала по source anchor (Ln 1 Col 3, U+0074), в логе `reload: …`.

**Удалённый файл.** После `rm` и реактивации появился alert «The file was deleted on disk.» с OK (`disk check: deleted …`), без предложения Reload. При закрытии из-за накопленных модальных окон (CUA не видит скрытые sheets) приложение снято по PID; тестовые файлы — только `/tmp/bred4-p0-live`.

**Не проверялись живьём:** Reload As по кодировкам, Recent-кодировка, dirty-промпт активации (Keep/Reload) и симлинк/mode — покрыты `test_session_mac`/`test_file_errors_mac`. CUA на машине не доставляет модификаторные аккорды, меню/листы — только через AX-индексы.
