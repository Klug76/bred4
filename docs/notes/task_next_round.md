# Следующая задача — 2026-11-04

## Контекст

P0 и основные P1 закрыты: grid seeded-map/OOB, уникальный temp-save, pool-транзакция загрузки/recovery, sticky range redo, wrap `content_version`, точные длины replace/overwrite, row-cache tombstones, baseline диска с handle чтения, валидация recovery-пути, TIMER_SCAN по требованию.

Stage A тоже сделан: `bred4_core_test`/`bred4_glyphs_test` с `FLO_DEBUG_MODE=2` для всех тестов (Release ctest теперь реально проверяет verify/self-test), `BRED4_TEST_ASSETS_DIR` у render/edit-тестов, `fs_policy` смотрит `.cpp`, `core_pure` ловит `winbase.h`/`intrin.h`.

Гейты на 2026-11-04: Debug 33/33, Release 33/33 (с mode 2), DebugAsan 33/33. Сводный реестр — `docs/notes/audit_2026-11-04_merged.md`.

Ниже — следующая задача: закрыть остаточные B3/B5 и долги гейта, затем перейти к Stage C. Пункты идут в рекомендуемом порядке; B3 и B5 не блокируют друг друга.

Статус 2026-11-04: пункты 1–5 закрыты; Stage C: C1/C2/C3/C4/C5 полностью, C6 — срез clipboard, docs drift из C7. Остались TU-разрезы `win_main_layout.c`/`brd_doc_series.c`/`win_edit_move.c`/`brd_doc_undo.c` и швы renderer/`win_find`. См. `docs/notes/audit_2026-11-04_merged.md`.

## 1. B3 — фактическая дельта частично применённых групп (P1)

**Проблема.** `delete_line` (`win_edit_edit.c:519-577`) уже считает `removed = before - doc->line_count`, но уведомление строит по запланированному `far_row`. `undo_redo` (`:594-672`) описывает группу по сохранённому `range`, даже если шаг группы упал. В результате соседняя панель получает завышенную (redo) или заниженную (undo) дельту и корректирует каретку/выделение по несуществующему диапазону.

**Контракт.** Уведомление обязано описывать только фактически применённое: `delta_rows == doc->line_count_after - before`, `row/col` — точка группы, `split_col` — куда лёг хвост (0 для удаления строк).

**Изменение.**
- Добавить в `win_edit_edit.c` локальный helper:
  ```c
  static BrdEditInfo applied_group_ei(int r0, int c0, int before, int after,
                                      bool planned_insert,
                                      const BrdEditInfo *last);
  ```
- `delete_line`: при `removed > 0` отправлять `range_ei(r0, 0, r0 + removed, 0, false)`; при `removed == 0` — caret-neutral same-row note только для `r0` (или не отправлять вовсе).
- `undo_redo`: запомнить `int before_lines = doc->line_count` перед первым `step`; после цикла `actual = doc->line_count - before_lines`. Если `range.has_range && actual != range.delta_rows`, пересобрать note по `actual`: удаление — `(row0,0)-(row0+|actual|,0)`, вставка — до последней успешной каретки; без range — использовать последний успешный `ei`.
- Не менять `BrdGroupRange`/`brd_history` без необходимости: это платформенная нормализация уведомления.
- Не унифицировать с `edit_transaction` (Stage C): у `undo_redo` другой порядок notify/restore.

**Тесты.**
- Fault-injection `brd_malloc` на втором шаге группы: sibling caret не должен сдвигаться за пределы реально изменённых строк; `delta_rows` равен фактическому.
- `test_edit_matrix_win32` и monkey/split-monkey как регрессия.

## 2. B5 — `max_cells_row` при структурных правках (P2)

**Проблема.** `split_line_at`, `merge_lines_at`, `delete_range_content`, `insert_range_content` двигают строки, но не сдвигают `max_cells_row`, `max_scan_row`, `max_scan_arg`. `max_cells` остаётся завышенным, скан армируется для неверной строки, скролл-бар шире нужного.

**Изменение.**
- В `brd_doc.c` добавить:
  ```c
  /* delta > 0: delta rows inserted at `at`; delta < 0: -delta removed. */
  static void max_cells_rows_shift(BrdDoc *doc, int at, int delta);
  ```
- Insert: `max_cells_row/arg >= at → += delta`; `max_scan_row > at → += delta` (новые строки на фронтире остаются несканенными).
- Delete: индексы после span сдвигаются; `max_cells_row`/`max_scan_arg` внутри span → `-1`; `max_scan_row` внутри — клампить к `at`.
- Вызывать после каждого `memmove`/`line_count` в четырёх местах; `content_version` уже растёт.
- В `cells_bump`/`cells_publish`: `max_cells_row < 0 && max_cells > 0` тоже армирует `brd_doc_max_cells_scan_begin`.

**Тесты.**
- Три строки шириной 1/2/4: split/merge/delete/insert + undo/redo; проверить `max_cells_row` и `max_scan_*`.
- Активный скан: правка перед `max_scan_row`, довести проход до `done`, проверить публикацию.

## 3. Долги гейта (P2)

- **Пропуск ассетов.** Сейчас отсутствующий asset в `test_render_win32`/`test_edit_win32` всё ещё может дать PASS. Добавить общий helper `asset_open_or_skip()`: `return 77`, `set_tests_properties(... SKIP_RETURN_CODE 77)`. Проверка: переименовать asset → SKIP.
- **Тайминги.** Ввести `BRED4_STRICT_TIMING`/метку `perf` для wall-clock assert'ов в `test_render_win32` и части `test_edit_win32`; `gate.bat` — блокирующий `ctest -LE perf`, perf-прогон — non-blocking/`--repeat until-pass:3`. Сейчас `test_render_win32` остаётся в блокирующем гейте.
- **A3** считается закрытым только после этого.

## 4. Решение по `indent_lines` / `delete_line` (P3, продуктовое)

`indent_lines` (`win_edit_edit.c:292-295`) исключает конечную строку при `sel_col1 == 0`; `delete_line` (`:531-534`) включает. Оба поведения зафиксированы тестами (`TabMultiLineEndAtColZeroSkipsLastRow`, `CtrlYSelectionToLastLineLeavesLastLineEmpty`). Это не менять без явного решения автора: выбрать одно правило для «выделение до col 0» и обновить оба теста, либо оставить как есть и добавить комментарий-контракт.

## 5. Renderer failure status (P3)

`pixel_to_col`/`col_to_x` при отказе кэша возвращают 0/0.0f; vtable не отличает отказ от «начало строки». Вариант: out-параметр статуса в `win_edit_renderer.h` + D2D-реализация; либо задокументировать fallback'и (`line start`, `end_byte`, `origin_x`) и логировать WARN. Не блокирует Stage C.

## 6. Stage C — рефакторинг (следующий отдельный раунд)

Порядок:

1. **CMake object libraries**: `bred4_edit_objs` (view/edit/input/ctl), `bred4_render_objs`/`bred4_render_diag_objs`, `bred4_toast_test_objs`; убрать шесть копий списков из `CMakeLists.txt`.
2. **`edit_transaction()`** в `win_edit_edit.c`: `edit_txn_begin/add/end/abort/finish/post_sel`; первые сайты `type_cp:156`, `type_enter:231`, `cmd_paste:1088`, `indent_lines:284`. Не унифицировать `undo_redo`, `replace_one`, `replace_all` и частичные отказы.
3. **`brd_cells_publish/measure/invalidate`**: единая запись `line->cells` + `max_cells` + checkpoint; сначала `brd_wrap.c`, затем `brd_grid_line_cells`/`recompute_max_cells`, затем `cells_apply_edit`.
4. **`apply_op` + `brd_series.h`**: общий `apply_op(doc, op, dir)` с `default: return false`; `SERIES_QUAD_U32`/`20u`/индексы полей — в один заголовок; property-тест undo→redo для каждого `BrdOpType`.
5. **`BrdView` assign/reload anchor**: один `brd_view_assign(dst, src, keep)` вместо трёх ручных списков; `ReloadAnchorState`.
6. **TU-разрезы** в порядке риска: `win_edit_clipboard.c`, `win_main_layout.c`, `brd_doc_series.c`, `win_edit_move.c`, `brd_doc_undo.c`.
7. **Швы/доки**: нейтральные типы renderer-seam, `win_find` через services вместо `win_main_internal.h`, docs drift (T10, 29→33, 5→9 ops, `.vcxproj`, tab width).

Stage C не должен менять поведение; после каждого среза — полный гейт.

## Проверка

- `gate.bat` (Debug + Release), `build.bat DebugAsan` + ctest в `build/DebugAsan`.
- Новые тесты B3/B5 + существующие `test_edit_matrix`, monkey, split-monkey, render numeric.
- Release ctest обязан использовать `bred4_core_test` (mode 2); проверить по `build/Release/compile_commands.json`.
- Живой `bred4.exe` — только по явному разрешению автора: split + paste + undo + redo, большая строка, recovery, wrap off→on. В `bred4_dbg.log` — `flo exit: 0`.
- SVN не трогать; коммит делает пользователь. Комментарии в коде — только по делу, на английском.
