# Handoff: M6 — word wrap + оптимизация ввода на длинных строках

Дата: 2026-10-29. Журнал: `memo.md` (логи M6 — `archive/memo-full-2026-10-29.md`),
план: `docs/PLAN.md` (M6 закрыт), архитектура: `docs/ARCHITECTURE.md` §8/§10.
Статус: программная приёмка закрыта (ctest 29/29 Debug, Release собирается);
ручная GUI-приёмка — на пользователе. Ищем дальше баги в поведении wrap/каретки.

## 1. Карта кода M6

| Файл | Роль |
|---|---|
| `src/core/brd_wrap.c/h` | НОВЫЙ: раскладка переносов per-view (блоки 256 строк + 2 Fenwick'а над блоками; breaks `{cell,byte}`; EST/EXACT; ресинк правкой; `scan_step`) |
| `src/core/brd_grid.c/h` | `brd_grid_note_edit` (сдвиг landmarks правкой), `brd_grid_ensure_map_seeded` (окно карты от начала визуального ряда), `cell_of_col` не доверяет marks чужой версии, пересборка от нуля НЕ стирает landmarks |
| `src/core/brd_doc.c/h` | инкрементальные `cells` на однострочных мутациях; flatten-кэш `brd_doc_line_bytes` (row, version, gap_start/end); `brd_doc_verify` сверяет cells с полным обходом |
| `src/core/brd_gap.c` | gap-резерв 1/8 для блоков ≥4 КБ; `gap_shrink` его не срезает |
| `src/platform/win32/win_edit.c/h` | wrap-флаг в `BrdView`, `wrap_layout`/`wrap_doc_id`/`wrap_scan_idle` в `EditState`, `BRED4CMD_TOGGLE_WRAP` (Alt+Z) → `BRED4WM_SET_WRAP` → win_main, `win_edit_set_wrap`, `wrap_note_edit`, wrap-aware скролл/каретка/мышь/resize, debug-шов `win_edit_debug_wrap` |
| `src/render/win_edit_renderer_d2d.c` | окно ряда (slice_first/span/margin/slot), визуальные ряды, заливки, гуттер/EOL/EOF, каретка, fast-path DrawGlyphRun |
| `src/wrap/win_d2d_wrap.cpp/h` | `BrdLayoutImpl` (COM layout + кэш метрик кластеров), `brd_dw_draw_grid_text(..., all_simple)`, fast-path для простых рядов; recorder идёт тем же путём |
| `src/platform/win32/win_main.c` | меню View → Word Wrap (галочка), применение глобального тоггла ко всем панелям |

## 2. Контракты, которые нельзя ломать

**BrdView (core).** `wrap`, `wrap_state` (borrowed; владелец — `EditState.wrap_layout`),
`caret_affinity` (`BRD_WRAP_AFFINITY_START/END`). `v_scroll` — логические строки без wrap
и **визуальные ряды** с wrap. `h_scroll` в wrap — экранный сдвиг внутри ряда; он существует
только пока панель уже `WRAP_MIN_WIDTH_CELLS = 16` (пол ширины раскладки): диапазон =
`16 − visible_cells`, бар/Shift-колесо/WM_HSCROLL/Alt+←/→/автоскролл включены, ряд рисуется
от сдвинутого origin при полном окне ряда. Шире пола — `h_scroll` всегда 0, бар disabled.
В MRU/recovery у wrap-панели `h_scroll` не переносится.

**goal_cell.** Без wrap — контентная клетка каретки. В wrap — **экранная колонка**
(`caret_cell − start_cell` визуального ряда). Тоггл переякоривает цель к каретке
(байтовая позиция не меняется). Вертикальные ходы: `cell = clamp(row.start_cell + goal,
start, end)`, кламп к `end` даёт affinity END.

**Affinity.** Различает каретку ровно на точке переноса: END — конец верхнего ряда,
START — начало нижнего. Точка переноса — **одна позиция стрелок с двумя сторонами**
(`wrap_step_horiz`): шаг на перенос останавливается на своей стороне (шли слева → END,
справа → START), следующий шаг того же направления переходит на другую сторону без сдвига
байта (col не меняется, меняется affinity). Поэтому →/← взаимно обратны, а конец ряда от
End/Up-клампа/клика — та же позиция, куда приходят стрелки; раньше ← с начала продолжения
перескакивала кластер (END-сторона была недостижима стрелками, `End→→←` терял позицию).
Правила: End/Up-кламп → END; Down/клик → сторона по точке; `LINE_START` СНАЧАЛА находит
ряд по текущей affinity, потом ставит START; `LINE_END` наоборот вычисляет ряд, затем
ставит END по факту конца ряда.

**brd_wrap API.** Строка EST считается одним рядом; `brd_wrap_visual_to_row` при попадании
в EST-строку измеряет её; `line_edited(w, doc, line, edit_cell, edit_byte, old_len,
new_len)` — `edit_cell` в НОВОМ клеточном пространстве, ресинк идёт от **первого ряда,
чей ряд `start_cell + width` ещё достаёт до `edit_cell`** (ряд выбирает разрыв среди
влезающих, поэтому правка двигает разрыв и у рядов выше ряда правки — иначе на месте
старого разрыва остаётся фантомный короткий ряд: ввод пробела в мега-строку «добавлял
под-строку на каждый пробел») до совпадения `{cell,byte}` сдвинутого хвоста (условие
сдвига: клетки кратны `BRD_TAB_SIZE` или хвост без табов). Обрезка «строка кончилась в
начале пересчитываемого ряда» не создаёт пустой ряд (см. `wrap_walk`). `line_invalidate` —
консервативно в EST (split/merge/range/indent/overwrite).

**Проводка правок.** `wrap_note_edit(st, ei)` вызывается в КАЖДОМ пути правки (single-line,
split/merge, range-нотификации, undo/redo) и в `BRED4WM_DOC_APPLY` соседа — всегда ДО
reveal каретки (`after_edit`/`restore`). Split/merge идут через `brd_wrap_line_split`/
`brd_wrap_line_merge` (точные, см. ниже), не через generic insert/remove + invalidate.
Range-нотификация несёт `delta_rows` = чистое число добавленных/удалённых строк,
`delta_cols` = лишь знак; `is_line_prefix` (indent) — без структурных изменений.

**Split/merge.** `brd_wrap_line_split(w, doc, line, split_byte)` / `line_merge(w, doc,
line, join_byte)`: перемеряются от ПЕРВОГО ряда, до которого достаёт правка (`start_cell +
width >= клетка правки`), и ресинкаются в сдвинутые старые брейки (для split — брейки
второй половины, для merge — брейки поглощённой строки; сдвиг клеток меряется в точке
совпадения, табы абсолютны к логической строке). Почему от «первого ряда», а не от ряда
правки: обрезка убирает переполнение, которым кончались последние ряды первой половины, и
они могут вобрать остаток. Строка из одного ряда (`count < 3` в списке брейков) — не
источник ресинка. Оценка (EST) — фолбэк на прежний консервативный путь. Обе части остаются
EXACT: иначе мега-строка считалась бы одним рядом и reveal каретки после Enter улетал на
сотни рядов мимо (пока фоновый скан не измерит строку заново) — баг 29.10.

**Границы MRU/recovery.** Формат остаётся логическим: `win_edit_get_view` конвертирует
`v_scroll` visual→logical и обнуляет wrap-поля; `restore_view` в wrap-панели игнорирует
`v_scroll` (вид выводится от каретки). Wrap не персистится.

**RowCache (рендер).** Слот = **визуальный ряд** (`vrow % CACHE_SLOTS`), ключ =
`(row, slice_first, span, margin, invis, doc_id, content_version, font_version)`.
В wrap `slice_first = start_cell`, `span = end_cell−start_cell`, `margin = 0`.
В no-wrap — `h_scroll`, viewport+1, margin 4. **Все x ряда — относительно начала
окна** (`slice_first`) и считаются в double: `spans[].left = (first_cell − slice_first)·cell_w`,
origin = `pad` (h_scroll в него НЕ входит, он сидит в left). Абсолютная клетка глубоко
в мега-строке — миллионы px, где шаг float = пиксель: при смене точек переноса (правка
таба) глифы ряда дрожали на 1 px. BLOCK-каретка/селекция переводят content-клетку
через `cell − h_scroll`. Рекордер отдаёт x тоже window-relative.

**Кэши внутри RowCache.** Layout сегмента (`RowSegment.layout`) и метрики кластеров
(`BrdLayoutImpl.nat`) живут до инвалидации ряда. Освобождение обязательно в:
пересборке слота (`row_cache_release_layouts`), `rebuild_fonts`, `d2d_resize`, `d2d_destroy`.
Не добавить туда освобождение = утечка COM-объекта; освободить раньше = use-after-free.

**Fast-path DrawGlyphRun** (только draw): `all_simple && desc->textPosition == 0 &&
desc->stringLength == glyphCount && clusters.count == glyphCount && offsets == NULL`.
Тогда advance = `cell_w`, offsets NULL, саб-раны по `dim`; `record`-режим идёт этим же
путём (numeric-тесты покрывают fast-path). Любое изменение условий — проверить
`test_render_win32` (36 тестов).

**Ввод.** Инкрементальные `cells` только на insert/overwrite/backspace/delete_fwd и
однострочных undo/redo (обход района правки + ран табов до первого не-таба; «несущая»
позиция только у таба). Структурные пути консервативны. `CELLS_STALE` на инкрементальных
путях не ставится; Debug-verify ловит расхождение.

**Flatten-кэш.** Ключ `(row, content_version, gap_start, gap_end)` — не только версия:
`insert_range_content` поднимает версию до `cells_bump` (порядок важен, иначе кэш отдаёт
старый префикс с новой длиной — этот баг уже ловили).

## 3. Известные ограничения и подозрительные зоны (для поиска багов)

1. **live-resize** панели с видимой мега-строкой в wrap: `WM_SIZE` → `wrap_sync_layout`
   → все строки в EST → видимая мега-строка перемеряется на каждый шаг. Known issue v1.
2. **Правка в начале мега-строки** ресинкает брейки до конца (O(хвоста)); в конце строки —
   O(ряда). Проверять на sample_minified/sample_mega.json.
3. **Фоновый скан** wrap (`scan_step` в TIMER_SCAN) headless-тестами не гоняется (таймеры
   не крутятся): проверен только core `scan_step`. `wrap_scan_idle` переармируется правкой/
   сменой ширины; смена документа — через `wrap_doc_id`.
4. **Exec-путь стрелки в wrap** делает до 4 разрешений клетки на шаг
   (`brd_grid_cell_of_col`, ≤65536 клеток от landmark). Кандидат на memo последних двух
   результатов в `BrdDeriv`, если будет заметно.
5. **Полная перерисовка** на каждую стрелку (dirty-rect нет). CPU-часть кадра мала;
   при жалобах на больших окнах — следующий рычаг.
6. **Клик в конце визуального ряда**: pixel_to_point ставит END-affinity при `local >=
   row_width−0.5`, иначе START. Проверять клики в правом поле ряда и за текстом.
7. **Delete/Backspace на стыках**: delete в конце ряда удаляет весь следующий кластер
   (fallback в `delete_fwd`); backspace с начала продолжения идёт в предыдущий ряд
   спецветкой `col_step`. Проверять CJK/табы/эскейпы на стыках и в начале/конце строки.
8. **Табы**: таб-стопы абсолютны к логической строке; перенос перед не влезающим табом;
   таб шире W занимает ряд один. Проверять с `BRD_TAB_SIZE=4` и узкими окнами.
9. **Тоггл wrap**: глобальный; конвертация `v_scroll` логическая↔визуальная через
   `line_first_row` (EST-строки считаются одним рядом — при включении возможна неточность
   на непросмотренных длинных строках); BLOCK-селекция сбрасывается, STREAM-выделение
   сохраняется в обе стороны (координаты логические, режим от wrap не зависит).
10. **Split**: у каждой панели свой layout и своя ширина; `copy_view` сохраняет свой
    `wrap_state`; сосед получает `wrap_note_edit` через DOC_APPLY.
11. **Смена документа с тем же числом строк**: layout привязан к `doc_id` (иначе stale
    breaks — уже ловили). Любая новая точка «подменить doc без set_doc» — баг.
12. **Маршрут `notify_range_changed`**: `delta_cols` только знак; при новых
    редакторах range-уведомлений не забыть, что wrap-инвалидация опирается на `is_range`
    и `delta_rows`.
13. **Ширина панели W** = `max(16, floor((client_w − gutter − pads)/cell_w))`
    (`wrap_width_cells`, пол `WRAP_MIN_WIDTH_CELLS = 16`); рендер рисует ряд ровно на эту
    ширину. Ниже пола работает h_scroll (см. §2); граница: при `fit == 15` ширина уже 16,
    но `visible_cells = fit + 1 = 16` ⇒ `max_scroll_h == 0` — конец ряда виден в правом паде
    (PAD_RIGHT_CELLS = 2), скролл реально включается с `fit <= 14`. Проверять зум/DPI/сплит:
    `wrap_sync_layout` должен срабатывать на всех путях смены `cell_w`.
14. **Preview-панель** wrap не получает (`win_edit_set_wrap` no-op при `st->preview`).

## 4. Как проверять

```
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug      # сборка + test_core
./build/test_edit_win32.exe                     # 101 тест (wrap: 20)
./build/test_render_win32.exe                   # 36 тестов (wrap numeric: 7)
./build/test_brd_wrap.exe                       # 23 core-теста раскладки
"…/ctest.exe" --test-dir build --output-on-failure   # полный гейт 29/29
```

Perf-регрессии с бюджетами (Debug): `render.mega_wrap_glyph_pipeline_cost` (20 визуальных
рядов sample_mega.json, CPU-конвейер < 20 мс; сейчас 1.85 мс Debug / 0.76 Release) и
`Edit.MegaLineArrowExecCost` (стрелка в wrap < 50 мс/клавишу, no-wrap < 10; сейчас 3.1/0.03).
PNG-дампы wrap-режим пока не учитывают (manual/env-gated не расширялись).

## 5. Числа M6 (для сравнения при регрессиях)

- sample_minified.js (2.35M клеток, одна строка), wrap: cold-кадр 347–400 мс Debug / 128 Release
  (однократное измерение строки), скачки ползунка по визуальным рядам 7–48 мс Debug /
  31–48 Release; no-wrap h_scroll 16–64 мс.
- Две панели, ввод в середину sample_minified: editor 29–46 мс, sibling 14–49 мс (было 155–186 до
  удержания landmarks).
- CPU-конвейер кадра в wrap на sample_mega.json: 6–12 мс → 1.85 Debug / 0.76 Release.

## 6. Backlog, оставшийся после M6

- dirty-rect перерисовка (каретка/блинк без полного кадра) — отдельная фича.
- Memo последних двух разрешений клетки в `BrdDeriv` (exec-путь стрелок).
- Эвикция breaks/`BrdDeriv` у строк вне вьюпорта, сжатие `doc->scratch` — согласовать
  с M6 (теперь модель строк стабильна; см. PLAN Backlog).
- live-resize мега-строки: дебаунс `W` во время drag или перемер только видимого ряда.
- PNG-дампы для wrap (визуальные эталоны) — не сделаны.
- Персистенция wrap-флага — M7 (settings), сейчас по рестарту выключен.
