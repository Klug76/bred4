## 2026-11-04 — Stage A/B: честный Release-гейт, baseline диска, recovery-путь

**Stage A (гейт).** CMake: `BRED4_CORE_SOURCES` вынесен; `bred4_core_objs` (production, mode 2 только Debug) и `bred4_core_test_objs` (`FLO_DEBUG_MODE=2` всегда) + обёртки `bred4_core`/`bred4_core_test`; все test-цели переведены на `_test`, добавлен `bred4_glyphs_test`. В Release тестовые TU и test-core собраны с mode 2 (бенчи остались с 0), т.е. `brd_doc_verify`/self-test пула действительно работают. `test_render_win32`/`test_edit_win32` получили `BRED4_TEST_ASSETS_DIR`, helper сначала читает оттуда. `fs_policy` рекурсивно смотрит `.cpp` (owner `win_d2d_wrap.cpp` для PNG-диагностики) и знает `ReplaceFileW`; `core_pure` ищет `winbase.h`/`intrin.h` без учёта регистра. A3 (perf-метки таймингов) отложен: `test_render_win32` остаётся в блокирующем гейте.

**Stage B.** `win_file_read_bytes` отдаёт `WinFileStat`, снятый с того же handle (`GetFileInformationByHandle`); `win_session_install_file` принимает optional `disk`, fallback — прежний stat. Тест `InstallKeepsReadStatBaseline`. Recovery: `win_path_is_absolute_lexical` (drive-absolute/UNC, reject `C:rel`, `\rel`, `\\.\`, `\\?\`), нормализация через `win_path_lexical` на входе `win_recovery_peek` и в `win_session_install_recovery`; тесты `PathAbsoluteLexical`, `RecoveryRejectsRelativePath`. TIMER_SCAN больше не тикает в простое: `scan_pending` + `scan_timer_sync`, вызовы из set_doc/set_wrap/wrap_note_edit/WM_SIZE/DOC_APPLY/scan_step; `scan_timer_on` в EditState. Мелкие: WM_PAINT без документа заливает `WHITE_BRUSH`; END-affinity учитывает `h_scroll*cw`; `BrdCluster.cells`/`comp_u16` сатурируются (`sat16`, overflow → `comp_count=0`), `u16_len` клампится к `UINT16_MAX`; тест `pathological_cell_and_u16_counts_saturate`.

**Осознанно не тронуто.** `indent_lines` (исключает конечную строку при col 0) и `delete_line` (включает) оставлены как есть: существующие тесты фиксируют оба поведения, смена — продуктовое решение. B3 (фактическая дельта частичных групп) и B5 (`max_cells_row` shift) остаются. A3 (perf-метки) остаётся.

**Гейты.** Debug ctest 33/33 (60,7 с), Release ctest 33/33 (57,6 с; Release-тесты теперь с mode 2), DebugAsan 33/33 (82,7 с). `/WX` чисто, кроме vendored `ubench.h`. `bred4.exe` не запускался, SVN не трогался.
## 2026-11-04 — task-файл следующего раунда

**Документ.** Создан `docs/notes/task_next_round.md`: B3 (фактическая дельта частичных групп), B5 (`max_cells_row` при структурных правках), долги гейта (asset skip, perf-метки), продуктовое решение по `indent_lines`/`delete_line`, renderer failure status и порядок Stage C. Код не менялся; SVN и `bred4.exe` не трогались.

## 2026-11-04 — B3/B5 и долги гейта

**B3 (фактическая дельта групп).** В `win_edit_edit.c` добавлен `applied_group_ei(r0,c0,before,after,planned_insert,tail_col)`: удаление — `(r0,0)-(r0+|actual|,0)`, вставка — `(r0,0)-(r0+actual,tail_col)`, нулевая дельта — нейтральная same-row заметка. `delete_line` сравнивает `removed` с `merges` и на полном успехе сохраняет точные байтовые длины для wrap; частичный отказ уведомляет только фактически применённое. `undo_redo` запоминает `before_lines`; при расхождении `range`/`ei` с фактической дельтой note пересобирается, `is_line_prefix`/`is_series` не трогаются (у них своя семантика `delta_rows`). Тесты `SplitSiblingPartialDeleteLineDelta`/`SplitSiblingPartialUndoRedoDelta` (sweep `brd_alloc_fail_at`, проверка `delta_rows` и границ каретки соседа); `parent_proc` копирует последний `BrdEditInfo`.

**B5 (max_cells_row при структурных правках).** В `brd_doc.c` добавлен `max_cells_rows_shift(doc, at, delta)`: вставка сдвигает `max_cells_row/arg >= at` и `max_scan_row > at` (фронтир на `at` остаётся для новых строк); удаление сдвигает индексы после span, argmax внутри → -1, `max_scan_row` внутри/на конце → `at`. Вызовы в `split_line_at`, `merge_lines_at`, `delete_range_content` (многострочная ветка), `insert_range_content` (n>1); `cells_bump`/`cells_publish` армируют скан при `max_cells_row < 0 && max_cells > 0`. Тесты `MaxCellsRowShiftsOnStructuralEdits`, `MaxCellsScanFrontierShifts` (сдвиг/клампинг фронтира и публикация).

**Долги гейта.** `tests/test_assets.h`: `asset_open_or_skip` + `asset_exit_code` (exit 77 при rc==0 и отсутствии ассета); render/edit-тесты переведены на него, CMake — `SKIP_RETURN_CODE 77`. Проверено переименованием `sample_mega.json` → CTest SKIP. `tests/test_timing.h`: `BRED4_STRICT_TIMING` + `TIMING_ASSERT`; wall-clock assert'ы render/edit обёрнуты. CMake: perf-записи `test_render_win32_perf`, `test_render_win32_perf_big`, `test_edit_win32_perf` (фильтры, метка `perf`, strict env); `gate.bat` — блокирующий `ctest -LE perf`, затем non-blocking `ctest -L perf --repeat until-pass:3`. A3 закрыт.

**Гейты.** Debug 33/33 blocking + 3/3 perf, Release 33/33 + 3/3 perf, DebugAsan 33/33 blocking; `/WX` чисто. `audit_2026-11-04_merged.md` обновлён (B3/B5/A3 закрыты). `bred4.exe` не запускался, SVN не трогался.

## 2026-11-04 — P3 (col 0, renderer status) и Stage C C1–C3/C5

**P3-4 (правило col 0).** Выбрано «выделение до col 0 исключает последнюю строку». `stream_selected_rows()` в `win_edit_edit.c` теперь общий для `indent_lines` и `delete_line`; обновлены `CtrlYWithSelectionDeletesCoveredRows`, `CtrlYSelectionToLastLineKeepsIt` (бывш. `...LeavesLastLineEmpty`), `UndoRestoresRowSelectionAfterDeleteLine` и matrix-кейс `cy-rows`.

**P3-5 (renderer status).** `pixel_to_col`/`pixel_to_col_slice`/`col_to_x` получили out-параметр `bool *ok` (NULL допустим); D2D выставляет `false` на отказе кэша, fallback'и — col 0 / `origin_x`, в `pixel_to_point` — WARN. Тест `render.hit_test_status_reports_cache_failure`. Тестовые вызовы идут через обёртки `hit_col`/`col_x`/`hit_col_slice`.

**Stage C1.** CMake: object libraries `bred4_edit_objs`, `bred4_render_objs`, `bred4_render_diag_objs`, `bred4_toast_objs`/`bred4_toast_test_objs`, `bred4_log_objs`/`bred4_log_test_objs`; списки источников больше не дублируются в app/test-целях.

**Stage C2.** `EditTxn` в `win_edit_edit.c`: `edit_txn_begin/delete/end/note_delete/finish`; переведены `type_cp`, `type_enter`, `cmd_paste`, `indent_lines`. `undo_redo`, `replace_*` и частичные отказы не трогались.

**Stage C3.** `brd_cells_publish(doc,row,cells)` (запись `line->cells`, сброс stale, max grow/scan) и `brd_cells_recompute_max()` в `brd_doc.c`; на них переведены `brd_wrap.c`, `brd_grid_line_cells`, `brd_grid_recompute_max_cells`, `cells_apply_edit`. Побочный эффект: точная ширина мега-строки публикуется при измерении, поэтому тест переименован в `SplitPasteMegaClipRevealsWhenMeasured` (каретка видна сразу, без ожидания scan publish).

**Stage C4 (частично).** Создан `src/core/brd_series.h`: `SERIES_QUAD_U32`/`SERIES_QUAD_BYTES`/`SERIES_HEADER_BYTES`/`SERIES_F_*`/`SERIES_I_*`; `brd_doc.c` и `brd_view.h/c` используют общие константы. Полное слияние `undo_apply`/`redo_apply` в `apply_op` и property-тест по всем `BrdOpType` не делались.

**Stage C5.** `brd_view_assign(dst,src,keep_display)` заменил ручные списки полей в `win_edit_copy_view`/`win_edit_restore_view`; reload-якорь сведён в `ReloadAnchorState reload_src` (копирование одним присваиванием).

**Гейты.** Debug 33/33 blocking + 3/3 perf, Release 33/33 + 3/3, DebugAsan 33/33 blocking; `/WX` чисто (кроме vendored `ubench.h`). `bred4.exe` не запускался, SVN не трогался.

**Осталось.** Stage C4: общий `apply_op` + property-тест; C6: TU-разрезы (`win_edit_clipboard.c`, `win_main_layout.c`, `brd_doc_series.c`, `win_edit_move.c`, `brd_doc_undo.c`); C7: renderer-seam, `win_find` через services, docs drift.

## 2026-11-04 — Stage C4/C6: apply_op, clipboard TU, docs drift

**C4 (apply_op).** `undo_apply`/`redo_apply` слиты в единый `apply_op(doc, op, dir)` (-1 undo, +1 redo) с `switch` по всем 9 `BrdOpType` и `default: return false`. Сохранены порядок fallible-шагов, caret_before/after, series-указатели и `line_deltas`; `brd_doc_undo`/`redo` вызывают `apply_op`. Добавлен property-тест `DocFixture.EveryOpTypeUndoRedoRoundTrips`: для каждого типа op — правка, undo к исходным байтам, redo к байтам после правки, повторный undo.

**C6 (clipboard).** Блок copy/cut/paste (clip_units_of, fake clipboard, copy_selection, paste source/segments/blob, cmd_paste) вынесен из `win_edit_edit.c` в новый `win_edit_clipboard.c` (509 строк). В `win_edit_internal.h` вынесены `EditTxn` и прототипы `edit_txn_*`, `range_ei/_len`, `range_insert_bytes`, `win_edit_delete_selection/after_edit/notify_doc_changed`, `pos_suffix`, `win_edit_cmd_copy/paste`; `edit_exec` вызывает `win_edit_cmd_*`. Файл добавлен в `bred4_edit_objs`.

**C7 (docs drift).** `ARCHITECTURE.md`: убран несуществующий `.vcxproj`, `BrdDeriv` больше не приписывает себе T10/lex_end, 5→9 операций, 29→33 blocking + 3 perf записи; `REQUIREMENTS.md` Т5: tab width фиксирована 4 (настройка — backlog).

**Гейты.** Debug 33/33 blocking + 3/3 perf, Release 33/33 + 3/3, DebugAsan 33/33 blocking; `/WX` чисто. `bred4.exe` не запускался, SVN не трогался.

**Осталось.** C6: TU-разрезы `win_main_layout.c`, `brd_doc_series.c`, `win_edit_move.c`, `brd_doc_undo.c`; C7: нейтральные renderer-seam типы и `win_find` через services.

## 2026-11-04 — Stage C6/C7: TU-разрезы и швы

**C6 (TU-разрезы).** `brd_doc.c` разделён на `brd_doc_series.c` (replace-all series) и `brd_doc_undo.c` (`apply_op`, undo/redo); общие примитивы (`count_escapes_in`/`escapes_*`/`cells_bump`/`touch_active_line`/`cells_after_edit`/`cells_apply_edit`/`split_line_at`/`merge_lines_at`/`delete_range_content`/`insert_range_content`/`blob_last_piece`/`fill_range_out`/`activate_line`/`cells_walk`) вынесены в `brd_doc_internal.h`. `win_edit_edit.c` разделён на `win_edit_clipboard.c` и `win_edit_move.c`; `EditTxn`, `edit_txn_*`, `range_*`, `win_edit_delete_selection/after_edit/notify_doc_changed`, `pos_suffix`, `win_edit_cmd_copy/paste`, `word_move`, `exec_move`, `exec_block_move` — в `win_edit_internal.h`. `win_main.c` разделён на `win_main_layout.c` (`win_main_layout`, `win_main_toast_relayout`).

**C7 (швы).** `BrdGlyphPos` вынесен в `win_edit_renderer_types.h`; `win_edit_renderer.h` больше не включает `d2d_com/win_d2d_wrap.h` (нейтральный seam-заголовок). `win_find.c` больше не включает `win_main_internal.h`: `WinFindServices` (pane/dpi/instance/mru/mru_ensure_loaded/dialog_buttons) регистрируется в `win_main.c` и в `test_find_win32.c`.

**Гейты.** Debug 33/33 blocking + 3/3 perf, Release 33/33 + 3/3, DebugAsan 33/33 blocking; `/WX` чисто. `bred4.exe` не запускался, SVN не трогался. Stage C закрыт.

## 2026-11-04 — финальный аудит раунда

Закрыты B3/B5, долги гейта, P3 (col 0, renderer status), Stage C C1–C7. Финальный гейт: Debug 33/33 blocking + 3/3 perf, Release 33/33 + 3/3, DebugAsan 33/33 blocking; `/WX` чисто (кроме vendored `ubench.h`). Отчёт: `docs/notes/final_audit_2026-11-04.md`. Живой `bred4.exe` не запускался, SVN не трогался.

## 2026-11-04 — разбор живого лога

**Лог.** Последняя сессия `build/bred4_dbg.log` (19:19): recovery write/claim/restore, Save As cancel, clean close, `flo exit: 0`; OOM/exception/verify-ошибок нет. Повторявшийся `ERR undo: step failed` — пустой undo-стек после restore/серии undo, не отказ применения.

**Исправлено.** `brd_doc_can_undo/can_redo` + `undo_redo` различает «nothing to do» (DEBUG) и реальный `step failed` (ERROR); штатный `=== bred4 exit ===` переведён в INFO; `delete line: edit failed` теперь пишет `r0/r1/len/tail`.

**Открытый след.** Старый прогон 13:23 (`sample_minified.js`, Tab/Enter/Enter/Ctrl+Y) дал `delete line: edit failed`; текущая сборка сценарий ещё не повторяла. Нужен повтор на текущей Debug-сборке; при повторе в логе будет контекст диапазона.

**Гейты.** Debug 33/33 + 3/3 perf, Release 33/33 + 3/3, DebugAsan 33/33 blocking; `/WX` чисто. `bred4.exe` в этом раунде не запускался, SVN не трогался.

## 2026-11-04 — подтверждение лога: huge-line сценарий чист

Проверочный прогон 19:36 на `sample_minified.js`: Ctrl+End → Tab×2 → Enter×4 → Ctrl+Y → серия Ctrl+Z. `delete line: edit failed` отсутствует; пустой undo — `DBG undo: nothing to do`; recovery 2,35 МБ write/claim/restore/view и последующие запуски чистые, `flo exit: 0`, `=== bred4 exit ===` теперь INF. Старый `ERR delete line` из 13:23 на текущей сборке не воспроизводится. Блокирующих проблем нет; остаётся ручная приёмка и коммит автора.
