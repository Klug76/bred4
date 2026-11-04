# Сверка аудитов bred4 — 2026-11-04

Источники:

- [audit_2026-11-04.md](audit_2026-11-04.md) — полный аудит: 3 P0, 9 P1, P2/API, рефакторинг, тесты, drift.
- [audit_2026-11-04_zcode.md](audit_2026-11-04_zcode.md) — второй взгляд: 2 P1 и техдолг UI-слоя; вывод «критических дефектов нет».

ZCode точен в описании UI-рефакторинга и подтверждён по коду (A1, A2, A4–A6, P2-2/P2-3/P2-5/P2-6, большинство P3), но неполно покрывает P0: не нашёл seeded-карту grid, коллизию `<path>.tmp` и двойную residency при загрузке/recovery. Ниже — объединённый реестр; приоритеты взяты из полного аудита.

## Реестр

| Находка | Источник | Приоритет | Статус | Действие |
|---|---|---|---|---|
| `BrdDeriv.whole` для seeded-карты → OOB в `cell_to_byte` | полный | P0 | **исправлено 2026-11-04** | `whole` только при walk от 0; guard `lo == 0`; тест `seeded_short_window_is_not_whole` |
| `<path>.tmp` + `CREATE_ALWAYS`: потеря чужого `.tmp`, гонка | полный | P0 | **исправлено 2026-11-04** | уникальный temp, `CREATE_NEW`, fallback только на ACL; тест `AtomicSaveLeavesUserTmpAlone` |
| Новый `BrdDoc` при живом старом → ложный NO_POOL, recovery в `.oversize` | полный | P0 | **исправлено 2026-11-04** | новый документ в отдельном пуле; старый пул уничтожается после install; NO_POOL больше не карантинится; тест `InstallFromSeparatePoolFreesOld` |
| Wrap stale после toggle off → правки → toggle on | оба | P1 | **исправлено 2026-11-04** | `content_version` в ключе сброса; тест `WrapToggleRebuildsAfterEditsWhileOff` |
| `cmd_paste` игнорирует провал удаления выделения | оба | P1 | **исправлено 2026-11-04** | проверка `delete_selection_ops`, ранний выход без notify |
| Redo теряет range-аннотацию группы | полный | P1 | **исправлено 2026-11-04** | `fill_range_out` sticky; тест `MultiLineSelectionDeleteReportsRangeOnUndoAndRedo` |
| `brd_wrap_reset` при OOM: `line_count>0/nblocks=0` | полный | P1 | **исправлено 2026-11-04** | rollback в пустое состояние, `total=0` |
| Replace-one передаёт net-дельту вместо old/new длин | полный | P1 | **исправлено 2026-11-04** | `range_len_known` для overwrite/replace; тест `ReplaceOneKeepsWrapBreaksExact` |
| Row cache: probe-цепочки + потеря буферов при reserve | оба | P1 | **исправлено 2026-11-04** | tombstones для probe; освобождение буферов `!used` при reserve |
| Неинициализированные `dim/pad`, `BrdFindOutcome` | полный | P1 | **исправлено 2026-11-04** | zero-init кластеров и outcome |
| Baseline диска после чтения; recovery-путь/delete | полный | P1 | **исправлено 2026-11-04** | `win_file_read_bytes` отдаёт stat с того же handle; absolute-path validation в recovery/session; delete/NO_POOL проверены |
| Частичные уведомления групп (delete_line/undo_redo) | ZCode P2-1 | P1 | **исправлено 2026-11-04** | `applied_group_ei`: дельта из фактического `line_count`; тесты `SplitSiblingPartialDeleteLineDelta`, `SplitSiblingPartialUndoRedoDelta` |
| `max_cells_row` при структурных правках | полный | P2 | **исправлено 2026-11-04** | `max_cells_rows_shift` в split/merge/delete_range/insert_range; `max_scan_row/arg`; тесты `MaxCellsRowShiftsOnStructuralEdits`, `MaxCellsScanFrontierShifts` |
| drag_update без гейта wrap; `set_caret` от байта 0 | ZCode P2-2/P2-3 | P2 | **исправлено 2026-11-04** | гейт `drag_block` при wrap; seed от checkpoint; сброс drag/pending_high |
| `edit_transaction()` в `win_edit_edit.c` | ZCode A2 | рефактор | открыто | ~12 мест/18 хвостов; helper после P1 |
| `brd_cells_publish()` — единая запись cells/max/checkpoint | ZCode A1 | рефактор | открыто | перевести doc/grid/wrap |
| `apply_op` + общая series-schema | ZCode A5 | рефактор | открыто | убрать зеркальные switch и копию `SERIES_QUAD_U32` |
| `exec_move` / `win_edit_edit.c` / `brd_doc.c` / `win_main.c` | ZCode A4 + полный | рефактор | открыто | разрезать по ответственностям |
| `BrdView` copy/restore helper | ZCode A6 | рефактор | открыто | один список полей |
| OOM-шов, Release-проверка `flo_free`, MAX_PATH, O(doc) поиск | ZCode A7 | P2/P3 | открыто | по мере роста; MAX_PATH уже в PLAN, IME вне v1 |

## Поправки к ZCode

- A2: дублирование не в ~10 местах, а примерно в 12 функциях/18 хвостах; список в отчёте неполон (`backspace`/`delete_fwd`, четыре ветки `delete_word`).
- A4: `exec_move` действительно 231 строка, но веток 16 (18 case-меток), а не 15; `type_cp`/`type_enter` — около 80% совпадения, не 90%.
- P2-1: для undo направление другое — группа обрывается до group-start, уведомление занижает; для redo завышает. Формулировка «всегда полный диапазон» неточна.
- P2-7: контракт `win_edit_copy_view` всё же говорит о копировании scroll; не оговорена только конвертация visual-row между панелями разной ширины.
- A7/MAX_PATH: ограничение уже зафиксировано в `PLAN.md`; пункт «добавить в REQUIREMENTS» устарел.
- P2-5: утверждение «тесты закрывают flo_pool режимом 2» неверно для Release: `flo_pool.c` входит в `bred4_core`, где Release компилируется с `FLO_DEBUG_MODE=0`.
- Вывод «критических дефектов нет» неверен: три P0 подтверждены и уже исправлены.

## Статус Stage 1–2 и A/B (2026-11-04)

- Grid: `src/core/brd_grid.c` — корректный `whole`, `map_reaches` для окна за концом строки, guard'ы `cell_to_byte`/`col_of_cell`. Тест `tests/test_brd_grid.c`.
- Save: `src/platform/win32/win_file_io.c` — уникальный temp, `CREATE_NEW`, fallback только `ERROR_ACCESS_DENIED`. Тест `tests/test_file_io_win32.c`.
- Load/recovery: `win_main.c`, `win_main_recovery.c`, `win_main_save.c` — новый документ в отдельном пуле `win_pool_create`, старый уничтожается после `win_session_install_*`; `NO_POOL` возвращает `.brd` в пространство имён вместо `.oversize`. Тест `tests/test_session_win32.c`.
- Stage A: `bred4_core_test`/`bred4_glyphs_test` с `FLO_DEBUG_MODE=2` для всех тестов (Release ctest теперь реально проверяет verify/self-test); `BRED4_TEST_ASSETS_DIR` у render/edit-тестов; `fs_policy` смотрит `.cpp` и `ReplaceFileW`; `core_pure` ищет `winbase.h`/`intrin.h`.
- Stage B: baseline диска с handle чтения (`InstallKeepsReadStatBaseline`); absolute-path validation recovery (`RecoveryRejectsRelativePath`, `PathAbsoluteLexical`); TIMER_SCAN arm/disarm по `scan_pending`; WM_PAINT без документа заливает фон; END-affinity учитывает `h_scroll`; cluster-счётчики сатурируются (`pathological_cell_and_u16_counts_saturate`).
- Гейт: Debug 33/33 blocking + 3 perf, Release 33/33 blocking + 3 perf, DebugAsan 33/33 blocking, `/WX` чисто (кроме vendored `ubench.h`).
- Долги гейта: `asset_open_or_skip()` + `SKIP_RETURN_CODE 77` (отсутствующий asset → SKIP); `BRED4_STRICT_TIMING` + метка `perf` для wall-clock assert'ов, блокирующий `ctest -LE perf`, perf-прогон non-blocking с `--repeat until-pass:3`. A3 закрыт.
- P3: `indent_lines`/`delete_line` сведены к правилу «выделение до col 0 исключает последнюю строку» (`stream_selected_rows`, тесты `CtrlYWithSelectionDeletesCoveredRows`, `CtrlYSelectionToLastLineKeepsIt`); renderer hit-test получил out-параметр статуса (`pixel_to_col`/`pixel_to_col_slice`/`col_to_x`, тест `hit_test_status_reports_cache_failure`).
- Stage C (2026-11-04): object libraries `bred4_edit_objs`/`bred4_render_objs`/`bred4_render_diag_objs`/`bred4_toast_*_objs`/`bred4_log_*_objs`; `EditTxn` (`edit_txn_begin/delete/end/note_delete/finish`) в type/enter/paste/indent; `brd_cells_publish` + `brd_cells_recompute_max` (grid/wrap/apply_edit); `brd_series.h` с layout/полями series; `brd_view_assign` + `ReloadAnchorState`; единый `apply_op(doc, op, dir)` для всех 9 `BrdOpType` + property-тест `EveryOpTypeUndoRedoRoundTrips`; TU-разрезы `win_edit_clipboard.c`, `win_main_layout.c`, `brd_doc_series.c`, `win_edit_move.c`, `brd_doc_undo.c` (общие примитивы — `brd_doc_internal.h`/`win_edit_internal.h`); нейтральный `win_edit_renderer_types.h` (vtable больше не тянет `d2d_com`); `win_find` через `WinFindServices` вместо `win_main_internal.h`; docs drift (`.vcxproj`, T10, 5→9 ops, 33+3 tests, tab width).

Stage C закрыт. Остались продуктовые/опциональные пункты вне рефакторинга (renderer failure status закрыт; новых долгов нет).

Итоговый аудит раунда: `docs/notes/final_audit_2026-11-04.md`.
