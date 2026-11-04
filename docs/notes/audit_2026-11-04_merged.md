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
| Baseline диска после чтения; recovery-путь/delete | полный | P1 | **частично** | проверка `win_recovery_delete` и `NO_POOL` сделана; stat с handle чтения и валидация recovery-пути — открыто |
| Частичные уведомления групп (delete_line/undo_redo) | ZCode P2-1 | P2 | открыто | фактическая дельта из `line_count` |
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

## Статус Stage 1–2 (2026-11-04)

- Grid: `src/core/brd_grid.c` — корректный `whole`, `map_reaches` для окна за концом строки, guard'ы `cell_to_byte`/`col_of_cell`. Тест `tests/test_brd_grid.c`.
- Save: `src/platform/win32/win_file_io.c` — уникальный temp, `CREATE_NEW`, fallback только `ERROR_ACCESS_DENIED`. Тест `tests/test_file_io_win32.c`.
- Load/recovery: `win_main.c`, `win_main_recovery.c`, `win_main_save.c` — новый документ в отдельном пуле `win_pool_create`, старый уничтожается после `win_session_install_*`; `NO_POOL` возвращает `.brd` в пространство имён вместо `.oversize`. Тест `tests/test_session_win32.c`.
- P1: sticky range redo, wrap `content_version`, wrap-reset OOM rollback, точные длины replace/overwrite, `cmd_paste del_ok`, `set_caret` от checkpoint, drag/pending-состояние, row-cache tombstones/владение буферами, zero-init.
- API/robustness: границы `get_text_range`, кламп `insert_bytes`, утечка паттерна в `brd_search`, `scan_step` done, `file_name_only` NULL, BLOCK-каретка в double, проверка `win_recovery_delete`.
- Гейт: Debug ctest 33/33, Release ctest 33/33, DebugAsan 33/33, `/WX` чисто (кроме vendored `ubench.h`).

Осталось: stat baseline с handle чтения, валидация recovery-пути, частичные уведомления групп, `max_cells_row`, переполнение cluster-счётчиков, статус отказа renderer-vtable, тестовые/CMake-улучшения и Stage 3.
