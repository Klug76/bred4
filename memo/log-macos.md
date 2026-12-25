## 2026-12-23 — mac: широкие/эмодзи-глифы вписываются в слот (CoreTextGrid.slotFit)

**План и аудит.** `docs/notes/plan_emoji_slot_mac_2026-12-23.md` (ред. 1 → ред. 2) и `docs/notes/audit_plan_emoji_slot_mac_2026-12-23.md` (вердикт changes-required → правки внесены в ред. 2). Аудит поймал блокирующий регресс: `cellW` снапится до 1/3 px, поэтому натуральный advance ASCII на 1x (`7.8267` vs `7.6667`), 3x, 12/15 pt @2x и печати 10 pt @4x чуть больше `boxW`; правило `advance > boxW` масштабировало бы все ASCII-глифы (`~0.98`) и рвало батчинг печати. Добавлен допуск `fitTol = 0.5`.

**Замеры (проба вне repo, `/tmp/bred4_emoji_probe`).** Menlo 13 pt @2x: `cellW = 15.667`, слот 2 клеток `31.333`; стандартные эмодзи (`😂`, `🚀`, `❤️`, `👍🏽`, ZWJ/флаги) — AppleColorEmoji advance `26.0`, ink `[0.156, 26.156]` — влезают в слот (исходный тезис backlog про перекрытие эмодзи на Menlo не воспроизводится). Скан `U+0020..U+2FFFF` против `brd_width_cells`: 2864 кодпойнта с `advance > boxW` (1902 с `cells=2`: `U+0604` 69.03, `U+1F747` 36.49, `U+0531` 21.61 при 15.67), плюс 152 ink-only (комбинирующие/прекомпозитные, максимум 11.06 px у `U+20DE`) — ink-only остаётся вне объёма.

**Реализация.** `CoreTextGrid.slotFit(advance:boxW:)`: `advance <= boxW` → центрирование `(boxW-advance)/2`; `boxW < advance <= boxW + 0.5` → без изменений; `advance > boxW + 0.5` → `scale = boxW/advance`, `xOffset = 0`. В `drawUnit` для одно-глифового `UnitShape`: scaled-ветка — `batch?.flush(ctx:)` до `saveGState`/клипа, клип `CGRect(x: x, y: baselineY - metrics.descent, width: boxW, height: metrics.lineH)`, `translate/scale/translate` вокруг `(x, baselineY)`, `drawShape`, `restoreGState`; иначе `x + xOffset` в `batch.append`/`drawShape`. Много-глифовые юниты и компоненты GB11 после первого не меняются. Попутно уточнено: GB11-семейство рисуется по компонентам (первый `U+1F469` — 1 глиф, далее `ZWJ+эмодзи` — 2 глифа).

**Тесты.** `tests/test_render_mac.swift` — `testUnitSlotFit`: арифметика `slotFit` (центр/равно/`+0.25` допуск/`+0.5` масштаб/нули), ASCII `scale == 1` для Menlo 13@1x/2x/3x, 12/15@2x, 10/12/13@4x, узкий бокс `M` (`cellW/2`) — ink внутри слота, батч пуст (`drawCalls == 0`), центрирование `M` и `∀` в 2-клеточном слоте, `😂` в 2 клетках и scaled в 1 клетке, `U+0604` scaled, 1x ASCII остаётся в батче, batch/non-batch parity на `A + узкий M + B`, GB11-семейство `👨‍👩‍👧‍👦` — ink внутри своих 8 клеток. `tests/test_print_mac.swift` — `testGlyphBatchParity` + кейс `"A \u{0604} B\n"` (wide fallback в печати).

**Проверка.** `./build.sh Debug` — exit 0, Swift-предупреждений нет; `ctest --test-dir build -R "^(test_render_mac|test_print_mac|test_view_mac)$"` — 3/3 passed; полный `ctest --test-dir build -LE perf --output-on-failure` — **79/79 passed** (79.5 с). Обновлены `docs/PLAN.md` (backlog, P3.2, таблица рисков), `docs/ARCHITECTURE.md`, `memo/facts-macos.md`; этот лог начат после переноса старого (>40 КБ) в `archive/memo-log-macos-2026-12-23.md`.

## 2026-12-23 — GUI-приёмка mac: slot-fit широких/эмодзи-глифов

**Запуск.** По просьбе автора `open -n build/bred4.app --args /tmp/bred4_gui_accept_2026-12-23/slot_fit.txt` (CUA; App Support предварительно сохранён в `/tmp/bred4_appsupport_backup_gui2_2026-12-23` и восстановлен после).

**Проверка.** Фикстура: строка `|😂|🚀|❤️|👍🏽|你|中|`, `|A|U+0604: ؄|B|`, `|👨‍👩‍👧‍👦|🇺🇦|1️⃣|©️|`, ASCII. Все широкие глифы/эмодзи центрированы в своих 2-клеточных слотах, не перекрывают соседние клетки и `|`; `U+0604` (широкий fallback) масштабирован и остался внутри своего слота; GB11-семейство разложено по 4 компонентам в 8 клетках; статус `Ln 1, Col 1   U+007C   UTF-8   LF` без диагностик; файл не изменялся. Дополнительно `BRED4_MAC_PNG`-рендер той же фикстуры (`build/test_render_mac`, exit 0) подтвердил пиксельно. `Cmd+Q` → unified log `flo exit: 0 live blocks, 0 bytes` (16:03:02); App Support восстановлен.

## 2026-12-23 — mac: хвост Settings-паритета (indent, reload, display)

**План и аудит.** `docs/notes/plan_mac_settings_parity_2026-12-23.md` (ред. 1 → ред. 2) и `docs/notes/audit_plan_mac_settings_parity_2026-12-23.md` (вердикт changes-required → правки внесены в ред. 2). Аудит поймал: перевёрнутый маппинг `reload_on_activate` (Win: 0 notify, 1 ask, 2 auto; default 2), notify должен уведомлять и о missing/inaccessible без alert, detached-панели `install` не получали vspace, нужна Win-логика `repairAfterTabChange`, независимое применение display-тоглов, валидация строк в store, effective language для дефолтов indent и UI/тест-детали.

**Реализация.** `SettingsStore`: `tabSizeOverrides`/`indentOverrides`/`reloadMode` в `MacSettings`/`SettingsPatch`/clamp; чтение ключей до значения (`indent.<ext>=auto|spaces|tabs`, `auto` снимает override; `tab.`/`indent.` вне диапазонов игнорируются; `vspace` читает `1|0` и `on|off`; `[settings] reload_on_activate=0|1|2`); запись `[indent]` через `brd_ini_w_key_escaped`, `[settings]`; резолвер `indent(forPath/forExtension:language:)` по `brd_indent_defaults` + effective language (`session.language` или `autoLanguage`); default-prune сеттеры `setTabSize`/`setIndentMode`/`setVspace`/`setIndent`/`setTypeOverrides`, `clearTypeOverrides`, `parseTabSize`, санитайз `/`,`\` в ext. `DiskPolicy`: `MacReloadMode.notify` + маппинг `settingValue`, `.notify` для любого расхождения. `MacSession.applyIndent`/`indentLanguage`; `EditState.repairAfterTabChange` (BLOCK/vspace/goal по `win_edit_set_tab_size`) + `showHighlightBrackets`; `EditView.caretInViewport`/`applyIndent` (rowCache/syncWrap/reveal/scan) и `applyDisplay` на 5 полей без early return. `AppController`: `applySessionPolicies` (язык + indent/vspace + display + `documentDidChange`, sync Settings окна), `checkDiskOnActivate` с режимом и `.notify` (без alert), смена режима сбрасывает `lastDiskNotice`, `install`/`showSplit`/`toggleVirtualSpace` на общем резолвере, sync display-тоглов. `SettingsWindow`: reload popup (`Reload automatically` tag 2 / `Ask` 1 / `Notify` 0), `Tab size`/`Indent`/`Virtual space`, `Crosshair`/`Highlight Brackets`, Apply одним `setTypeOverrides`, Remove чистит все пять, повторная загрузка контролов при смене File type, высота по `fittingSize`, `show(forPath:language:)`/`syncIndent`/`refreshSession`.

**Тесты.** `test_session_mac`: новые `testSettingsIndentStore` (пути/языки, strings/auto, invalid/out-of-range, prune, clear, setTypeOverrides, weird ext, parseTabSize), `testIndentApply`; `testDiskPolicy` (notify clean/dirty/missing/inaccessible/lastNotice + mapping/default); `testSettingsMerge` (tab/indent/reload merge). `test_view_mac`: `testSettingsDisplaySync` на 5 полей + независимость, новый `testIndentSettingsApply` (cell/caret, vspace-каретка, wrap reflow, split). **Проверка:** `./build.sh Debug` — чисто; полный `ctest --test-dir build -LE perf` — **79/79 passed** (93.6 с). Обновлены `docs/ARCHITECTURE.md`, `docs/keys.md`, `memo/facts-macos.md`.

**Сборка (важно).** После расширения `MacSettings` Swift-incremental оставил старый `test_print_mac.swift.o` (15:50) при новом `SettingsStore.swift.o` — SIGSEGV в `SettingsStore.clamp` из `test_print_mac`; после `ninja -C build -t clean && ./build.sh Debug` тест зелёный. Живая GUI-проверка нового окна Settings не запускалась (нужно разрешение автора).

## 2026-12-23 — GUI-приёмка mac: Settings-паритет (indent, reload, display)

**Запуск и бэкап.** По просьбе автора проведена живая GUI-приёмка этапа 2. Перед запуском `./build.sh Debug` (mac-исходники были новее бинаря, пересборка 32 шага, чисто). App Support сохранён в `/tmp/bred4_appsupport_backup_gui3_2026-12-23` и восстановлен после (`diff -rq` с бэкапом пуст). Инстансы запускались `open -n build/bred4.app --args <фикстура>`; фикстуры — `/tmp/bred4_gui_accept_2026-12-23/{settings_parity.txt,brackets.c}`, на диске не менялись.

**Окно Settings.** Открыто через Bred4 → Settings…: 679×511, все новые контролы видны без обрезки — reload-попап `Changed on disk:` (Reload automatically / Ask before reloading / Notify only), чекбоксы Crosshair и Highlight Brackets в блоке display, строка `Indentation: tab size [4] indent [Auto] Virtual space`, Apply/Remove и нижний hint целиком. AX-дерево — 48 элементов.

**Reload popup.** Выбор Notify only записал `[settings] reload_on_activate=0` сразу; после перезапуска попап показывает Notify only.

**Apply и немедленный эффект (txt).** Tab size 2, Indent Tabs, Virtual space on → Apply записал `[indent] tab.txt=2`, `indent.txt=tabs`, `vspace.txt=1`; ширина табов в редакторе сразу сузилась с 4 до 2 клеток; Enter в конце строки с табом вставил таб (новая строка `→`, затем Undo → Save снова disabled). После снятия Word Wrap 13×Right из Ln 1 Col 1 дал `Ln 1, Col 14` — каретка ушла в пустоту за EOL (vspace применён сразу); при включённом wrap vspace не срабатывает ожидаемо (`brd_edit_move.c`: vspace только без wrap). После перезапуска все три значения восстановлены (Settings: 2 / Tabs / Virtual space=1; визуально ширина таба 2).

**Remove (txt).** Удалил все пять override: `[indent]` исчез из `settings.ini`, контролы вернулись к дефолтам (tab 4, Auto, Virtual space off), ширина табов в редакторе сразу вернулась к 4 клеткам; 13×Right снова переходит на `Ln 2, Col 1` (vspace off немедленно).

**Display-чекбоксы.** Crosshair off → `crosshair=0`; пиксельный дифф скриншотов (полоса строки каретки + столбец) 26 629 px. Highlight Brackets: для `.txt` подсветка не рисуется — у Plain Text (`BRD_LANG_NONE`) в ядре нет bracket-pairs; на `brackets.c` с кареткой на `{` (`Ln 2, Col 1 U+007B`) видна голубая пара `{`…`}` (дифф ON/OFF 595 px, после off плашки `{`/`}` исчезли, `highlight_brackets=0`); состояния ON→OFF и `crosshair=0`/`wrap=0` пережили перезапуск. Word Wrap off сразу убрал перенос длинной строки. Нюанс фокуса: после закрытия Settings редактор теряет key-focus (`es_bracket_refresh` чистит пару до клика в редактор).

**Чистый выход.** Три инстанса завершены Bred4 → Quit Bred4; unified log `com.bred4.app`: `flo exit: 0 live blocks, 0 bytes` (17:58:06 pid 41379, 17:59:35 pid 41610, 18:01:07 pid 41650). App Support восстановлен из бэкапа — `settings.ini` снова исходный (`crosshair=1`, `highlight_brackets=1`, `wrap=1`, без `[indent]` и `[settings]`).

## 2026-12-23 — Тест BLOCK-каретки при смене tab size (mac)

**Тест.** В `tests/test_view_mac.swift` (`testIndentSettingsApply`) добавлен BLOCK-сценарий: фикстура `"\tabc\n\tabc"` (`fixture.c`), `beginBlock(0, 1)`/`extendBlock(1, 5)` — активный угол в клетке 5 (byte-col 2 при tab 4); смена tab size 4→2 через `MacSession.applyIndent` + `EditView.applyIndent` пересчитывает `caret_col` по клетке (past EOL → 4), сохраняя `sel_mode == BRD_SEL_BLOCK`, выделение и `caret_cell`; возврат 2→4 мапит обратно в 2. Закрыт пробел покрытия ветки `EditState.repairAfterTabChange` для BLOCK (обычная/vspace-каретка, wrap и split уже были покрыты).

**Проверка.** `./build.sh Debug` — чисто; `ctest --test-dir build -R '^test_view_mac$'` — passed; полный `ctest --test-dir build -LE perf --output-on-failure` — **79/79 passed** (80.95 с).

## 2026-12-23 — mac: общий ink-aware fit одно- и много-глифовых юнитов

**Контекст.** После этапа 1 (`slotFit` по advance) остались два остатка: ink-only перелив 152 кодпойнтов (`advance <= boxW`, но ink шире слота: `#` +0.11 px, `U+0104` +0.18 px, прекомпозитные греческие ~1.1–1.2 px, одиночный `U+20DE` advance 0 / ink right ~24.6 px при слоте 15.67) и много-глифовые юниты/компоненты GB11 (suffix-раскладка по advances: `ZWJ+👩` ставился к правому краю слота 31.333 → ink right 31.489, перелив ~0.16 px; combining-кластер `x◌́` отправлял mark в `x + boxW`). Реализован общий фикс по плану `docs/notes/plan_glyph_unit_fit_mac_2026-12-23.md`.

**Реализация.** `CoreTextGrid.UnitShape` хранит `offsets` (`CTRunGetPositions`), `advance` (`CTLineGetTypographicBounds`) и ink-bounds (`CTLineGetBoundsWithOptions(.useGlyphPathBounds)`, пустой ink → `[0, advance]`); custom init с natural-дефолтами. Новый `slotFit(advance:inkMin:inkMax:boxW:)` (старый делегирует с `[0, advance]`): центрирование по advance + минимальный сдвиг при ink-переливе ≤ boxW, масштаб `boxW/inkW` при ink > boxW и при zero-advance, `advance > boxW + 0.5` → `boxW/max(advance, inkW)` + клип; снап-допуск 0.5 px сохранён. `drawUnit` применяет fit ко всем юнитам; `drawShape`/`GlyphBatch.append` ставят глифы по natural offsets, scaled-ветка — `flush`/`saveGState`/клип/трансформ вокруг `(x + xOffset, baseline)`. `drawClusters`/`PrintPainter`/page-cache не менялись.

**Тесты.** `testUnitSlotFit`: ink-арифметика (shift/scale/zero-advance/wide-ink), `U+0104` в клетке, `U+20DE` scale + ink внутри, combining `x◌́` (2 глифа) внутри клетки, GB11 `ZWJ+👩` bitmap == одиночный `👩` + batch parity (1 draw call, 2 глифа). `test_print_mac` `testGlyphBatchMultiRun` обновлён под `offsets`; `testGlyphBatchParity` покрывает GB11/combining/wide fallback. Обновлены `docs/ARCHITECTURE.md`, `docs/PLAN.md`, `memo/facts-macos.md`.

**Проверка.** `./build.sh Debug` — чисто; `ctest -R "^(test_render_mac|test_print_mac|test_print_accessory_mac|test_perf_mac)$"` — 4/4; `ctest -L perf` — 2/2 (strict-perf ок); полный `ctest -LE perf --output-on-failure` — **79/79 passed** (81.87 с).

## 2026-12-23 — GUI-приёмка mac: общий ink-aware fit глифов

**Запуск.** По просьбе автора: `open -n build/bred4.app --args /tmp/bred4_gui_accept_2026-12-23/unit_fit.txt`; App Support сохранён в `/tmp/bred4_appsupport_backup_gui4_2026-12-23` и восстановлен после (`diff -rq` пуст). Фикстура (`gen_unit_fit.py`): `|😂|🚀|❤️|👍🏽|你|中|`, `|A|U+0604: ؄|B|`, `|👨‍👩‍👧‍👦|🇺🇦|1️⃣|©️|`, `combining: x́ ÿ b̈`, `|Ą|#|∀|U+0104: Ą|`, одиночный `U+20DE`, ASCII-строка.

**Проверка.** Эмодзи/CJK/флаг/keycap/© центрированы в 2-клеточных слотах, `|`-разделители не перекрыты; wide fallback `U+0604` масштабирован и остался в своём 2-клеточном слоте; GB11-семейство разложено на 4 компонента по 2 клетки, все внутри слотов без наездов; combining-кластеры `x́`/`ÿ`/`b̈` рисуют диакритику над базовыми буквами (не в правом краю слота); `Ą`/`#`/`∀` в клетках; одиночный `U+20DE` масштабирован и умещается в 1-клетке; ASCII-строка обычной ширины. Статус `Ln 1, Col 1 U+007C UTF-8 LF`, Save disabled.

**Выход.** Bred4 → Quit Bred4; unified log: `flo exit: 0 live blocks, 0 bytes` (18:47:14 pid 43315). App Support восстановлен 1:1 из бэкапа.

## 2026-12-23 — mac: вертикальный клип scaled-юнита — accepted limitation

**Замер.** Menlo 13 pt @2x: `ascent = 25`, `descent = 7`, `lineH = 32`; `U+1F747`: advance `36.49` при слоте `31.33` → `scale = 0.859`; inkY `[-8.39, 5.80]` → после масштаба `[-7.21, 4.98]` против полосы `[-7, 25]` → срез **0.21 px** снизу (`U+0604`/эмодзи — без среза). Затрагивает только scaled-юниты с вертикально-экстремальным fallback; 0.21 физического px (~0.1 pt) антиалиасинговой кромки.

**Решение.** По рекомендации автора принято как **accepted limitation**: не чиним, строгий клип по полосе ряда сохраняется (расширение клипа нарушило бы изоляцию строк); вернуться при реальной жалобе на обрезанный вынос или переделке вертикального клипа. Отмечено в `docs/PLAN.md`, `docs/notes/plan_glyph_unit_fit_mac_2026-12-23.md`, `memo/facts-macos.md`.

## 2026-12-23 — mac: паритет ширины гуттера с win32

**Код.** По handoff `handoff-2026-12-23-204718.md` (win32-часть `73cc8f0a`): `EditGeometry.gutterWidth` считает `digits = max(1, разряды line_count) + 1` и возвращает `(digits + 2) * metrics.digitW + gutterRule`; жёсткий `gutterPad = 6` удалён, паддинг номера — одна цифровая клетка `metrics.digitW` с каждой стороны, `gutterRule` остаётся 1 физическим px. `RowPainter.drawGutter`: `rightEdge = gutter - metrics.digitW`; `drawDiagBadge`: `padX = min(2 * unit, max(1, metrics.digitW - unit))` (фактический кламп для Menlo не изменился). Ширина: 1–9 строк — 4 клетки, 10–99 — 5, 100–999 — 6 (было 1–9 — 1 клетка + 12 px, 10–99 — 2 + 12 и т.д.).

**Тесты.** `test_edit_mac.testGeometry`: ожидания по формуле для 1/9/10 строк (`4*digitW + rule`, `4*digitW + rule`, `5*digitW + rule`), разница 9→10 по-прежнему `digitW`, инвариантность масштаба `(gutter(2x) - rule) / 2 == gutter(1x) - rule` (< 0.01). `test_render_mac`: четыре использования `EditGeometry.gutterPad` заменены на `metrics.digitW` (номер, бейдж, оба diag-теста). Wrap/visibleCells-ожидания не сдвинулись.

**Проверка.** `./build.sh Debug` — чисто; `ctest --test-dir build -LE perf --output-on-failure` — **79/79 passed** (87.88 с). GUI-приёмка 1×/2× — за автором (требует разрешения на запуск exe).

## 2026-12-23 — GUI-приёмка mac: ширина гуттера 1×/2× (паритет с win32)

**Запуск и бэкап.** По просьбе автора живая GUI-приёмка паритета гуттера. App Support сохранён в `/tmp/bred4_appsupport_backup_gutter_2026-12-23` и восстановлен после (`diff -rq` пуст). Фикстуры — `/tmp/bred4_gui_accept_2026-12-23/gutter_9.json` и `gutter_10.json` (ровно 9/10 строк без завершающего EOL; JSON-ошибки на строках 4–5, статус `3 err`), запуск `open -n build/bred4.app --args <файл>`. Шрифт — Menlo 18 pt (settings.ini), formula expectations: `digitW` 10.8369 px @1× / 21.6738 px @2×; `gutter = (digits + 2) * digitW + 1 px`, `digits = разряды(line_count) + 1`.

**1× (режим дисплея 1920×1080, id 29).** Пиксельный замер по `screencapture -x -R 480,102,960,672` (центроид разделителя в линейном свете): 9 строк — 44.360 pt против формулы 44.348 pt (Δ 0.012); 10 строк — 55.167 pt против 55.185 pt (Δ 0.018); скачок 9→10 = 10.807 pt ≈ `digitW`. Бейджи диагностик на строках 4–5 внутри полосы (x 21..34 при разделителе 43–44 для 9 строк; x 32..45 при разделителе 54–55 для 10), цифры номеров внутри (`x 24..31` и `x 25..42`). Визуально: номера 1–9/1–10, красные бейджи на 4–5, `3 err`.

**2× (временно включён HiDPI-режим id 5: 960×540 pt, 1920×1080 px).** Окно 960×445 pt (обрезано экраном по высоте, строки видны); `screencapture -x -R 0,30,960,445` — 1920×890 px, масштаб 2. 9 строк — 87.680 px = 43.840 pt против формулы 43.848 pt (Δ 0.008 pt); 10 строк — 109.360 px = 54.680 pt против 54.685 pt (Δ 0.005 pt); скачок 9→10 = 21.680 px = `digitW`. Номера и бейджи внутри полосы: 9 строк — бейдж x 40..69, цифры 46..63, разделитель 86–87; 10 строк — бейдж x 62..91, цифры 48..85, разделитель 108–109. После приёмки дисплей возвращён в режим id 29 (`1920×1080`, проверено `CGDisplayCopyDisplayMode`).

**Выход.** Все 5 инстансов завершены Cmd+Q через CUA; unified log `com.bred4.app`: `flo exit: 0 live blocks, 0 bytes` (pids 45014, 45089, 45156, 45199, 45223). Замечание: CUA-скриншот окна ресемплит пиксели (на 9 строках давал сдвиг ~0.13 px), для замеров использован `screencapture`; визуальная проверка — CUA.

## 2026-12-23 — mac: word-классы — сборка, тесты, GUI-приёмка

**Сборка и тесты.** По `handoff-2026-12-23-233641.md`: `./build.sh Debug` — чисто (ядерные заголовки изменились, `build.sh` сбросил 543 Swift-объекта); `ctest --test-dir build -LE perf --output-on-failure` — **79/79 passed** (97.29 с), включая `test_brd_word`, `test_edit_state` и Swift-тесты без правок. TTY/Swift-код не менялся.

**GUI-приёмка.** По разрешению автора; App Support сохранён в `/tmp/bred4_appsupport_backup_wordgui_2026-12-23` и восстановлен после (`diff -rq` пуст). Фикстуры — `/tmp/bred4_gui_accept_2026-12-23/word_{indent,comment,back,move,dclick}.txt`, запуск `open -n build/bred4.app --args <файл>`. Сценарии: `"\t\t\t\t\t$r=2"` с Col 1 + `⌥Fn+Delete` → `$r=2` (байты `24 72 3d 32`, статус `U+0024`); `"// comment"` с Col 1 + `⌥Fn+Delete` → `" comment"` (`20 63 6f 6d 6d 65 6e 74`, статус `U+0020`); `"foo;  "` + End (Col 7) + `⌥Delete` → `"foo;"` (`66 6f 6f 3b`, Col 5); `"\t$r"` + `⌥→` дважды — Col 1 `U+0009` → Col 2 `U+0024` → Col 3 `U+0072`; double-click по первому табу `"\t\tfoo"` выделяет только два таба (`foo` не выделен), Backspace + Save → `"foo"` (`66 6f 6f`).

**CUA.** Аккорды с модификаторами доходят (`cmd+s`/`cmd+q`, `alt+forwarddelete`, `alt+backspace`, `alt+Right`); координатный `click` работает только со `strategy: "event"` (auto/a11y и клик по индексу custom view — no-op). Наблюдение записано в `memo/facts-macos.md`.

**Выход.** Все 5 инстансов завершены Cmd+Q через CUA; unified log `com.bred4.app`: `flo exit: 0 live blocks, 0 bytes` (pids 47117, 47173, 47184, 47202, 47213). Отклонений от handoff нет, новый handoff не требуется.

## 2026-12-24 — mac: Release-сборка и тесты

**Сборка.** По запросу автора `./build.sh Release` — чисто (`build/Release`, 178 шагов, предупреждений компиляции нет).

**Тесты.** `ctest --test-dir build/Release -LE perf --output-on-failure` — **79/79 passed** (79.05 с); strict perf `ctest --test-dir build/Release -L perf --repeat until-pass:3 --output-on-failure` — **2/2 passed** (`test_perf_mac_strict` 2.25 с, `test_brd_doc_perf` 0.01 с).

## 2026-12-26 — mac: после TTY-аудита — сборка, два тест-фикса, 81/81

**Сборка.** По `handoff-2026-12-26-004505.md`: `./build.sh Debug` — чисто (ядерные заголовки изменились, сброшено 1086 Swift-объектов); собрались новые `tty_diag.{c,h}`/`tty_signal.{c,h}`, `#if __APPLE__` ветка `copy_xattrs_best_effort` и `test_brd_update`.

**Первое падение — T8-тесты путей (2 шт.).** `TtyApp.SaveAsNotDurableKeepsNewPath` и `TtyApp.ElevateSaveAsCommitsPendingPathOnConfirm` падали на `strcmp(a.sess.path, target)`: на mac `TMPDIR` лежит под `/var`, а сессия канонизирует путь (`realpath` → `/private/var`). Это тестовая портируемость: в старых тестах уже используется `tty_file_canonical`/`realpath`; оба ожидания переведены на `tty_file_canonical(target, …)`.

**Второе падение — `test_tty_scan`.** `DiagnosticsPublishedAndCounted`/`DiagnosticsWarningColorAndGutter` не находили `err`/`warn` в статусной строке: `main` изолировал только `XDG_CONFIG_HOME`, а `tty_app_init` на этой машине не смог создать recovery-каталог в `~/.local/state` (каталог принадлежит root) и после T7 поставил notice «recovery disabled…», который занимает всю статусную строку. В `main` добавлено `mkdtemp` + `BRED4_RECOVERY_DIR`, как в `test_tty_app`.

**Итог.** `ctest --test-dir build -LE perf --output-on-failure` — **81/81 passed** (80.78 с), включая `test_brd_update`, `test_tty_app` 258/258, tty 13/13, `test_hermetic`/`fs_policy*`. Release/ASan/GUI и live pty-проверки (`poll`/termios на mac) не запускались.

## 2026-12-26 — mac: Release, DebugAsan, live pty (фикс raw mode на macOS)

**Release.** `./build.sh Release` — чисто; `ctest --test-dir build/Release -LE perf --output-on-failure` — **81/81 passed** (68.48 с); strict perf — **2/2 passed** (`test_perf_mac_strict` 2.25 с, `test_brd_doc_perf` 0.01 с).

**DebugAsan.** `./build.sh DebugAsan` — чисто (Swift-таргеты не создаются); `ctest --test-dir build/DebugAsan -LE perf --output-on-failure` — **69/69 passed** (92.40 с), ASan-репортов нет.

**Live pty (`br4` на mac).** Временный Python-харнесс (`/tmp/bred4_pty_smoke.py`, не в repo): `br4` в реальном pty 24×80, `TERM=xterm-256color`, изолированные `XDG_CONFIG_HOME`/`XDG_STATE_HOME`/`BRED4_RECOVERY_DIR` (0700), файл `hello\nworld\n`; ввод `X`, Ctrl+S, Ctrl+Q. Первый запуск поймал реальный mac-баг T5: `cfmakeraw` на macOS оставляет `IGNBRK` в `c_iflag`, и `termios_is_raw` отвергал raw-режим — `br4: terminal: raw mode failed`. Исправлено в `src/platform/tty/tty_term.c`: после `cfmakeraw` явно сбрасываются/выставляются все флаги raw-маски (независимо от libc). Добавлен регресс `TtyTerm.RawModeOnPty` (`tests/test_tty_term.c`, fork+`posix_openpt`: raw-флаги + восстановление termios, `PENDIN` маскируется). Повторный смоук Debug и Release: exit 0, alt-screen вход/выход, termios восстановлен, файл сохранён (`Xhello\nworld\n`), утечек нет (`flo exit` в Debug; Release молчит без утечек). Замечание харнесса: recovery-каталог в env должен отсутствовать или быть 0700 (T7), иначе ожидаемый notice.

**Итог.** Debug 81/81, Release 81/81 + strict perf 2/2, DebugAsan 69/69, live pty Debug/Release ok. WSL-перепрогон нового `RawModeOnPty` не выполнялся.
