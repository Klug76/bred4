# Handoff: реальные длины range-уведомлений и cells_bump

Дата: 2026-11-03. Предыдущий хендофф: `handoff_wrap_checkpoint.md` (§4.2 —
главный perf-хвост). Журнал: `memo.md` (запись 2026-11-03 о байтовом якоре).
Статус reload-раунда: принят по логу; этот документ — план следующего раунда.

## 1. Состояние к началу раунда

Reload As/MRU/recovery закрыты байтовым якорем `(src_off, line_off, at_eol,
affinity)`; MRU v5, recovery v2; `win_edit_restore_view` сохраняет affinity;
в лог добавлены INF-строки `reload:`, `reload anchor: cleared`, `mru:`,
`recovery: view`. Убраны стартовые `ERR SetIncrementalTabStop` (вызов DWrite с
0.0f убран) и WRN превью Open-диалога на каталоге (`GetFileAttributes` +
`empty_preview`).

Гейт: Debug ctest 33/33 (48,3 с). DebugAsan 33/33 (73,0 с) — до последних
app-only правок логирования/шума; после них не перезапускался. Release не
собирался (решение автора). Живая приёмка reload-раунда пройдена автором
(пустая последняя строка, wrap-разрыв, MRU, recovery; `flo exit: 0`).

## 2. Задача

Убрать O(строки/выделения) цену Del/paste/undo на мега-строке под wrap.
Сейчас range-уведомление несёт только **знак** `delta_cols`, поэтому точный
`brd_wrap_line_edited` для range невозможен; `wrap_note_edit_apply` инвалидирует
мега-строку, и следующий reveal/measure проходит 2,78 млн кластеров. Плюс
same-row delete в `brd_doc_delete_range` вызывает `cells_bump(doc, r0, 0)`,
который для длинной строки пересчитывает/сканирует клетки целиком.

Измерения (headless Debug, sample_minified, 22 379 рядов): sel-delete 337,9 мс
(`Edit.MegaWrapCaretCost`), живой Del 255 мс, paste 270 мс (без выделения) и
447 мс (поверх выделения), undo 258–268 мс; `wrap_note` 180 мс;
`linecells 2,35M`; `after_edit` 258–274 мс. Целевой порядок — как у обычной
однострочной правки (единицы мс), без полного `wrap_walk`/`linecells`.

## 3. Причины (по коду)

- `BrdEditInfo` (`src/core/brd_doc.h:74-105`) для `is_range` не имеет длин:
  только `row/col`, `delta_rows`, `split_col`; `delta_cols` — направление.
  `brd_view_apply_edit` (`src/core/brd_view.c:147-152`) читает именно знак
  `delta_cols` (delete < 0, insert >= 0). Это контракт, его нельзя
  использовать как длину.
- `range_ei` (`src/platform/win32/win_edit_edit.c:94-105`) руками ставит
  `.delta_cols = ±1`; `delete_selection`/`cmd_paste`/undo-пути строят такой
  range и вызывают `wrap_note_edit` через `notify_range_changed`.
- `wrap_note_edit_apply` (`src/platform/win32/win_edit_view.c:1009+`) для
  `is_range` делает `brd_wrap_lines_inserted/removed` и
  `brd_wrap_line_invalidate` для затронутых строк. Точный
  `brd_wrap_line_edited(w,doc,row,edit_cell,edit_byte,old_len,new_len)`
  (`src/core/brd_wrap.h:113`) для range не вызывается: длин нет.
- 2026-11-03 уже был регресс: same-row range пустили в `brd_wrap_line_edited`,
  но `range_ei` передал 1/0 вместо 418/24 — раскладка уехала; откат в
  `line_invalidate`. Это предупреждение для следующей попытки.
- `brd_doc_delete_range` same-row (`src/core/brd_doc.c:1171-1186`) делает
  `brd_gap_delete` и `cells_bump(doc, r0, 0)`; `cells_bump`
  (`src/core/brd_doc.c:126-151`) для строки <= 64K зовёт
  `brd_grid_line_cells` (полный `linecells`), для >64K армит фоновый
  `max_cells`-скан. Удалённые клетки можно посчитать по удалённому span
  (`cells_walk`, уже используется в insert-путях), а не пересчитывать строку.
- `delete_selection_ops` (`src/platform/win32/win_edit_edit.c:18-36` получает
  `BrdEditInfo ei` от `brd_doc_delete_range`, но выбрасывает его;
  `cmd_paste` (`:1014+`) знает `blob_len` вставки, но group-range теряет длины;
  undo/redo (`BrdGroupRange`, `src/core/brd_doc.h:315-319`) несут только
  row/col/is_insert; длины лежат в blob'ах `BrdUndoOp.text_len`
  (`src/core/brd_history.h`).

## 4. План

### 4.1 Длины в range-уведомлении

Добавить в `BrdEditInfo` поля для range (например,
`uint32_t range_old_len, range_new_len; bool range_len_known;`). Заполнять
только там, где длины реально известны:

- `brd_doc_delete_range` same-row: `old_len = c1 - c0`, `new_len = 0`;
  multi-row — можно оставить unknown (структурная ветка всё равно
  инвалидирует).
- `brd_doc_insert_block`: `new_len = blob_len`, `old_len = 0` (для paste
  поверх выделения — net old/new из group-range, см. ниже).
- `delete_selection_ops`/`cmd_paste`: `range_ei_len(...)` с реальными
  длинами; для paste поверх выделения net `old_len` = удалённые байты
  (same-row), `new_len` = `blob_len`; multi-row — unknown/структурно.
- Undo/redo: в `BrdGroupRange` (или в `BrdEditInfo`, который строит undo-путь)
  добавить старые/новые байтовые длины; брать из `BrdUndoOp.text_len` блобов
  (delete — удалённый текст, insert — вставленный).

Сигнатура `range_ei`/`notify_range_changed` расширяется явными длинами;
старый `range_ei` можно оставить как «unknown», чтобы не менять все вызовы.

### 4.2 Точный wrap-путь

В `wrap_note_edit_apply`:

- `ei->is_range && ei->delta_rows == 0 && ei->range_len_known`:
  `edit_cell = edit_cell_of_col(st, ei->row, (uint32_t)ei->col)`;
  `brd_wrap_line_edited(w, doc, ei->row, edit_cell, (uint32_t)ei->col,
  ei->range_old_len, ei->range_new_len)`.
  Длины — байтовые, не `delta_cols`.
- Иначе — текущая консервативная ветка (`line_invalidate`/structural).
- Для multi-row/unknown длин не пытаться угадать; сохранить текущую
  корректность.

### 4.3 cells_bump без полного linecells

В same-row `brd_doc_delete_range`:

- до `brd_gap_delete` посчитать `removed = cells_walk(b.ptr + c0, c1 - c0)`;
- после удаления обновить клетки строки без `brd_grid_line_cells`:
  - если клетки строки известны/не >64K — вычесть `removed` и
    скорректировать `max_cells`/argmax по текущим правилам
    (`cells_bump`-логика); при падении argmax — фоновый скан;
  - для >64K (клетки stale) — удаление только уменьшает строку;
    `max_cells` можно оставить верхней оценкой, фоновый скан не обязателен
    синхронно; не делать полный `linecells`.
- Вставки/замены оставить как есть; проверить, что `max_cells`/скан не
  занижаются.

### 4.4 Undo/redo

- `BrdGroupRange`/undo-notify: заполнять реальные old/new длины из блобов
  операций группы; для same-row delete/insert group-range даёт точный
  `brd_wrap_line_edited` на восстановлении.
- `cells_bump` в undo-путях (`brd_doc.c`): same-row delete/insert — те же
  правила, что в 4.3; не делать полный `linecells` на мега-строке.
- Селекция/каретка sibling-панелей (`brd_view_apply_edit`) продолжает
  использовать `delta_rows`/знак `delta_cols`; новые поля — только для
  wrap/cells, семантику `brd_view` не менять.

## 5. Тесты

- `tests/test_brd_doc.c`: same-row delete_range отдаёт `range_old_len`;
  `cells_bump` не зовёт `brd_grid_line_cells` для >64K (счётчик/щель);
  insert/undo/redo длины; max_cells/scan инварианты.
- `tests/test_brd_wrap.c`: same-row range с известными длинами совпадает с
  полным пересчётом (включая табы); unknown/multi-row — всё ещё invalidate.
- `tests/test_edit_win32.c`: `Edit.MegaWrapCaretCost`, фаза sel-delete —
  печатать и сравнить с line-edit; Del/paste/undo у конца мега-строки;
  счётчики `wrap_note`/`linecells`/`cellofcol`.
- `tests/test_render_win32.c`: медианные кадры после range-правки
  (`sample_minified_wrap_frames`), без регрессии.
- `test_brd_view.c`: sibling-панели после range-правки (каретка/selection)
  без изменений.

## 6. Приёмка и гейт

- Debug: `build.bat Debug` + ctest (33 цели).
- DebugAsan: `build.bat DebugAsan` + ctest в `build\DebugAsan`.
- Живьём (автор): sample_minified.js, wrap, каретка у конца; выделить ~100K
  символов, Del, Ctrl+V, Ctrl+Z; `BRED4_PROFILE=1`; ожидание: `after_edit`/
  `wrap_note`/`linecells` — единицы мс, `cellofcol 0`, без полного
  `wrap_walk`; `flo exit: 0`.
- Release/gate.bat — по решению автора.
- Новые INF-строки reload/MRU/recovery не трогать; они уже приняты.

## 7. Контракты и риски

- `delta_cols` для `is_range` — **знак направления**, не длина
  (`brd_view.c:149`); длины — только новые поля и только при
  `range_len_known`.
- `BrdEditInfo` используется `brd_view_apply_edit` (sibling), платформой и
  тестами; новые поля не должны менять существующую семантику; инициализаторы
  дополнить.
- Multi-row/unknown длины, структурные операции (split/merge/indent/
  replace-series) — консервативный `line_invalidate`; не ломать.
- Табы/фаза: `brd_wrap_line_edited` сам разбирается с табами через скан
  окна; длины — байтовые; не передавать `±1`.
- `cells_bump`/`max_cells`: не занижать `max_cells` (h-скролл), не терять
  фоновый скан; >64K-строка stale by design.
- Undo/redo: блобовые длины и group-range; не менять persisted-форматы
  (история в памяти); sibling-панели — прежняя арифметика.
- 2026-11-03 регресс с `range_ei` (1/0 вместо 418/24) — тест на реальные
  длины обязателен.

## 8. Файлы/швы

Core: `src/core/brd_doc.h` (`BrdEditInfo:74-105`, `BrdGroupRange:315-319`),
`brd_doc.c` (`cells_bump:126`, same-row delete:1171-1186,
insert/range/undo), `brd_view.c` (range sign:147-152), `brd_history.{h,c}`
(`BrdUndoOp.text_len`, group), `brd_wrap.{h,c}` (`brd_wrap_line_edited:113`).
Платформа: `win_edit_view.c` (`wrap_note_edit_apply:982`),
`win_edit_edit.c` (`range_ei:94`, `delete_selection_ops:18`,
`cmd_paste:1014`, undo/redo).
Тесты: `test_brd_doc`, `test_brd_wrap`, `test_edit_win32`
(`Edit.MegaWrapCaretCost`), `test_render_win32`, `test_brd_view`.
Доки: `handoff_wrap_checkpoint.md` (§4.2), `memo.md`.
