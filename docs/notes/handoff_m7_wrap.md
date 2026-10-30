# Handoff: M7 — вход в полировку с готовым wrap

Дата: 2026-10-29. Статус: **M6 закрыт**, после него шесть фиксов wrap/каретки (журнал —
`archive/memo-full-2026-10-29b.md`; предыдущий handoff — `handoff_m6_wrap.md`, его контракты
здесь обновлены, читать этот файл первым). Следующая веха — M7 (`docs/PLAN.md`): полировка и
фишки v1. Первым шагом в ней стоит персистенция wrap-флага (§6.1) — это единственный
хвост M6.

## 1. Что сделано 29.10 после M6

| Симптом | Причина | Фикс | Регресс-тест |
|---|---|---|---|
| Пробел в мега-строке добавлял под-строку на каждый пробел | ресинк стартовал с ряда правки, но разрыв выбирается среди влезающих в ширину — он двигается и у рядов выше; старый разрыв оставался и давал фантомный короткий ряд | `brd_wrap_line_edited` откатывает `k` до первого ряда, чьё окно (`pts.cell + width`) достаёт до `edit_cell` | core: `typing_spaces_in_mega_line`, `random_line_edits_keep_layout`; UI: `WrapTypingSpacesInMegaLineKeepsLayout` |
| Символы ряда сдвигались на 1 px после правки таба | x ряда хранились абсолютными к строке в float32 (миллионы px = шаг в пиксель); ряд с табом рисуется по кластерам — у каждого свой snapped origin | x окна-относительные в double (`spans.left = (first_cell − slice_first)·cell_w`), `origin_x` = pad (h_scroll живёт в спанах) | `render.wrap_row_positions_exact_far_into_line` |
| Enter в мега-строке: каретка не видна, вид дёргался дважды | split/merge сбрасывали строки в EST (1 ряд) ⇒ reveal парковался на vrow 1 вместо ~950 | `brd_wrap_line_split` / `brd_wrap_line_merge` — точные: перемер от первого ряда, до которого достаёт правка, ресинк в сдвинутые старые брейки | core: `split_mega_line_stays_exact`, `random_split_merge_keep_layout_exact`; UI: `WrapEnterInMegaLineKeepsCaretVisible` |
| Стрелки на концах под-строк: `End→→←` терял позицию, конец ряда недостижим стрелками | перенос — одна байтовая позиция с двумя сторонами, но ходы по горизонтали всегда ставили START | `wrap_step_horiz`: шаг на перенос остаётся на своей стороне (слева→END, справа→START), следующий шаг того же направления переходит на другую сторону без сдвига байта | `WrapArrowsAtRowEnds`, `WrapArrowsAcrossLineBoundaries`, `WrapRightArrowFromContinuationRowStart` |
| Тоггл wrap терял STREAM-выделение | `win_edit_set_wrap(on)` явно звал `brd_view_clear_selection` | строка убрана; BLOCK по-прежнему сбрасывается (недоступен при wrap) | `WrapToggleKeepsStreamSelection` |
| Узкая панель: мега-строка распадалась на ряд на клетку (миллионы точек, долгий замер) | ширина wrap клампилась только в 1 клетку | пол `WRAP_MIN_WIDTH_CELLS = 16` (как в bred3) + ниже пола возвращается h_scroll (бар, Alt+←/→, Shift-колесо, автоскролл), ряд рисуется от сдвинутого origin | `WrapNarrowPaneKeepsMinimumWidthAndScrollsH`, `WrapWidePaneDisablesHScroll`, `WrapResizeAcrossFloorClampsHScroll`, `render.wrap_row_h_scrolled_geometry` |

Попутно закрыто в `wrap_walk`: шаг без контента больше не ресинкается со старым хвостом
(копия повторяла стартовую точку — фантомные пустые ряды на split/merge пустых строк), и
появился шов `win_edit_debug_set_affinity` для тестов.

## 2. Карта кода (актуальная)

| Файл | Роль |
|---|---|
| `src/core/brd_wrap.c/h` | раскладка per-view: блоки 256 строк + 2 Fenwick'а; breaks `{cell,byte}`; EST/EXACT; `ensure_line`; `line_edited` (откат по окну + ресинк), `line_split`/`line_merge` (точные), `line_invalidate`, `lines_inserted/removed`, `scan_step`; внутренние: `wrap_walk` (жадный перенос + ресинк), `breaks_compose` (prefix + walk + сдвинутый хвост), `cell_in_row` (клетка стоп-байта в пределах ряда), `point_of_byte/cell` |
| `src/core/brd_grid.c/h` | `brd_grid_note_edit`, `ensure_map_seeded` (окно от ряда), `cell_of_col`, `col_of_cell` (ближайшая граница кластера), `col_step`, `pixel_to_col`, `col_to_x`; `BrdSpan.left` — **от начала окна**, считается в double |
| `src/core/brd_doc.c/h` | инкрементальные `cells` только на однострочных путях (insert/overwrite/backspace/delete_fwd, одношаговые undo/redo); структурные пути консервативны; flatten-кэш `brd_doc_line_bytes` (row, version, gap_start/end) — **одна строка в кэше**, два указателя держать нельзя; `brd_doc_verify` |
| `src/core/brd_gap.c` | gap-резерв 1/8 для блоков ≥4 КБ |
| `src/platform/win32/win_edit.c/h` | `wrap_on`, `wrap_ensure_layout`, `wrap_sync_layout`; `wrap_width_cells` (**пол 16**); `max_scroll_h` (в wrap — от ширины ряда); `clamp_scroll`; `update_scrollbar`; `ensure_caret_visible` (вертикаль + горизонталь в обоих режимах); `wrap_step_horiz`; `wrap_move_to_visual`; `wrap_note_edit`; `win_edit_set_wrap`; `win_edit_get_view` (у wrap-панели `h_scroll = 0`); швы `win_edit_debug_wrap/affinity/goal/view` |
| `src/render/win_edit_renderer_d2d.c` | RowCache (слот `vrow % 256`, ключ `(row, slice_first, span, margin, invis, doc_id, version, font_version)`); `wrap_row_cache` — полное окно ряда + seeded map; `origin_x` (в wrap вычитает `h_scroll·cell_w`); `caret_geom`; `compute_fills`; `pixel_to_col_slice`; `col_step`; EOL/EOF; fast-path DrawGlyphRun |
| `src/wrap/win_d2d_wrap.cpp/h` | `BrdLayoutImpl` (COM layout + кэш метрик `nat`), `brd_dw_draw_grid_text` (rewrite advances, snap 1/3 px), record-режим (x окна-относительный) |
| `src/platform/win32/win_main.c` | глобальный тоггл wrap (`BRED4WM_SET_WRAP`, меню View + галочка `view_menu_update_state`), MRU/settings (`settings.ini` в `%LOCALAPPDATA%\Bred4`), старт и восстановление вида |

## 3. Контракты, которые нельзя ломать

**BrdView (core).** `wrap`, `wrap_state` (borrowed; владелец — `EditState.wrap_layout`),
`caret_affinity` (`BRD_WRAP_AFFINITY_START/END`). `v_scroll` — логические строки без wrap и
**визуальные ряды** с wrap. `h_scroll` в wrap — экранный сдвиг внутри ряда; существует только
пока панель уже `WRAP_MIN_WIDTH_CELLS = 16`, диапазон `16 − visible_cells`; шире пола —
всегда 0, бар disabled. В MRU/recovery `h_scroll` wrap-панели не переносится.

**goal_cell.** Без wrap — контентная клетка каретки. В wrap — **экранная колонка**
(`caret_cell − start_cell` визуального ряда). Вертикальные ходы: `cell = clamp(row.start_cell
+ goal, start, end)`, кламп к `end` даёт affinity END.

**Смена ширины (ресайз/зум/DPI).** Раскладка переводится в EST, поэтому `v_scroll` в прежнем
числе указывает на другой контент: верхний ряд захватывается как `(line, cell)` до commit'а
ширины и перепривязывается после, а пока скан доводит ряды выше якоря, `v_scroll`
пересчитывается от якоря на каждом тике. Видимое окно измеряется синхронно — иначе ряды
между якорем и кареткой дорастают при уточнении оценок и каретка сползает. Ресайз не
раскрывает каретку, уведённую скроллом из вида (дублирующий WM_SIZE с той же шириной — тоже).
`goal_cell` после смены ширины перевыводится лениво, на первом вертикальном ходе
(`goal_sync_layout` по несовпадению ширины, записанной при `goal_of_caret`).

**Форма каретки.** Insert — 2px-бар; overwrite — блок шириной кластера, а на конце строки или
визуального ряда — ровно клетка: на END-стороне брейка это правый пад верхнего ряда, на
START-стороне — блок над первым кластером нижнего. Блок полупрозрачный (0.45), EOL-стрелки под
ним видны.

**Affinity и стрелки.** Перенос — одна позиция стрелок с двумя сторонами: END — конец
верхнего ряда, START — начало нижнего. Правила: End/Up-кламп/клик у правого края → END; шаг
на перенос остаётся на своей стороне (шли слева → END, справа → START); следующий шаг того
же направления **переходит на другую сторону без сдвига байта** (col не меняется, меняется
affinity) — поэтому →/← взаимно обратны. `LINE_START` сначала находит ряд по текущей
affinity, потом ставит START; `LINE_END` наоборот.

**brd_wrap API.** Строка EST считается одним рядом; `visual_to_row` при попадании в EST
измеряет строку. `line_edited(w, doc, line, edit_cell, edit_byte, old_len, new_len)`:
`edit_cell` в НОВОМ клеточном пространстве, ресинк идёт от **первого ряда, чьё
`start_cell + width` ещё достаёт до `edit_cell`**, до совпадения `{cell,byte}` сдвинутого
хвоста (условие сдвига: клетки кратны `BRD_TAB_SIZE` или хвост без табов). `line_split`,
`line_merge` — точные (см. §6 старого handoff и §1 выше); EST — фолбэк на консервативный
путь. `line_invalidate` — консервативно в EST (split/merge/range/indent/overwrite), кроме
случаев, где вызывается `line_split`/`line_merge`.

**Проводка правок.** `wrap_note_edit(st, ei)` вызывается в КАЖДОМ пути правки и в
`BRED4WM_DOC_APPLY` соседа — всегда ДО reveal каретки. Split/merge идут через
`brd_wrap_line_split`/`brd_wrap_line_merge`, а не через generic insert/remove + invalidate.
Range-нотификация: `delta_rows` = чистое число строк, `delta_cols` = лишь знак;
`is_line_prefix` — без структурных изменений.

**Ширина и h_scroll.** `W = max(16, floor((client_w − gutter − pads)/cell_w))`
(`wrap_width_cells`); рендер рисует ряд ровно на эту ширину. Граница: при `fit == 15` ширина
уже 16, но `visible_cells = fit + 1 = 16` ⇒ `max_scroll_h == 0` — конец ряда виден в правом
паде (PAD_RIGHT_CELLS = 2); реальный скролл включается с `fit ≤ 14`.

**RowCache (рендер).** Окно ряда — **полное** `[start_cell, end_cell)`, `margin 0`, seeded от
`(start_cell, start_byte)`. Все x — относительно начала окна, в double; сдвиг h_scroll в wrap
делает `origin_x`, поэтому прокрутка не пересобирает ряды. В no-wrap окно = `h_scroll`,
viewport+1, margin 4.

**Кэши внутри RowCache.** `RowSegment.layout` и `BrdLayoutImpl.nat` живут до инвалидации
ряда; освобождать в пересборке слота, `rebuild_fonts`, `d2d_resize`, `d2d_destroy`.

**Fast-path DrawGlyphRun** (только draw): `all_simple && desc->textPosition == 0 &&
desc->stringLength == glyphCount && clusters.count == glyphCount && offsets == NULL`.

**Ввод и cells.** Инкрементальные `cells` только на insert/overwrite/backspace/delete_fwd и
одношаговых undo/redo; структурные пути консервативны; `CELLS_STALE` на инкрементальных
путях не ставится (Debug-verify ловит расхождение). Flatten-кэш: ключ включает
`gap_start/gap_end` — порядок «версия → cells_bump» важен.

**Границы MRU/recovery.** Формат логический: `win_edit_get_view` конвертирует `v_scroll`
visual→logical и обнуляет `h_scroll`/wrap-поля; `restore_view` в wrap-панели игнорирует
`v_scroll` и выводит вид от каретки.

**Тоггл wrap.** Глобальный (Alt+Z, меню View, оба пейна), раскладка per-pane (у каждой своя
ширина). BLOCK-селекция сбрасывается и недоступна; STREAM-выделение переживает тоггл в обе
стороны.

## 4. Подозрительные зоны (для поиска багов)

1. **live-resize** панели с видимой мега-строкой: `WM_SIZE` → `wrap_sync_layout` → все строки
   в EST → видимая мега-строка перемеряется на каждый шаг. Лаг перемера остаётся (кандидат —
   дебаунс `W`); двойной прыжок вида закрыт якорем верхнего ряда (`wrap_anchor`).
2. **Правка в начале мега-строки** ресинкает брейки до конца (O(хвоста)); в конце строки —
   O(ряда). Проверять на sample_minified/sample_mega.json.
3. **Фоновый скан** (`scan_step` в TIMER_SCAN) headless-тестами не гоняется; `wrap_scan_idle`
   переармируется правкой/сменой ширины, смена документа — через `wrap_doc_id`.
4. **Exec-путь стрелки**: до 4 разрешений клетки на шаг (`brd_grid_cell_of_col`, ≤65536 клеток
   от landmark) + `wrap_step_horiz` добавляет `wrap_caret_visual`/`visual_to_row`. Бюджет
   держится (3.1/3.0 мс Debug), но это первый кандидат при жалобах на лаг.
5. **Полная перерисовка** на каждую стрелку (dirty-rect нет).
6. **Клик в конце ряда**: `pixel_to_point` ставит END при `local >= row_w − 0.5`, иначе START.
7. **Delete/Backspace на стыках**: delete в конце ряда удаляет весь следующий кластер
   (fallback в `delete_fwd`); backspace с начала продолжения идёт в предыдущий ряд спецветкой
   `col_step`. Проверять CJK/табы/эскейпы на стыках.
8. **Табы**: стопы абсолютны к логической строке; перенос перед не влезающим табом; таб шире
   W занимает ряд один. С полом 16 поведение на узких панелях изменилось — проверять
   `BRD_TAB_SIZE=4` и узкие окна.
9. **Тоггл**: конвертация `v_scroll` через `line_first_row` (EST-строки считаются одним
   рядом — при включении возможна неточность на непросмотренных длинных строках).
10. **Split**: у каждой панели свой layout и своя ширина; сосед получает `wrap_note_edit`
    через DOC_APPLY.
11. **Смена документа с тем же числом строк**: layout привязан к `doc_id`.
12. **Range-нотификации** (`delta_cols` только знак): новые редакторы — не забыть `is_range` и
    `delta_rows`.
13. **Пол и h_scroll**: `wrap_sync_layout` должен срабатывать на всех путях смены `cell_w`
    (зум/DPI/сплит); при расширении панели за пол `clamp_scroll` обнуляет h_scroll и бар
    гаснет — проверять переходы в обе стороны.
14. **Preview-панель** wrap не получает (`win_edit_set_wrap` no-op при `st->preview`).
15. **Cross-шаги `wrap_step_horiz`** не двигают байт (только affinity) — тесты инволюций
    (`End→→←`, `End→↓→↑`) ловят нарушения семантики; не «упрощать» их в один шаг.

## 5. Как проверять

```
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug      # сборка + test_core (только из корня!)
./build/test_edit_win32.exe                    # 108 тестов (wrap: 27)
./build/test_render_win32.exe                  # 39 тестов (wrap numeric: 9)
./build/test_brd_wrap.exe                      # 23 core-теста раскладки
"…/ctest.exe" --test-dir build --output-on-failure   # полный гейт 29/29
```
Release обычно тоже собирается (`build.bat Release`, тесты в `build/Release`); в сессии
29.10 автор просил его не собирать для экономии времени — на следующей задаче уточнить.

Бюджеты (Debug): `render.mega_wrap_glyph_pipeline_cost` < 20 мс (сейчас 1.85 Debug / 0.76
Release); `Edit.MegaLineArrowExecCost` wrap < 50 мс/клавишу, no-wrap < 10 (сейчас 4.2/4.1 и
4.3/0.02 после якоря ресайза).

**Что гонять после чего:**
- трогал раскладку (`wrap_walk`/ресинк/split/merge) → `test_brd_wrap` целиком (в нём два
  fuzz-теста, сверяющие layout со свежим замером);
- трогал x/origin/спаны → `render.wrap_row_positions_exact_far_into_line` +
  `render.wrap_row_h_scrolled_geometry`;
- трогал каретку/affinity/горизонталь → `WrapArrowsAtRowEnds`,
  `WrapArrowsAcrossLineBoundaries`, `WrapEnterInMegaLineKeepsCaretVisible`,
  `WrapShiftSelectionAcrossBreak`;
- трогал ширину/скроллбар → три теста пола (§1, последняя строка) +
  `Edit.WrapFloorFitFifteen`;
- трогал выделение/горизонтальный сдвиг → `render.wrap_selection_fills_across_rows`,
  `render.wrap_selection_fills_h_scrolled`;
- трогал EOL-зону/последний ряд → `render.wrap_eol_zone_only_on_last_row`;
- трогал смену документа/`wrap_doc_id` → `Edit.WrapDocSwitchSameLineCount`;
- трогал ресайз/якорь/сходимость скана → `Edit.WrapResizeKeepsTopRow`,
  `Edit.WrapResizeFocusedScanKeepsCaret`, `Edit.WrapResizeOffscreenCaretKeepsView`;
- трогал goal/перепривязку к ширине → `Edit.WrapResizeReanchorsGoal`.

## 6. Следующая задача

### 6.1 Персистенция wrap-флага (хвост M6, шаг 1 в M7)

Сейчас wrap по рестарту выключен: флаг живёт только в `EditState`/меню. Файл настроек уже
есть — `%LOCALAPPDATA%\Bred4\settings.ini` (атомарная запись в `win_mru.c`), формат
`version=2` + `[recent]`; парсер **пропускает неизвестные секции** (`brd_mru.c`, ветка
`line[0] == '['`), поэтому новая секция совместима в обе стороны (старый билд её проигнорирует).

План:
1. Формат: после `[recent]` писать `[settings]` с `wrap=0|1`. Сериализатор
   (`brd_mru_serialize`) и парсер (`brd_mru_parse`) — в одном модуле; в `BrdMru` (или рядом)
   поле под флаг. Имя модуля (`brd_mru`) станет шире «списка файлов» — либо переименовать
   (дорого), либо зафиксировать в шапке, что это файл настроек.
2. Применение на старте: после того как открыт документ и оба пейна получили `set_doc`,
   **до** `restore_view`/`apply_pending_view` — `win_edit_set_wrap(pane, flag)` на обе панели,
   затем восстановление вида (в wrap-панели `restore_view` сам игнорирует `v_scroll` и
   выводит вид от каретки — это работает только если layout уже включён), затем
   `view_menu_update_state()` для галочки в меню.
3. Сохранение: в обработчике `BRED4WM_SET_WRAP` (win_main.c) обновлять флаг и писать settings
   сразу (атомарная запись уже есть); ошибку записи только логировать.
4. Тесты: `test_brd_mru` — round-trip секции, парсинг старого файла без неё (флаг = 0),
   неизвестная секция/ключ не ломают `[recent]`; отсутствие файла = выключено. Интеграционный
   «рестарт» headless не воспроизводится (win_main вне тест-харнеса) — порядок применения
   проверять руками: Alt+Z → закрыть → открыть → wrap включён, галочка на месте, каретка
   видна в обеих панелях после split.
5. Не забыть: `get_view` уже обнуляет `h_scroll` у wrap-панелей (пол ниже 16 клеток не
   переносится — это осознанно); recovery-путь идёт через `apply_pending_view` — тот же порядок.

### 6.2 Что ещё в M7 задевает wrap

- **Поиск/замена**: reveal по байтовой позиции идёт через `ensure_caret_visible` — в wrap он
  сам переводит клетку в визуальный ряд; подсветка совпадений должна рисоваться по spans
  (окно-относительные x) и **не забыть сдвиг `origin_x` в wrap** (ниже пола).
- **BLOCK-селекция (Т12)**: недоступна при wrap — крючки уже стоят (`drop_block` на тоггле,
  `exec_block_move` no-op, BLOCK-ветка `caret_geom` с `caret_cell − h_scroll` в wrap не
  выполняется). Если делать «блок в wrap», это ломает контракт §3 — сначала план.
- **Статусбар**: позиция/кодировка/EOL логические; при wrap «Ln, Col» — логические строка и
  байтовая колонка, не визуальный ряд (иначе разъедется с MRU/поиском).
- **Парные скобки**: подсветка — те же spans + origin.

### 6.3 Backlog wrap (после M7)

- dirty-rect перерисовка (каретка/блинк без полного кадра) — отдельная фича.
- Memo последних двух разрешений клетки в `BrdDeriv` (exec-путь стрелок).
- Эвикция breaks/`BrdDeriv` у строк вне вьюпорта, сжатие `doc->scratch` (модель строк
  стабильна — см. PLAN Backlog).
- live-resize мега-строки: дебаунс `W` во время drag.
- PNG-дампы для wrap (визуальные эталоны) — не сделаны.
- Пол ширины 16 — сейчас константа; если понадобится настройка, это settings (6.1).

## 7. Числа для сравнения при регрессиях

- sample_minified.js (2.35M клеток, одна строка), wrap: cold-кадр 347–400 мс Debug / 128 Release
  (однократный замер строки); скачки ползунка по визуальным рядам 7–48 мс Debug / 31–48
  Release; no-wrap h_scroll 16–64 мс.
- Две панели, ввод в середину sample_minified: editor 29–46 мс, sibling 14–49 мс.
- CPU-конвейер кадра в wrap на sample_mega.json: 1.85 мс Debug / 0.76 Release (бюджет 20).
- Стрелки на sample_mega.json (1.05 МБ, одна строка): wrap 3.1/3.0 мс на клавишу Debug (бюджет 50);
  no-wrap right 3.9 / left 0.03 мс.
- Тест на 100 тыс. клеток: Enter в мега-строке 23 мс (до точного split — 51 мс), ширина
  панели ~105 клеток.
