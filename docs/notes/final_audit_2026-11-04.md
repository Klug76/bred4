# Финальный аудит — 2026-11-04

Закрытие раунда P0/P1/P2/P3 + Stage C. Проверялись код после разрезов,
тестовые швы, доки и воспроизводимость гейта.

## Итог

- Все запланированные пункты закрыты: B3/B5, долги гейта (asset SKIP, perf-метки),
  правило col 0, renderer failure status, Stage C C1–C7.
- Гейт: Debug 33/33 blocking + 3/3 perf, Release 33/33 + 3/3,
  DebugAsan 33/33 blocking. `/WX` чисто (кроме vendored `ubench.h`).
- `bred4.exe` не запускался; SVN не трогался.

## Что проверено

- **B3**: `applied_group_ei` + сверка `delete_line`/`undo_redo` с фактическим
  `line_count`; fault-injection тесты `SplitSiblingPartialDeleteLineDelta`,
  `SplitSiblingPartialUndoRedoDelta`. `is_line_prefix`/`is_series` не
  пересобираются (у них своя семантика `delta_rows`).
- **B5**: `max_cells_rows_shift` во всех четырёх структурных правках;
  `max_scan_row/arg` сдвигаются/клампятся; тесты
  `MaxCellsRowShiftsOnStructuralEdits`, `MaxCellsScanFrontierShifts`.
- **P3**: единое правило «выделение до col 0 исключает последнюю строку»
  (`stream_selected_rows`); renderer hit-test с out-статусом
  (`hit_test_status_reports_cache_failure`).
- **Stage C1**: object libraries; app/test-цели больше не дублируют списки.
- **C2**: `EditTxn` в type/enter/paste/indent; `undo_redo`/`replace_*` не тронуты.
- **C3**: `brd_cells_publish`/`brd_cells_recompute_max`; grid/wrap/apply_edit
  используют одну запись; измерение публикует точные cells.
- **C4**: единый `apply_op(doc, op, dir)` для 9 `BrdOpType`, `default: false`;
  property-тест `EveryOpTypeUndoRedoRoundTrips`.
- **C5**: `brd_view_assign` + `ReloadAnchorState`.
- **C6**: TU-разрезы `win_edit_clipboard.c`, `win_main_layout.c`,
  `brd_doc_series.c`, `win_edit_move.c`, `brd_doc_undo.c`; общие примитивы —
  `win_edit_internal.h`/`brd_doc_internal.h`.
- **C7**: `win_edit_renderer_types.h` (vtable не тянет `d2d_com`);
  `WinFindServices` вместо `win_main_internal.h`; docs drift в
  `ARCHITECTURE.md`/`REQUIREMENTS.md`.

## Осознанные изменения поведения

- Ctrl+Y/Tab при выделении до col 0 больше не захватывают последнюю строку;
  обновлены `CtrlYWithSelectionDeletesCoveredRows`,
  `CtrlYSelectionToLastLineKeepsIt`, `UndoRestoresRowSelectionAfterDeleteLine`,
  matrix-кейс `cy-rows`.
- `brd_grid_line_cells`/wrap-измерение теперь публикуют точное значение
  `max_cells` сразу, поэтому тест `SplitPasteMegaClipRevealsWhenMeasured`
  проверяет немедленный reveal (scan-publish больше не обязателен для видимости).

## Остаточные риски

1. Живая приёмка `bred4.exe` не выполнялась: split + paste + undo/redo,
   большая строка, recovery, wrap off→on — нужен явный запуск автором.
2. `WinFindServices` — контракт хоста: без `win_find_set_services` виджет
   работает с дефолтами (нет MRU/истории, dialog_buttons → 0). Production и
   `test_find_win32` регистрируют сервисы; новый хост обязан сделать то же.
3. `apply_op` покрыт property-тестом по байтам для всех типов; позиционирование
   каретки по каждому типу проверяется существующими edit/matrix/monkey-тестами,
   отдельного property-теста каретки нет.
4. Исторические документы (`docs/PLAN.md`, handoff/audit-снимки) содержат старые
   числа 29/29 и 5 операций — это снимки, не обновлялись.
5. `win_main_layout.c` и `win_edit_move.c` по-прежнему используют внутренние
   глобалы/примитивы (`win_main_internal.h`, `win_edit_internal.h`) — это
   приватные швы, не публичный API.
