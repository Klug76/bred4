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
