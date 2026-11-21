## 2026-11-19 — подсветка Shell и Swift (tier A+B)

**Что сделано.** Добавлены языки `sh` (`source.shell`, `.sh/.bash/.zsh/.ksh`, файлы `.bashrc/.zshrc/.profile`, shebang) и `swift` (`source.swift`, `.swift`). `BRD_LANG_SH`/`BRD_LANG_SWIFT` дописаны в конец `BrdLang` перед `BRD_LANG_COUNT` — номера существующих языков не сдвинуты, mac `settings.ini` (`syntax.<ext>`) совместим. Грамматики VS Code commit `90ca413d` вендорены в `tools/grammars/{sh,swift}` (+`language-configuration`, `manifest.json`, `docs/third_party.md`). Tier A: блобы sh 18 065 comp / 97 182 raw, swift 188 578 comp / 834 032 raw; регистрация в `brd_lex_vm_blob.c` и CMake. Tier B: modes `BRD_LEX_MODE_SH`/`_SWIFT`; сканер красит `$VAR`/`${...}`/`$1/$?` и `@Attribute`, для Swift работает `F_TRIPLE` (`"""`). Пропуски генератора — только неопределённые в самих грамматиках include (`#arithmetic_dollar`, `#constraint`, `#member-references`) и 6 дублей PCRE-callout.

**Markdown.** Md-грамматика встраивает `source.shell`/`source.swift`, поэтому md-блоб перегенерирован (1 647 485 comp / 7 385 728 raw против 1 433 808 / 6 452 072): ```` ```bash ```` в `.md` теперь получает настоящие shell-классы. Agree markdown остался 100%, class 97.0→94.8 — oracle хранит для fence `markup.fenced_code.block.markdown`, это осознанное улучшение подсветки, а не регрессия.

**Golden и тесты.** Oracle снят новым dev-инструментом `tools/gen_lex_a_oracle.js` на Node внутри VS Code (`ELECTRON_RUN_AS_NODE`; vscode-textmate 9.3.2 и oniguruma 1.7.0 берутся из ресурсов VS Code, npm не нужен). Фикстуры: sh — существующий `highlighting-tests/shellscript.sh`, swift — новый синтетический `src/corpus/swift.swift`. Golden sh **99.35/98.1** (FP 0, FN 22 — heredoc), swift **98.40/97.7** (FP 18 — разделители интерполяции `\(...)`, oracle сбрасывает `meta.embedded.*`), пороги 99.0/97.5 и 98.0/96.5. Добавлены detect/sniff/display, `all_languages_smoke`, tier-B тесты мега-строк, `lex_a_tables.sh/swift`, `lex_a_doc.incremental_sh/swift`, сэмплы `assets/sample.sh` и `assets/sample.swift`.

**Проверка.** `--check` всех генераторов зелёный; Debug-сборка без предупреждений; `ctest -LE perf` — **44/44** (17.4 с), strict perf — 1.42 с. Под sandbox агента ctest иногда зависает на случайном тесте (тот же бинарник отдельно проходит мгновенно); прогон без sandbox стабилен. Живая приёмка подсветки в приложении — за автором. Коммит `a0734d4`.

**Для Windows-линии.** Core-языки общие: после регенерации таблиц Windows получит `BRD_LANG_SH`/`BRD_LANG_SWIFT` автоматически. Enum только дополнен в конец; меню `IDM_VIEW_SYNTAX_FIRST..+31` (32 слота) вмещает 27 языков. Диагностика для новых языков намеренно `BRD_DIAG_NONE`, как у прочих не-JSON/HTML/CSS/CSV типов.
## 2026-11-19 — GUI-приёмка подсветки Shell/Swift

**Пройдена.** Свежая сборка `build/bred4.app`, четыре запуска, все закрыты штатно (Cmd+Q, без dirty-диалогов): `assets/sample.sh` — комментарии/ключевые слова/переменные/строки; `assets/sample.swift` — ключевые слова и типы, `@MainActor`, многострочная `"""`-строка с интерполяцией; rich-фикстура `tests/assets/lex_a/src/highlighting-tests/shellscript.sh` — числа/константы, одинарные/двойные кавычки с подстановками (`$USER`, `${HOME}`, `$(whoami)`, `$((...))`, позиционные `$1 $# $? $! $@ $0 $$`), ANSI-C `$'...'`, бэктики, control flow (`if/elif/fi`, `for`, `case/esac`), heredoc/here-string, формы `${name:-default}`/`${name##*/}`; `markdown.md` — bash-fence получил shell-классы (видимый эффект пересборки md-блоба), javascript-fence без регресса. Меню View → Syntax — 27 языков, в конце Shell Script и Swift; автоопределение по расширению сработало во всех случаях. Замечаний нет.
## 2026-11-19 — split: multi-owner pinning tier A

**Core.** Вместо одной пары `a_pin_first/last` — массив до 4 пин-диапазонов с owner-ключом (`BrdLexPin a_pins[]`, `BRD_LEX_PIN_SLOTS=4`); API `brd_lex_pin_rows_for(doc, owner, first, last)` / `brd_lex_pin_clear(doc, owner)`, legacy `brd_lex_pin_rows` = owner 0 (Windows-вызовы не тронуты). Guard в `a_span_store_put`: пиннутая строка вытесняется только публикацией другой пиннутой строки. При переполнении слотов перезаписывается slot 0 (платформенных owner'ов максимум два).

**mac.** `EditView.pinOwner` (панель 0 → 0, вторая → 1, ставится в `showSplit`); `stepScans` пиннит через owner-API; idle-сброс пина убран — иначе защита второй панели исчезает между тиками и sweep одной панели вытесняет бенд другой; пин снимается в `detachSession` (до закрытия документа).

**Тесты.** Core: `pin_two_ranges_protect_both` (два дальних диапазона против полного sweep'а: коллидирующие строки 1034–1043 и 2058–2067 пропускаются), `pin_clear_restores_eviction` (после снятия пина republish вытесняет бенд; публикации, коллидирующие с чужим пином, отказываются). mac: `test_view_mac.testSplitPins` — две панели на одной сессии, sweep второй панели не трогает пиннутый бенд первой; проверено, что с общим owner тест падает (тест различает старое поведение). Нюанс: `lexa_republish_rows` считает попытки, а не фактические записи (put может отказать по пину) — учтено в тесте.

**Проверка.** ctest -LE perf 44/44 (26.4 с), strict perf 1.42 с; сборка без предупреждений. Windows не тронут (legacy API совместим); остаток — per-HWND owner и гейт скрытой панели (`docs/notes/split_tier_a_pinning_2026-11-19.md`, раздел 8).
## 2026-11-19 — Фикс: block-caret в overwrite на mac

**Проблема.** В overwrite-режиме (Edit → Overwrite Mode, `⌥⌘O`; `Insert`/`Fn+Help`) mac рисовал ту же узкую каретку-бар, что и в режиме вставки: `EditView` не проверял `state.overwriteEnabled`. Это не «стандарт mac» — системного overwrite в macOS нет; Win32-рендер рисует блок (`brush_caret_blk`, `caret_block` = fg 45 % alpha) над кластером, который заменит следующий символ.

**Фикс.** Геометрия каретки вынесена из `draw` в `caretPaint(first:vp:pxH:scale:respectBlink:)` (screenRow/screenCell отдаются всегда — их использует crosshair; rect — только когда каретка видима). В overwrite rect расширяется до блока: `overwriteBlockWidth` через `brd_grid_cluster_at_cell` — кластер целиком, если каретка на его первой клетке, иначе одна клетка; на конце строки/в пустой строке — одна клетка (mirrors Win32). `RowPainter` получил `caretBlock: CGRect?` и цвет темы `caretBlock` (light/dark — цвет каретки с 45 % alpha, как `caret_block` в Win32). Швы: `debugSetOverwrite`, `debugCaretPaint` (игнорирует мигание); `backingScale` стал internal.

**Тесты.** `test_render_mac.testOverlayPainting` — пиксельная проверка: блок 45 % alpha смешивается с фоном (~0.55), бар остаётся тёмным. `test_view_mac.testOverwriteCaret` — ширины: ASCII → cellW, `漢`/`字` → 2·cellW, конец строки → cellW, insert → бар (< cellW) на всю высоту строки. Нюанс: каретка cell-first всегда снапится на границу кластера, позиция «внутри кластера» через шов недостижима (ветка одной клетки — safety net, как в Win32). Тест `Insert toggles overwrite` из M9-набора зелёный.

**Проверка.** ctest -LE perf 44/44 (26.2 с), strict perf 1.49 с; сборка без предупреждений. Доки: `docs/keys_mac.md` дополнен описанием OVR-каретки.
## 2026-11-19 — GUI-приёмка block-caret в overwrite

**Пройдена.** Свежая сборка `bred4.app`, файл с ASCII/CJK/пустой строкой, один запуск закрыт штатно (⌘Q, файл не менялся). Проверено в светлой и тёмной темах: `OVR` в статус-баре появляется/исчезает вместе с режимом; в overwrite каретка — полупрозрачный блок: одна клетка на `a`/`c`/`d`, обе клетки кластера на `漢` (шаг стрелкой — один кластер), одна клетка на конце строки (Col 9 после `def`) и на пустой строке; выключение режима возвращает узкий бар. Меню Edit → Overwrite Mode и View → Appearance → Dark работают. Замечаний нет.
## 2026-11-19 — Font size в окне Settings (mac)

**Что добавлено.** В Settings (⌘,) появилась строка **Font size** с числовым полем: ввод применяется по Enter ко всем панелям (`applyFontSize` — общий путь с View → Zoom; персист в `settings.ini` ключ `font_pt`), клэмп 6–72 делает `SettingsStore.update` (диалог только парсит, `Int32(clamping:)` против переполнения). Колбэк `onFontSizeChange` в `SettingsWindowController`; окно выросло до 280 pt. `setZoom` переведён на тот же `applyFontSize`.

**Тесты.** `test_session_mac.testSettingsStore`: добавлен клэмп нижней границы (`fontPt = 5` → 6); верхняя граница (100 → 72) и персист уже были. UI-логика (поле → Enter → колбэк) — под GUI-приёмку.

**Проверка.** ctest -LE perf 44/44, strict perf зелёный; сборка без предупреждений.
## 2026-11-19 — GUI-приёмка Font size в Settings

**Пройдена.** Один запуск `bred4.app` (sample.swift), Settings из app-меню; закрыт штатно (⌘Q, файл не менялся; исходный `font_pt=12` в settings.ini восстановлен после теста). Поле **Font size** показало текущее значение (12): `20`+Enter — шрифт во всех панелях вырос, `font_pt=20` в ini; `100` → поле показало 72, ini `font_pt=72`; `3` → поле 6, ini 6, шрифт в редакторе крошечный (39 строк в кадре); `abc` → поле откатилось к текущему значению, ini не изменился. Подсветка и сетка при смене размера не едут. Замечаний нет.
## 2026-11-20 — подсветка Diff, Git Commit/Rebase, Docker, Makefile (A+B) + фикс генератора

**Языки.** +5 в реестр/enum (`BRD_LANG_DIFF/_GIT_COMMIT/_GIT_REBASE/_DOCKER/_MAKE` в конец), вендорены грамматики VS Code `90ca413d`: `diff`, `git-base` (два grammar), `docker`, `make` (+5 language-configuration). Golden: **diff/docker/make 100.00/100.0, git_commit 99.01/100, git_rebase 98.64/100** (FP — наш движок применяет shell-include внутри match-captures, vscode-textmate 9.x — нет; контрольно-позитивный тест: content-level include markdown→python работает в обоих). Фикстуры: три из `highlighting-tests` (diff.diff, COMMIT_EDITMSG, git-rebase-todo) + синтетические docker.dockerfile/make.makefile. B-тир: docker переиспользует `BRD_LEX_MODE_SH`; git-commit/diff — plain; git-rebase/make — plain + keywords. Детект: точные имена (`COMMIT_EDITMSG`, `git-rebase-todo`, `Dockerfile`, `Makefile`, ...), расширения, shebang make.

**Фикс генератора (make).** Make-грамматика красила только комментарии: end-паттерны target/recipe `[^\]$` съедают LF строки, после чего `$`-assert VM (против line_end) проваливается → контекст target утекает, все следующие строки поглощаются `\G`-begin'ом prerequisites как kind 0. Общий фикс в VM (`$`-assert true и в line_limit) пробовали — он сломал markdown fence-family (129→104 спанов), откат. Итог: в вендоренной make-грамматике end заменён на эквивалентный zero-width `(?!\\)$` (LF не съедается) — make **100.00/100.0**, без регрессий. Отладка велась временным env-трассировщиком `state_try` (в src не остался). Побочная находка: vscode-textmate не резолвит grammar-include внутри match-captures — выравнивание с oracle или документирование расхождения решать отдельно.

**Прочее.** Генератор `gen_lang_table.py` научен санитизировать не-C-идентификаторы в id (`git-commit` → `BRD_LANG_GIT_COMMIT`, символы `s_git_commit_*`) — persisted name сохраняет дефис. Счётчики: B 32, A 28, фикстур 30, golden 65/65; сэмплы `assets/sample.patch`/`Dockerfile`/`Makefile`; md-блоб пересобран (1 658 252 comp / 7 430 664 raw, markdown golden без изменений). **Кап меню Windows достигнут: 32 языка = 32 слота `IDM_VIEW_SYNTAX_*`** — следующее добавление языка требует расширения капа (`win_main_internal.h`, Windows-линия).

**Проверка.** Все `--check` зелёные; сборка без предупреждений; ctest -LE perf 44/44 (27 с), strict perf 1.47 с. EOL восстановлены скриптом (Serena-правки).
## 2026-11-20 — GUI-приёмка Diff/Docker/Makefile

**Пройдена.** Три запуска свежей сборки `bred4.app` (по одному на сэмпл), все закрыты штатно (⌘Q, файлы не менялись). `sample.patch`: заголовок `diff --git`, `index`, `---`/`+++`, hunk `@@ … @@` с контекстом, `-`/`+`-строки и подпись `2.39.0` — всё окрашено различимо. `Dockerfile`: инструкции teal, строки синим, `${VERSION}` внутри строки подсвечен. `assets/Makefile`: цели и `:=`/`?=`-присваивания окрашены, рецепты с `$(...)` после первой цели не серые (видимый эффект фикса zero-width end), `ifeq`/`endif` — keywords. Автоопределение: `sample.patch` → Diff, `Dockerfile` → Docker, `Makefile` → Makefile. Замечаний нет.
## 2026-11-20 — deriv-eviction: эвикция кластерных карт вне видимых полос

**Мотив/масштаб.** Backlog «Память: тихие остатки» (аудит 24.10 §2.3): `BrdLine.deriv` оседает за каждую когда-либо отрисованную строку — рендереры зовут `brd_grid_ensure_map*` на каждую строку кадра, `ensure_map_common` аллоцирует безусловно (гвард 8000 байт есть только в `brd_deriv_ensure`); прокрутка файла на сотни тысяч строк — сотни МБ C-кучи. Lex-спаны уже ограничены (1024 слота + 1 МБ арена), wrap-кэши per-pane; неограниченный остаток один.

**Ядро** (`brd_deriv.[ch]`, `brd_doc.[ch]`, `brd_grid.c`, коммит `68dd366`). `brd_doc_deriv_evict(doc, bands, n, max_rows)` — курсорный проход (`doc->deriv_evict_row`, resume-семантика как у max_cells-скана), бюджет строк за вызов; гейт `deriv_count > BRD_DERIV_WATERMARK_ROWS (16384)` — ниже эвикции нет вовсе (ноль накладных в perf-тестах с малыми документами). Держатся bands±256 (`BRD_DERIV_EVICT_MARGIN`) и строки ≤ 64 КБ (`BRD_DERIV_EVICT_MAX_BYTES`) — длинные не эвиктируются: windowed-карты + лендинды + чекпойнт дороги в перестройке (проход с (0,0) с бюджетом кластеров, механизм LandmarksSeedLongLineJumps), а их немного по капе файла 256 МБ (решение автора). Учёт: `doc->deriv_count`, attach ровно в 2 точках (`ensure_map_common`, `brd_deriv_ensure`), декремент в `free_deriv(doc, line)` — сигнатура сменилась. Шов `brd_deriv_debug_set_watermark` для тестов. Свежий deriv при следующем ensure получает текущий `content_version` — stale-флаги не нужны; все потребители перечитывают карту каждый кадр с NULL-фолбэком (mac `RowSource`, win `ensure_row_cache`).

**Mac** (коммит `5c88274`). Таймер 1 Гц в AppController (`startEvictTimer`, останавливается в `closeSession`), тик собирает bands всех панелей (`EditView.visibleBand` поверх `visibleLineRange`) и зовёт evict с бюджетом 4096; одно окно = один файл, сплит-панели шарят doc.

**Тесты.** Шесть кейсов `evict_*` в `test_brd_grid.c`: ниже порога no-op; вне/внутри band±margin с пересборкой карты (`brd_grid_slice`); длинная строка переживает sweep; бюджет `max_rows` и детерминированный полный цикл — **ловушка**: батч, целиком попавший в keep-зону, возвращает 0, это не «конец», циклам `while(ret > 0)` нужен проход по числу строк, не по коду возврата; эвикция+правка+ensure; heap-diff по паттерну `range_delete_frees_clean_line_deriv` (только `_DEBUG`, прикрыть на Windows-сборке). Инвариант `DerivEvictionBoundedUnderScroll` в `test_brd_doc_stress` (slow): 5000 строк, keep-полоса едет 10 шагами — count ≤ размер keep-зоны, «кадр рендера» (репейнт видимых строк) восстанавливает карты. Нюанс инварианта: count — «живые» карты, эвицированные ранее строки без репейнта не восстанавливаются, поэтому верхняя граница, не равенство.

**Проверка.** ctest -LE perf 44/44 (27 с), strict perf 1.52 с; сборка без предупреждений. Первый прогон `-L fast` дал SIGTRAP в test_edit_mac/test_find_mac/test_monkey_mac и таймаут fs_policy — воспроизведено на stash-дереве и рассосалось при одиночном прогоне: гонка двух параллельных ctest (fast ушёл в фон по таймауту вызова и пересёкся с проверкой stash-дерева), к коду отношения не имеет. Win32-подключение — handoff 20.11 §6.7 (доступор `win_edit_visible_band` + таймер главного окна). PLAN/ARCHITECTURE/handoff обновлены. GUI-приёмка на живом приложении не проводилась (по плану — отдельный шаг).
## 2026-11-20 — GUI-приёмка deriv-eviction (300K-файл)

**Пройдена.** Файл 300 000 строк (17 МБ, `/tmp/bred4_accept/big300k.txt`), запуск текущей `build/bred4.app`. Базлайн RSS ~165 МБ (текст файла + рендер-инфраструктура). Прокрутка PageDown через **36 453 строки** (2.2× водяной марки 16384): RSS-плато ~200 МБ, physical footprint 141 МБ (пик, стабильно). Анализ `heap <pid>` на покое: живых 4096-байтных блоков **16 462** ≈ live derivs ровно на водяной марке — кластерный массив короткой строки = 256 × `sizeof(BrdCmapEntry)`=16 Б = 4 КБ. Равновесие по дизайну: свип 4096 строк/с успевает за прокруткой (~190 строк/с), гейт держит count ≈ 16384. Без эвикции на этом месте осело бы ~153 МБ deriv-ов; на полном проходе 300К строк — ~1.6 ГБ. RSS после паузы не падает — malloc macOS удерживает освобождённые страницы в зоне (ожидаемо; границу видно в живых аллокациях `vmmap`/`heap`, не в RSS). ⌘↑: строки 1–27 отрисованы корректно после эвикции (пересборка без пропусков/пустых строк). ⌘↓ на строку 300000 — корректно. ⌘Q — штатный выход, save-промпта нет (файл не менялся).

**CUA-нюансы** (для будущих приёмок): синтетические pointer-события (click/scroll) в нефокусное окно bred4 не доходят; клавиатура работает по pid. `holdSeconds` не даёт авто-повтора стрелок — использовать `computer.key({ text, repeat })` (50 нажатий Next ≈ 1350 строк ≈ 7 с).

**Хвост:** приёмка на текущей Debug-сборке `build/`; Release-прогон не делался (не входит в гейт). Файл приёмки в /tmp удалён не сразу — самоочистится.
## 2026-11-20 — сжатие doc->scratch; пункт lineCells закрыт анализом

**Scratch** (коммит `352b35a`). `doc->scratch` — глобальный flatten-буфер активной строки — рос до самой длинной развёрнутой строки и не сжимался до `brd_doc_close`; рост был точноразмерным (набор текста на активной строке реаллочил буфер на каждый байт). Теперь `scratch_fit` в `brd_doc_line_bytes` (оба пути — cache-hit и rebuild): рост до `len + len/8 + 1` (min 256) по образцу резерва гэпа; ленивое сжатие при `cap > 2*want + 64 КБ` (гистерезис исключает трэш при чередовании коротких/длинных flatten-целей; отказ сжатия игнорируется — старый блок валиден). OOM-путь роста не изменился (park гэпа + lend блока пула). Тесты: `ScratchShrinksAfterMegaFlatten` (200 КБ flatten → cap ≥ 200 КБ → короткий flatten → cap < 8192, байты обеих строк точны), `ScratchTypingStopsReallocating` (10 вставок в середину строки — cap не меняется; нюанс: вставка в конец паркует гэп и не флэттенит вообще), `ScratchShrinkReturnsHeapToBaseline` (_DEBUG heap-diff, Windows-линия). Гейт: полный 44/44 (27 с), strict perf 1.5 с.

**lineCells — закрыт без кода** (решение автора по вопросу). Анализ: после deriv-эвикции edit-пути (clipboard/axis/history) уже ограничены — ровно 1 проход O(line) на (строка × content_version), результат кэшируется в 4-байтный скаляр `line->cells`; short-circuit свежего скаляра в `brd_grid_line_cells_bounded` (`brd_grid.c:329`) делает повторные вызовы O(1); deriv-ы этих путей под водяной маркой. Pay-forward лендиндов из unbounded-прохода бесполезен: скалярный short-circuit доминирует, а после правки лендинды протухают вместе со скаляром. Повторный проход после правки мега-строки — принципиальная цена точности (документированный остаток M6 «правка в начале мега-строки ресинкает до конца строки»); деградация до устаревших cells отвергнута — риск неверного решения structural/content в разрушающем `axisDelete`. Доки: PLAN (пункт «Память: тихие остатки» закрыт целиком), handoff §6.3, facts-macos (M9.8c).

**Репо.** Пуш вытолкнул ребейз на пришедший с Windows-линии `44deba4` (menu cap расширен до 64 слотов — их закрытие §6.6). Нюанс тестописа: вставка в конец строки паркует гэп (`gap_end == capacity` → parked-путь без flatten) — flatten-тестам нужна вставка в середину.
## 2026-11-20 — обсуждение пула: превью на отдельный пул (план win32)

**Факты по `flo_squeeze`.** Вызывается в трёх местах, все Win32 и все сразу после `win_pool_replace`: new (`win_main_save.c:60`), open (`win_main.c:471`), recovery (`win_main_recovery.c:116`). На save — нет, на mac — никогда (пулы per-session: `MacSession` владеет и уничтожает целиком, `DocLoader` создаёт приватный на загрузку). Squeeze дефрагит при дыре слева + декоммитит хвост; `flo_free` декоммитит сам — уникальная ценность только в дефраге.

**Решение — превью на отдельный пул** (сильнее исходной идеи «squeeze после диалога», убирает причину): `win_dlg_open.c` сейчас берёт чужой `g_pool` сессии (`:293`) — единственная аномалия в архитектуре «пул на документ» (real-load — приватный `load_pool` + усыновление; mac — `DocLoader` так же). План для Windows-линии записан в `docs/notes/pool_preview_squeeze_2026-11-20.md`, пункт handoff §6.8: свой `win_pool_create()` на диалог, `flo_pool_destroy` при закрытии (wholesale вместо дефрага), предпроверка «влезет ли» по образцу `win_main.c:436`; цена — +512 МБ VM на время диалога. Превью одноразовое (при OK файл перезагружается, наружу только path+encoding) — вопросов усыновления пула нет.

**Отвергнуто/открыто.** Squeeze на save отвергнут: `brd_doc_serialize` аллоцирует в C-куче (`brd_save.c:197`), пул при save не меняется, безусловный дефраг на каждый Ctrl+S — регрессия отклика. Открытый хвост: условное сжатие по шву `flo_fragmented()` (предикат уже вычисляется внутри squeeze) — после save/перед большими вставками; отдельная тема про фрагментацию от `lines_resize`/истории. mac-превью не существует (голый `NSOpenPanel`), делать нечего.
## 2026-11-20 — Открыта TTY-линия: дорожная карта и дизайн brd_edit_state (S0)

**Решение.** Консольный таргет (unix/linux) делаем «чистой» архитектурой: машина состояний редактирования консолидируется в core (`brd_edit_state`), TTY-слой — свой termios+ANSI без ncurses. Разведка (три агента): win-машина (~9.3К строк `win_edit_*`) переносима почти целиком (block 1386 строк — 100 %, edit ~2050/2172, move 464; швы — 4 точки renderer-vtable, `BRED4WM_*`-notify, clipboard, время/профилирование); mac `EditState` — структурный близнец с расхождениями (нет delete-line, copy LF vs CRLF, column-маркеры — реестр в дизайн-записке §6); painter-пайплайн ядра общий, `win_edit_glyphs_build` уже линкуется обеими GUI-платформами; policy-тесты платформенные каталоги генерически не перечисляют — TTY нужен свой `check_fs_policy_tty.cmake`, `core_pure` подхватит core-модуль сам.

**S0 (только доки, кода нет).** `docs/notes/plan_tty_2026-11-20.md` — мастер-план: T1 core-машина (срезы T1.1 скелет+движение, T1.2 правка+undo, T1.3 block/axis+clipboard-движок, T1.4 wrap/reveal/persist), T2 TTY-примитивы (`tty_vmem`, декодер входа, painter cell-buffer+diff→SGR, OSC 52), T3 `bred4_tty` MVP, T4 паритет, T5 миграции win/mac на core (матрица win — оракул), T6 CI/Linux; риски — ширины кластеров (width-policy + явный CUP), IME нет в v1. `docs/notes/design_edit_state_core_2026-11-20.md` — дизайн API: поля (BrdView + goal/anchors), сеймы (notify вместо `BRED4WM_*`, clipboard-ops, время параметром, log hook), группы API, тест-стратегия. ARCHITECTURE §2 — в дерево добавлены platform/mac и platform/tty (план), §11 — фраза о TTY-целях; REQUIREMENTS О4/О7 — таргеты и ANSI-рендер по grid-модели; facts-common — таргеты в «Проект», абзац TTY-линии. `win_edit_*` и Swift не тронуты.

**Далее.** Детальный план T1.1 (скелет `brd_edit_state`: структура, env-сеймы, движения) — код только по нему.
## 2026-11-20 — Детальный план T1.1: скелет brd_edit_state

**Разведка.** Прочитаны целиком `win_edit_move.c` (464) и кареточная математика `win_edit_view.c` (set_caret/set_caret_cell/goal/clamp/reveal/finish_caret), шов `col_step`: renderer-версия (`d2d_col_step`, win_edit_renderer_d2d.c:2135) работает по RowCache-спанам, core-замена — `brd_doc_col_step` (brd_doc.c:1059, семантика границ проверена: dir<0 от EOL/внутри кластера — snap назад) + wrap-ветка по deriv-карте; `bracket_refresh` (win_edit_view.c:20) с lex-адаптером переносим в core. Агент снял инвентарь movement-кейсов: матрица `k_move` (коллапс/extend/слова/клампы/EOL-crossing) + mac-тесты (goal/vspace/mega/wrap-affinity); в матрице нет page/screen/virtual-goal круговых — план добавляет. Фикстура core-тестов — паттерн `test_brd_view.c`/`test_brd_doc_common.h`, wrap — `test_brd_wrap.c`.

**План.** `docs/notes/plan_tty_t1_1_2026-11-20.md`: API зафиксирован (BrdEditState/BrdEditEnv/BrdEditMove/BrdEditViewport; `now_us` отложен до первой потребности), таблица порта win→core с заменами швов (viewport параметром, `col_step_portable`, bracket в core), 12 групп тест-кейсов + мини-сweep, риски (цена `brd_doc_col_step` на мега-строке при dir<0 — якорить картой у конца, как d2d-фиксап). Roadmap-статус обновлён. Кода нет — исполнение по approve.
## 2026-11-20 — Аудит плана T1.1

**Вердикт.** План портируем, критических противоречий нет; 2×P1 + 4×P2 + 4×P3. P1: таблица порта была неполна (не названы `col_of_cell`, `edit_cell_of_col`, `wrap_caret_visual` — потребители vertical/reveal/wrap-веток) и brk-кэш отсутствовал в структуре стейта (поля win_edit_internal.h:172,181-184). P2: риск мега-строки переоценён (`brd_doc_snap_col` ходит от landmark-сида, brd_doc.c:1109 — фиксап не обязателен); конвенция viewport не зафиксирована (reveal-константы завязаны на win `visible_cells` = floor+1); init-семантика не описана; CLEAR_SELECTION в win без reveal — зафиксировано. Все P1/P2 исправлены в плане и дизайн-записке тем же коммитом; аудит — `docs/notes/audit_plan_tty_t1_1_2026-11-20.md`.

**Параллельная линия.** bcb6f54 (win, deriv-eviction hookup + `win_edit_visible_band`) сдвинул `win_edit_view.c` на +25 строк после :433 — адреса плана обновлены на текущие; `win_edit_move.c`, d2d, `brd_doc.c` не тронуты, их адреса сверены. Попутно подтверждено: `BrdSpan` — core-тип (brd_grid.h:26), все wrap-функции, на которые опирается порт, существуют; SELECT_ALL/CLEAR_SELECTION найдены и сверены (win_edit_edit.c:1535/:1560).
## 2026-11-20 — T1.1 выполнен: brd_edit_state в core (каретка/движение)

**Порт.** `src/core/brd_edit_state.{c,h}` (~640 строк): структура из дизайн-записки (BrdView + goal/anchors + brk-кэш из аудита), `BrdEditEnv {on_caret}`, `BrdEditViewport {rows,cells}` (конвенция win visible_cells=floor+1); 16 команд `BrdEditMove` (12 движений + screen top/bottom + select all/clear); `set_caret`/`set_caret_cell` (bounded-политика, vspace-клетки, join_col); goal + `goal_sync_layout`; clamp/reveal (маргины 3/4 — локальные константы модуля); `bracket_refresh` с lex-адаптером (`brd_lex_span_kind_best`); wrap-шаг — `col_step_portable`: no-wrap `brd_doc_col_step`, wrap — порт d2d-ветки по deriv-карте (без RowCache). Win/mac не тронуты; CMake — модуль в `BRED4_CORE_SOURCES` + `bred4_add_test(test_edit_state)`.

**Тесты.** `tests/test_edit_state.c` — 42 кейса по 13 группам плана (коллапс/extend/слова/вертикаль+goal/page/screen/doc/EOL-crossing/vspace/mega/wrap/selectall/сweep/reveal/notify); стиль матрицы: `ES_EXPECT`-счётчик + инварианты (virtual только past-EOL, селекция в диапазонах, serialize ок), sweep 12 doc-форм × 3 позиции × 16 команд × extend × vspace. `ctest -LE perf` — 45/45.

**Что вскрылось при порте (поправки к плану, записаны в его статус).** (1) init обязан подключать `view.wrap_state` к owned-layout — win делает это в `wrap_ensure_layout`, план молчал; без wiring все wrap-ветки молча уходили в no-wrap. (2) `ensure_map` коротких строк отдаёт whole-line карту — шаг по срезу строки требует нарезки окна (двоичный поиск по `first_cell`) перед `es_entry_step`; для мега-строк окно честное. (3) Модель переносов `brd_wrap`: break после слово+пробел — пробел остаётся в КОНЦЕ заполняющейся строки (свидетельство `test_brd_wrap.c`: "hello world" w6 → [0,6)/[6,11)); ожидания wrap-тестов пересчитаны ([0,6)/[6,11)/[11,16) для "alpha beta gamma" w8).

**Отладка.** Два кластера падений: коллапс (тесты ставили неактивную селекцию — нужен активный `brd_view_set_stream`, семантика SEL матрицы) и wrap (wiring + whole-line map + модель переносов). Инструментация `ES_EXPECT`/`es_expect_caret` печатью строк удалена после зелёного.
## 2026-11-20 — T1.2 выполнен: правка + undo в brd_edit_state

**Порт.** `win_edit_edit.c` переносимая часть (~2050 строк) переехала в `src/core/brd_edit_state.c` (+~950 строк): `EsTxn` (порт EditTxn: одна группа, одна цепочка del+ins, один notify), typing (`es_type_cp` с E3-виртуальным паддингом одним op, E4-сплитами таба через `es_replace_tab_edit`, overwrite), `es_type_enter` с автоотступом E5 (копия отступа ≤4096, cell-first сравнение) и E4-входом в таб, `es_handle_tab`/`es_tab_insert_spaces`, deletes (bs/del кластер-атомарные, виртуальный bs — только каретка, слова через `word_move`, Ctrl+Y с net-диапазоном), `es_indent_lines` (remap anchor + col0-концевики), convert/trim через `es_line_series_commit` (BLOCK-прямоугольник сохраняется, `es_block_set_active`), undo/redo (`es_undo_redo`: NoteChain, seal после группы, NET-wrap-запись в note, restore из 52-байт снапшота), `es_find_escape`, `brd_edit_cmd`-диспетчер (15 команд), `brd_edit_text` (внешний UTF-8 → enter/tab/typing, C0 dropped), `brd_edit_tick` (seal 1.5 c по виртуальным часам), `brd_edit_dirty` (правило 24.10), `brd_edit_apply_foreign` (сиблинг: apply_edit + anchor remap + goal/bracket/clamp). Снапшот — явный LE-кодек (byte0 bits has_sel/is_block, byte1 affinity, 11×LE int32); `brd_edit_move`/`brd_edit_finish_caret` получили `now_us` (каждое caret-изменение переармят seal). Env: +`on_doc_note`.

**Тесты.** +33 кейса (итого 75): typing/overwrite/E3-паддинг/E4-таб/коалесцирование, enter+E5/E4, tab/outdent матрица, deletes все + undo-раунды, seal по виртуальным часам (подрезка/переарминг/undo-seal), notify (одна цепочка на транзакцию), sibling remap (два стейта на доке), convert/trim, dirty, OOM-контракт (fail_at: либо правка+notify, либо ничего), next-undecodable, sweep-расширение (pre/post bytes round-trips с can_undo-гейтом). `ctest -LE perf` 45/45.

**Семантика, вскрытая тестами** (win-оракул, записана в статус плана): undo каретки без снапшота для enter-группы садится в точку слияния; Ctrl+Y последней строки оставляет пустую строку; `brd_word_next` от начала слова возвращает его конец. Ожидания тестов скорректированы по фактическому (win-эквивалентному) поведению.
## 2026-11-20 — T1.3 выполнен: block/axis + clipboard-движок в brd_edit_state

**Порт.** `win_edit_block.c` целиком (1386 строк) и переносимый движок `win_edit_clipboard.c` переехали в `src/core/brd_edit_state.c` (+~1250 строк): SpanSet-арена + `brd_doc_replace_spans` одной группой, `block_row_span` (таб → пробелы по краям, широкий глиф целиком, past-EOL паддинг при vspace), ось Т14 (`axis_insert/backspace/delete/enter` со структурными collapse-фолбэками E6, join, сплит таба, stale-мега), `collapse_to_cell` (End/Home прямоугольника: EOL-клетка / первый непробельный затем 0 — win-оракул), `block_tab` (indent-zone со сдвигом прямоугольника / outdent-left с маской / текст → таб-стопы), копия прямоугольника (`clip_eol` политика — CRLF дефолт, mac LF в T5; NONE → политика), paste-dispatch (`es_paste_ex`): BLOCK → N==M/N==1 построчно / N≠M full-дубль VS Code, column-маркер → `es_paste_column` (EOF-рост одним op, выравнивание по широчайшей, overwrite-ветка), stream → txn + `brd_doc_insert_block` + индент-конверсия вторым op; санация внешних байт (`brd_sesc_sanitize_external`); clipboard-ops шов в env (`clip_get`/`clip_set`); 4 BLOCK_* команды в `BrdEditMove` + `exec_block_move` + Home/End-коллапс оживили T1.1-заглушки; публичный `brd_edit_tab(shift)` добавлен (план-пробел).

**Тесты.** +26 кейсов (итого 101): block copy (таб/широкий/короткие строки/vspace/EOL-политики/is_column), block delete/typing одной undo с восстановлением BLOCK, block move seeds/клэмпы, ось (typing с продвижением, backspace-join, delete построчный/структурный, enter, End/Home-коллапс, таб), block таб (indent-zone/outdent-left/текст), paste dispatch (stream 1+2 op, колонка с EOF-ростом, N==M/N==1/full-дубль, маркер vs plain trailing-empty, пустой клип), cut stream/block. `ctest -LE perf` — 45/45.

**Семантика, вскрытая тестами** (win-оракул): win держит caret cell-first всё время активного BLOCK (без этого cell_delta indent-zone ломается) — тестовый `es_install_block` воспроизводит; indent по AUTO-доминанте даёт пробелы (+4 клетки); insert_block кладёт хвост приёмника после последнего piece; `brd_word_next`/клеточные арифметики — по факту. Удаление прямоугольника [2,6) на "\tab" даёт "  " (таб расщепляется, полностью накрытые клетки удаляются).
## 2026-11-20 — Handoff TTY-линии после T1.3

**Снапшот.** `docs/notes/handoff_tty_t1_3_2026-11-20.md`: решения линии (консолидация в core, TTY-first, termios+ANSI без ncurses, команда `br4`), что готово (S0 + T1.1–T1.3: машина состояний ~2400 строк в `src/core/brd_edit_state`, 101 кейс, ctest 45/45), находки порта (wrap_state wiring, whole-line карта, break-модель, BLOCK cell-first, undo-каретки, seal µs, LE-кодек снапшота), инварианты, точки в дереве, backlog (T1.4 → T2 → T3 `br4` → T4 → T5 → T6), git-хронология. Следующий шаг — T1.4 (wrap-менеджмент/persist), потом T2/T3.
## 2026-11-20 — TTY T1.4: wrap-менеджмент, SCROLL_*, persist, diag в core

**Срез выполнен** (`7cd26b2`, план+аудит `bfa959b`): машина состояний
`brd_edit_state` закрыта целиком. План `plan_tty_t1_4_2026-11-20.md`,
аудит `audit_plan_tty_t1_4_2026-11-20.md` (все адреса вёркнуты; две
поправки: wrap-нота в `es_line_series_commit` — первым оператором;
del-нота применяется в `es_txn_note_delete`, ins/wrap_note — в
`es_txn_finish`, как в win). Реализовано: wrap-владение
(`es_wrap_ensure_layout/sync/measure`, anchor clear/reseat/apply,
`brd_edit_set_wrap` — toggle без now_us, seal не трогается;
`brd_edit_scan_step` — один квант за вызов: max_cells-шаг + wrap-скан
64 строк/8192 кластеров, платформа крутит бюджет;
`brd_edit_wrap_sync` с WRAP_SYNC_*-флагами — has_focus-гейт не
портируется), `es_wrap_note_edit(+_one)` с проводкой во все edit-пути
(delete_selection, txn note_delete/finish + `EsTxn.wrap_note` (ent_wrap
в обоих enter-путях), backspace/delete_fwd/delete_word/delete_line,
undo/redo (NET-нота перед notify), line_series_commit, apply_foreign),
`max_scroll_v` anchor-floor, SCROLL_* (6 команд) + NEXT/PREV_ERROR
(`brd_diag_next`, span → stream-селекция) в `brd_edit_cmd`,
`brd_edit_capture_persist`/`brd_edit_restore_persist` (source → cell →
bytes, restore не армит seal и не нотифицирует). Тесты: 19 кейсов
(101→120) — set_wrap on/off/idempotent, sync-флаги/пин топа,
anchor-удержание контента при скане, max_cells-шаг
(`brd_cells_max_prime`), typing/enter/merge/indent/undo под wrap,
sibling-wrap, SCROLL_*, persist round-trip/source-anchor/at-EOL/wrap-пин,
diag next/prev/no-errors.

**Находка для тестов wrap**: `brd_wrap_visual_to_row` (и reveal-путь)
меряют проходимые строки — абсолютные v_scroll-ожидания до скана
неустойчивы; anchor-инварианты формулировать относительно (контент топа
сохраняется; после скана v_scroll == точный `first_row` строки). Не
собирать тесты через `cmake --build -q` — молча тестируется старый
бинарь (дважды словил).

**Проверка**: полный набор 45/45 (`ctest -LE perf`), сборка без
предупреждений; src/platform не тронут. blockPage — при T5,
replace-wrap-сайты — с find-срезом T4.
## 2026-11-20 — TTY T2: примитивы `src/platform/tty/`

**Срез выполнен** (`b058106`, план+аудит `3beec38`): терминальные
примитивы без приложения, все headless. Модули: `tty_vmem` (прод-POSIX
VMemOps, mmap/mprotect/madvise с обтяжкой диапазонов до страниц;
тестовый `tests/posix_vmem.c` не тронут), `tty_decode` (байты → события:
xterm-легенда CSI/SS3/тильда-клавиши, kitty CSI u, modifyOtherKeys
CSI 27;m;c~, alt-префикс ESC+char, C0-нормализация ctrl+букв
(\x08 → BACKSPACE+CTRL, \x7f → BACKSPACE), resize-репорты CSI 8;r;c,t,
bracketed paste (закрыватель CSI 201~ держится копией префикса через
границы фидов), OSC 52-ответы → событие-владелец `BRD_TTY_EV_OSC52`
(malloc-байты, потребитель освобождает; коллектор растится до 8 МиБ);
ESC-alone решается только `tty_decode_flush`; инвариант «фид по 1 байту
== целиком» после merge-нормализации TEXT/PASTE-ранов), `tty_paint`
(cell back-buffer {cp, fg/bg 24-бит RGB|default, flags, width 1/2/0} +
diff → CUP/SGR/EL; `BrdTtyPaintState` — курсор+SGR терминала между
вызовами, хранится у платформы; EL только когда хвост до конца строки
полностью default, с защитным reset цветного фона; полный repaint при
resize), `tty_clip` (base64 + OSC 52 encode/query/decode, ST и BEL;
in-session store под швы `BrdEditEnv.clip_get/clip_set` с
column-флагом; OSC 52 text-only — маркер колонки живёт в store,
кросс-приложенческий column-paste деградирует в plain, реестр
расхождений design §6 дополнен), `tty_term` (ops-сейм raw_enter/
raw_leave/read_bytes/get_size/winch_pop; POSIX: cfmakeraw+VMIN=0/
VTIME=0, TIOCGWINSZ, SIGWINCH — хендлер только volatile sig_atomic_t),
`tty_file_io` (FS-owner: read с 2-NUL и BRD_MAX_FILE_SIZE, write_atomic
mkstemp+fsync+rename, write_direct, stat_ex/stat_equal, mtime в нс).
Policy: `tests/check_fs_policy_tty.cmake` — open-класс токенов только в
tty_file_io.c (fd-уровень read/write свободен — fd приходит только из
policy-guarded open), скан .c без заголовков (комментарий с «rename(2)»
в .h ловился как токен). CMake: `bred4_tty_test_objs` (NOT WIN32),
`bred4_add_tty_test` (label tty), ctest 45→51.

**Находки**: base64-декодер — pads==1 выбрасывает последний байт, не
средний (поймал round-trip на n=2); OSC-коллектор обязан нести полный
ран с префиксом ESC]52; utest-макросы не работают в хелперах (рекорд
test_edit_state) — в тестах tty либо fail-счётчик, либо тихие guard'ы.
Тесты не собирать через `cmake --build -q` (проверено на T1.4).

**Проверка**: полный набор 51/51 (`ctest -LE perf`), сборка без
предупреждений (-Werror), ядро и win/mac-слои не тронуты. Селект-таргет
`bred4_tty`/`br4`, главный цикл, alt-screen и CUA-таблица — срез T3;
мышь и темы→SGR-палитра — T4.
## 2026-11-20 — TTY T3.1: скелет br4 (план → аудит → реализация)

**План+аудит** (`55cd883`): T3 разделён на T3.1 (скелет приложения,
headless через fake-ops) и T3.2 (бюджетные лекс/diag-тики с
quiet-window, темы→палитра, OSC 52 emit/query + exec-фолбэк, evict,
приёмка Terminal.app — свой план). План —
`plan_tty_t3_1_2026-11-20.md`, аудит — `audit_plan_tty_t3_1_2026-11-20.md`;
в аудите подтверждены brd_wrap-сигнатуры, win diag-маппинг
(JSON/HTML/XML/CSS/CSV + jsonc-имена + CSV-диалекты), cell-first Col
statusline (win_edit_ctl.c:718), двухпроходный exec_hotkey, k_hotkeys
(Ctrl+PgUp/PgDn → SCREEN_TOP/BOTTOM, Alt+Z wrap), flo exit-формат.
Serena fs.search_for_pattern в сессии молча возвращал пусто — grep-фолбэк.

**Реализация** (`c77b084`, ~2060 строк): `tty_app.{c,h}` (цикл:
drain→decode→dispatch, brd_edit_tick, бюджетные brd_edit_scan_step 2 мс,
кадр по needs_paint, wait 16 мс → flush ESC-alone, EOF → quit без
промпта), `tty_main.c` (argv[1]→open, ошибки до alt-screen → stderr+1),
`tty_session.{c,h}` (open: tty_file_read_bytes→brd_file_from_mem→
brd_doc_from_file→prime→install→lang/diag attach→stat→flo_squeeze; save:
brd_doc_serialize→write_atomic→stat→saved_once→squeeze; diag-маппинг —
копия win_session без schema-слоя), `tty_render.{c,h}` (кадр из
cluster-карты: map_entry_at binary search по first_cell, tab→пробелы/
→, ESCAPE→× DIM, W=2 base+continuation, W≥3 + филлеры-пробелы,
selection/block REVERSE, statusline-правило cell-first Col как win),
`tty_keys.{c,h}` (таблица binds KEY/TEXT-cp, два прохода shift-blind,
Ctrl+A, Alt+8 invisibles — Ctrl+цифра в legacy xterm неотличима от
цифры, Ctrl+Q/Esc-цепь, dirty-промпт y/n/Esc, bracketed paste копится в
grow-буфере cap 256 МиБ → один brd_edit_paste_bytes). Alt-screen:
raw_enter→1049h→2004h, выход 2004l→1049l→raw_leave→`flo exit: %zu …`
в stderr (win-формат). CMake: прод-пар bred4_tty_objs/bred4_tty_app_objs
(конфиг-гейт FLO_DEBUG_MODE как у core) + test-пары, exe `bred4_tty`
(OUTPUT_NAME br4), `bred4_add_tty_app_test`; ctest 51→52 (test_tty_app,
17 кейсов).

**T2-поправки** (прецедент BrdTtyPaintState): `BrdTtyCell` получил
seq/seq_len/seq_hash (кластер целиком сырыми байтами по явному CUP —
NFD и ZWJ-цепи не теряют знаки; prev-копии хранят висячий указатель,
diff сравнивает hash+len и не разыменовывает); `BrdTtyOps` дополнен
write_out/wait_ms/now_us (POSIX: write-петля, poll на fd 0, EINTR→1,
POLLHUP→-1; CLOCK_MONOTONIC); декодер отдаёт содержимое paste как
EV_PASTE (было TEXT — T2-тест assert'ил PASTE, но ASSERT стоял до
REEXPECT-блока и не выполнялся; порядок проверок в BracketedPaste
исправлен — теперь реальные).

**Находки** (все отловлены тестами): ops.ud принадлежит реализации
сейма — фейк, приводивший ud к FakeOps при ud=приложение, писал в поля
BrdTtyApp (segfault в flo_live_state «DIRTY»-байтами); швы клипборда
берут ud из BrdEditEnv, а не ops. fill_row обязан бланкить строку
перед заполнением — без этого undo/скролл оставляли клетки прошлого
кадра. Хвост statusline читался за концом snprintf-строки (мусор стека);
«…» — 3 байта при 1 клетке: tail = room−3, иначе хвост деталей режется.
tty_app_install перезаписывал paste_eol=CRLF после загрузки — только
для нового дока (у загрузки paste_eol из первого EOL, brd_doc.c:731).
`tty_app_open(` ловился fs_policy как токен `open(` — переименовал в
`tty_app_load` (политика не ослаблялась). Ctrl+A забыл в первой
таблице; ESC+DEL декодер отдаёт TEXT{0x7f,ALT} — привязки undo/redo
дублируются cp-записями. Печать «X»+«Y» при now=0 сливается seal'ем в
одну undo-запись (undo снимает оба) — ожидания тестов пересчитаны.
utest ASSERT останавливает тест-функцию: проверки после последнего
ASSERT никогда не выполняются (нашёл по противоречию «тест зелёный, а
состояние красное»).

**Проверка**: полный набор 52/52 (`ctest -LE perf`), Debug сборка
clean (-Werror), ядро не тронуто, win/mac-слои не тронуты. Запуск br4 в
Terminal.app — по явному разрешению автора, не гейт среза (гейт T3.2).
## 2026-11-21 — TTY T3.2: сканы, палитра, клипборд (план → аудит → реализация)

**План+аудит** (`1591bb6`): `plan_tty_t3_2_2026-11-21.md` — порт win
scan-тика (бюджеты/quiet-window/prime), палитра, OSC 52 + exec-фолбэк,
evict, приёмка Terminal.app; аудит подтвердил все константы
(win_edit_internal.h:30-59), k_dark (win_theme.c:39-68),
apply_lex_styles, diag/statusbar API, EVICT-таймер, quiet-touch-сайты,
policy-токены. Попутно решено: меню — в T4 (решение 21.11), минибуфер
с Tab completion + MRU-подсказками (`brd_mru`/`brd_find_prefs` в core),
реестр отличий br4 от GUI — roadmap §3.1.

**Реализация** (`29c9059`, ~1380 строк): `tty_scan.{c,h}` — тик по
win-порядку: бюджетный `brd_edit_scan_step` → quiet-gate 120 мс
(touch на каждое событие ввода) → `lex_step` (пин owner=1,
`brd_lex_scan_to` с адаптивным чанком 64 Б…64 КиБ вокруг цели 2 мс,
бюджет 5 мс; repair ≤3 мс; репейнт-триггеры: repaired, ватермарк
пересёк полосу, переход pending, троттл 50 мс) + diag (2 мс, gen-change
→ repaint) → evict раз в 1000 мс (band видимого viewport, 4096);
prime при открытии (пин + 40 мс скан + diag 16 мс + repair).
`tty_theme.{c,h}` — dark-таблица = RGB-конверсия win k_dark (VS Code
Dark+), **слоты = kind−1** (win-конвенция: style=kind+1, brush slot =
style−2 — поймал -Werror array-bounds на K_INVALID=15 при SYNTAX
_COUNT=15); только fg — bg терминала остаётся default всюду; квантование
256 — чистая функция (куб 6³ + gray ramp, оба кандидата по
квадрату расстояния), painter-режим `color256` (`38;5;n`,
env `BR4_TTY_COLOR=256`; дефолт truecolor — Terminal.app умеет 24 бит,
COLORTERM не выставляет). Рендер: спаны строки → цвета, diag-спаны →
UNDERLINE + error fg (без SGR 58 — упрощение), скобки (brk_kind≠0) →
bracket fg, статуслайн + `×N`/`bin`/`N err[+]`/`scan NN%`.
`tty_clip_exec.{c,h}` — exec-фолбэк: бэкенд-сейм для тестов, prod popen;
проба инструментов через READ-сторону (write-проба pbcopy с пустым
stdin ОЧИСТИЛА бы буфер — отловлено до коммита), порядок
pbpaste→xclip→xsel, кэш выбора. Паста: empty store + `osc52_available` →
query `?` + pending (deadline 300 мс); EV_OSC52 → decode → store+paste;
таймаут → exec и запомнить «терминал молчит» → дальше сразу exec.
Copy → OSC 52 emit всегда. F8/Shift+F8 → NEXT/PREV_ERROR. Сигналы
SIGINT/SIGTERM/SIGHUP → флаг → штатный выход (raw_leave/rmcup).
Policy: `popen(` (подстрока `open(`) разрешён только в tty_clip_exec.c
(фиксированные argv — pbpaste/xclip/xsel с флагами, пользовательские
данные в команду не попадают).

**Находки**: конвенция палитры (см. выше); JSON-грамматика красит
true/false как CONST (0x4FC1FF), не KEYWORD; скобочное матчирование —
языковое (brd_lang_brackets): на plain-тексте пары нет — тест переведён
на JSON-файл; тестовые файлы через tty_file_write_direct с неверной
длиной (хвостовые NUL) делали файл «бинарным» (0x00 в первых 8 КиБ) →
lang NONE → нет лекс/diag — caught by count==0; paste поверх активного
выделения замещает его (win-паритет) — ожидания теста переписаны;
utest ASSERT прерывает тест-функцию — прошлогодняя ловушка с REEXPECT
после ASSERT.

**Проверка**: полный набор **54/54** (`ctest -LE perf`; 52→54:
test_tty_scan, test_tty_theme; test_tty_clip/app/paint расширены),
policy green (popen-исключение), сборка clean (-Werror). Приёмка в
Terminal.app (byte-identical round trip, цвета, OSC 52 в iTerm2,
фолбэк pbpaste) — по явному разрешению автора; не гейт коммита.
## 2026-11-21 — фикс дрейфа кластеров в tty-рендере

**Диагноз** (приёмка foo3.txt в Terminal.app, скриншот от автора): отрисовка
кластеров уезжала правее модельных клеток и каретки. Замеры по пикселям
скриншота (px/col=15 откалиброван по ASCII-строке) показали: grid/kana
kanji/keycap/flags идеальны, а skin/family уезжают накопительно. Симуляция
дрейфа воспроизвела все 9 позиций двумя параметрами терминала: skin-модификатор
+2 клетки, ZWJ в цепочке +3 (family 8→26→39→47 точно). Корень:
`paint_run` (tty_paint.c) вёл трекинг колонки `st->ccol` и пропускал CUP при
совпадении — т.е. доверял терминальному advance, хотя дизайн («advance
терминала не доверяется») требовал явного позиционирования. Halfwidth-катакана
в Terminal.app даёт advance 2 (модель 1), невидимки 0 (модель 2) — те же
следствия. Модель ширин core (`brd_cluster.c`/`brd_width.c`) и каретка не
виноваты; core не трогался.

**Фикс**: `paint_run` после эмита клетки с негарантированным advance
(`seq_len>0 || cp>0x7F || width!=1`) сбрасывает `have_pos` — следующая клетка
получает явный CUP с модельной колонкой; чистые ASCII-прогоны сохраняют трекинг
(байты не растут на обычном тексте). Терминал-агностично.

**Тесты**: `FirstFrameSnapshot` обновлён (你a → 你 + CUP + a), новые
`WideAdvanceReanchored` (wide-база+филлер+ASCII) и `NarrowNonAsciiReanchored`
(ｱ и ZWJ-seq + ASCII: CUP перед соседями, но не перед самой seq-клеткой на
трекинге). Полный набор **54/54** (`ctest -LE perf`).

**Верификация на живом эмите**: pty-харнесс (pty.fork + TIOCSWINSZ 125x31 +
SIGWINCH, Ctrl+Q через 0.8 с) снял поток br4 на foo3.txt; чекер инварианта
«после не-ASCII глифа следующий текст только через CUP» — **0 нарушений**; CUP-
колонки всех строк совпали с моделью. Попутные факты: под `script` pty остаётся
без размера (TIOCGWINSZ row=0 → get_size=false → клетки не выделены, кадра нет,
а caret-CUP печатается как `\x1b[0;0H` (row=-1 из-за vp.rows=0) — для захватов
нужен харнесс с явным размером; при отсутствии stdin-байтов br4 не выходит по
EOF под script (read_bytes глотает EIO) — сигнал quit обязателен. Также план
подтвердил: «голые» ⚠/❤/© в модели 2 клетки (default ширины), позиции vs-строки
модельные.

**Проверка приёмки**: автору — перезапустить br4 в Terminal.app: skin/family/
halfwidth встанут по клеткам, каретка на ら совпадёт с глифом; хвосты цепочек
(филлеры) стираются независимо от advance терминала.

## 2026-11-21 — хвост ZWJ-цепи за модельными клетками (Terminal.app)

**Диагноз №2** (приёмка после первого фикса, скриншот автора): в skin-строке
каретка в конце строки, а правее неё «лишний» ноутбук 💻. Замеры нового
скриншота: все кластеры уже на модельных позициях (первый фикс работает,
invariant 0), но **Terminal.app не лигатурует ZWJ-цепочки** — рисует их по
компонентам: 👩🏻‍💻 = персона@15-16 + skin-модификатор (advance 2, без чернил) +
ZWJ (0) + ноутбук@19-20. Модель отводит цепи 4 клетки (base+филлеры 17-18),
поэтому второй компонент цепи выпадает за зону стирания: у tech1 ноутбук
затирался следующей персоной, у tech2 (последняя цепь строки) выживал на
клетках 24-25 — правее каретки. family/keycap/vs/flags чисты (у family advance
совпадает с моделью). Сопутствующее: halfwidth-катакана Terminal.app считает
широкой и бампает CUP в «половинку» предыдущего глифа (ｲ@13 вместо 12) —
косметика из реестра отличий «ширины кластеров», без терминальных таблиц ширин
не лечится; «голые» ⚠/❤/© модель держит 2-клеточными — одноклеточные зазоры
ожидаемы.

**Фикс №2**: в `paint_run` после эмита seq-клетки — guarded EL: от `c+width` до
первой нестираемой клетки (стираемые = default-клетки и пробельные
cp 0/0x20 без флагов и с default bg — визуально пустые) шлётся
`CUP+EL`. Затирает зону переполнения терминальной раскладки; филлеры
дорисовываются после EL как раньше; при REVERSE-селекте перед EL — SGR-сброс
(иначе инвертированная полоса). ASCII-прогоны не затронуты.

**Тесты**: `SeqStrayTailErased` (цепь+филлеры → EL до дорисовки филлеров),
`SeqStrayTailKeptWhenContent` (контент следом → EL нет), 
`SeqStrayTailErasesWithAttrReset` (REVERSE → `\x1b[0m` перед EL);
`SeqBytesEmittedVerbatim` дополнен EL. Полный набор **54/54**.

**Верификация**: pty-захват нового билда на foo3.txt — после tech1
`\x1b[7;18H\x1b[K`, после tech2 `\x1b[7;23H\x1b[K` (зона ноутбука 24-25
стирается), invariant 0. Автору: перезапустить br4 — «призрачный» 💻 за
кареткой исчезнет.

## 2026-11-21 — UI-приёмка T3.2 в Terminal.app (завершена)

**Приёмка гейта T3.2** пройдена живьём в Terminal.app (125×31) через computer
use, все прогоны завершились `flo exit: 0`. **Рендер foo3.txt**: кластеры на
модельных клетках, «призрачного» 💻 за кареткой больше нет (фикс №2 работает),
каретка в конце skin-строки чиста; статусбар — путь/Ln/Col/UTF-8/Mixed/Plain
Text. Попутно замеры подтвердили два ожидаемых отличия (не дефекты):
halfwidth-катакану Terminal.app считает широкой и бампает CUP в половинку
предыдущего глифа (ｲ на клетку правее); «голые» ⚠/❤/© модель держит
двухклеточными — одноклеточные зазоры после них.

**Правка/сохранение**: ввод+Enter+^S → файл совпал с эталоном байт-в-байт
(`cmp`), LF-концевики сохранены. **Цвета/диаг/скобки**: tsconfig.json — ключи,
строки, true/false=CONST; `//`-комментарий подчёркнут, статус `JSON | 1 err`;
скобочная пара `{}` подсвечивается при движении каретки (на открытии кэш
пуст — только после первого движения). invalid_tokens.json — 8 подчёркнутых
ошибок, `JSON | 8 err`.

**F8**: в Terminal.app F-клавиши до приложения не доходят (известный нюанс
macOS Terminal — автор подтвердил: у mc то же самое); уровень приложения
верифицирован pty-харнессом — каждый `\x1b[19~` переводит каретку на
следующую ошибку (CUP 2:20 → 3:22).

**Клипборд**: Ctrl+A даёт REVERSE-выделение; Ctrl+C кладёт текст в store и
эммитит OSC 52 (Terminal.app его игнорирует — pbpaste показывает старый
буфер, ожидаемо); Ctrl+V в той же сессии раунд-трипит из store; свежая
сессия с пустым store → query → 300 мс → exec-фолбэк вставил строку из
pbcopy ✓. Промпт `Save? (y/n/Esc)` живой: y=save+quit, n=discard (файл не
изменился), Esc=назад в редактор.

**Найден и исправлен дефект dirty-семантики**: `brd_edit_dirty` возвращал
`saved_once || hist.pos > 0` — quit после успешного ^S всегда спрашивал
сохранение, а статус `M` не гас never. Аудит win 30.10 фиксирует
единственный предикат — `content_version != saved_version`. Введены
`saved_version/has_saved` в `BrdDoc` + `brd_doc_mark_saved` (stamp на
успешном сохранении); первый вариант на `hist.pos` отбракован тестом:
undo-merge не двигает `hist.pos`, слитные правки после сохранения выглядели
чистыми. Тесты: `SaveRoundTripByteIdentical` (dirty false после save, true
после правки), `DirtyHelper` (win-parity: undo тоже бампает версию).
Полный набор **54/54**.

**Сборочный факт**: правки core-заголовков, читаемых Swift, не триггерят
пересборку Swift-.o — layout-mismatch и SIGTRAP «Not enough bits» в
mac-тестах; лечение `find build/CMakeFiles -name '*.swift.o' -delete`
(факт — в memo/facts-macos.md; постоянный фикс зависимостей — кандидат).
Нюанс CUA: pressKey для одиночных букв в Terminal.app недоставлялся (`y` в
промпте молчал при живых чордах/Esc) — надёжнее `typeText`. F8/Shift+F8
живьём не проверены — известное ограничение Terminal.app.

## 2026-11-21 — поправка: F8 в Terminal.app работает

Поправка к приёмке выше: заявление «F-клавиши до приложения не доходят» —
неверно. Профиль Basic в Terminal.app содержит штатные маппинги F1–F17 →
xterm-последовательности (`F8 → \033[19~`, ⌃F8 → `\033[24~` — скрин настроек
автора); декодер br4 мапит `case 19` в `BRD_TTY_KEY_F8` — цепочка совместима.
Проверено живьём: `cat -v` в шелле получает `^[[19~` на каждое нажатие F8, а
в br4 на invalid_tokens.json два F8 перевели каретку на `Ln 2` и `Ln 3`
(`8 err`), ошибочный спан подсвечивается инверсией. Ранний синтетический F8
через CUA не долетал из-за доставки события (окно настроек было в фокусе /
AX-путь), не из-за терминала. Замечание автора про mc относится к mc самому
(его termcap/expectations), не к драйверу клавиш. Единственный внешний
фактор — если системная раскладка превращает F8 в медиа-клавишу (на Mac mini
с внешней клавиатурой настройки «Use F1… as standard function keys» нет —
строка скрыта для клавиатур без встроенных; тогда Fn-режим решает на месте).

## 2026-11-21 — ревизия клавиш mac-GUI (системные F-клавиши)

**Контекст**: на машине автора аппаратные F8/F6 заняты системой (Apple
Music, Focus) — системное поведение решено не менять, mac-GUI привёл в
соответствие. Ревизия по `docs/keys_mac.md` + win-источнику
(`win_edit_edit.c`: `F6→FOCUS_NEXT_PANE`, `F8/⇧F8→NEXT/PREV_ERROR`;
`win_main_menu.c`: `F3/⇧F3→find`): единственный конфликт —
**F8/⇧F8 (проблемы)**; `F3/⇧F3` на mac давно переведены на
`⌘G/⇧⌘G`, `F6` (split/фокус панели) — menu-only с самого порта, прочие
аккорды (`⌘/⌃/⌥…`) с системными не пересекаются.

**Фикс**: пункты `Edit → Next/Previous Problem` — menu-only (keyEquivalent
снят; `NSMenuItem(title:action:keyEquivalent:)` требует явный аргумент —
пустая строка). Обработчик `F8` в `keyDown` сохранён для клавиатур, где
F-клавиши доставляются (fn-режим, PC-раскладки) — win-паритет не теряется.
Документы: `keys_mac.md` (таблица Диагностика + parity-строка `F8`),
реестр расхождений §6 (design_edit_state_core — запись «решено 21.11, в T5
не требует»). ctest **54/54**. В TTY-линии ничего не менялось: F8 в
Terminal.app доставляется на клавиатурах, отдающих F-клавиши (живой тест
позавчерашней приёмки), на медиа-клавиатурах — через fn-режим самой
клавиатуры; системный флаг `com.apple.keyboard.fnState` на машине не
записан (проверено `defaults read`), Karabiner F-клавиши не ремапит.
