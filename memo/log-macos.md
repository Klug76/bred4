## 2026-12-07 — C1: разрез brd_edit_state.c на домены

**Что сделано.** 6494-строчный `brd_edit_state.c` разрезан на `brd_edit_core.c` (2060 строк: txn/typing/deletes/commands/lifecycle) и домены `brd_edit_find.c` (442), `brd_edit_persist.c` (444), `brd_edit_block.c` (1507), `brd_edit_clip.c` (662), `brd_edit_wrap.c` (524), `brd_edit_move.c` (859); общие объявления — `brd_edit_state_internal.h` (101 строка). Публичный `brd_edit_state.h` не менялся, порядок вызовов и undo-payload'ы те же. Порядок срезов задан рёбрами зависимостей: find — лист, persist не зависит от block, clip/paste требуют block, move — block и wrap.

**Коллизия Win32.** Аудит плана поймал блокирующий дефект до кода: `win_edit_view.c` уже определяет глобальные `wrap_on`, `edit_cell_of_col`, `scroll_to_rows`, `scroll_to_cells`, `wrap_caret_cell/visual`, `max_scroll_h`, `clamp_scroll`, `col_of_cell`, `ensure_caret_visible`, `sel_snap_of`; снятие `static` дало бы duplicate symbol при линковке `bred4.exe`. Все выходящие наружу хелперы получили префикс `es_` (включая `es_word_move`, `es_caret_cluster_strict`, `es_notify_doc_changed`); TTY и Swift-слой сверены — коллизий нет. Windows-сборка не запускалась.

**Проверка.** После каждого среза: `./build.sh Debug`, `ctest -LE perf`, затем скрипт сравнивал перенесённые блоки с `HEAD` после тех же переименований — byte-identical (main и новый TU). `git diff --numstat` без переворотов EOL: Serena с её `line_ending: crlf` для LF-файлов не использовалась, CMake-вставки — с сохранением CRLF. Итог: Debug 62/62, DebugAsan 50/50; `test_edit_replay` и `test_edit_state` без изменений ожиданий; `bred4` не запускался.

**Дальше.** C2b — конструкторы `brd_ei_*` и `BrdEditKind` поверх готового валидатора; B3 (`_Atomic`) по-прежнему требует MSVC/Windows. План и аудит — `docs/notes/{plan,audit_plan}_edit_split_2026-12-07.md`.
## 2026-12-07 — C2b: BrdEditInfo kind и конструкторы

**Что сделано.** В `BrdEditInfo` добавлен `BrdEditKind kind` (`LEGACY/SINGLE/RANGE/PREFIX/SERIES/BLOCK`, `LEGACY = 0`) и конструкторы `brd_ei_single[_len]`, `brd_ei_range[_len]`, `brd_ei_prefix`, `brd_ei_series`, `brd_ei_block` (`brd_doc.h`, реализации в `brd_view.c`). Конструкторы заполняют bool-зеркала и kind; `brd_edit_info_valid` проверяет совпадение kind с семьёй флагов, `range_len_known` только у single/range, `line_deltas` только у prefix; `LEGACY` с одной семьёй остаётся валидным. Мигрированы производители: `es_range_ei*` и `es_wrap_rows_ei`/`es_applied_group_ei` (core), все 12 EI в `brd_doc_undo.c`, series/block в `brd_doc_series.c`/`brd_doc_block.c`, prefix в `brd_doc.c`, `range_ei*`/`nei`/`rnet` в `win_edit_edit.c`. Одиночные правки `brd_doc.c` оставлены `LEGACY` — default-семейство до C2c.

**Найдено реализацией.** Undo-range несёт наблюдаемый точный `delta_cols` для same-line (тест `RangeUndoRedoReportsByteDelta` падал на каноническом ±1), а для multi-row — 0; поэтому producer после `brd_ei_range` сохраняет прежнюю формулу длины. Это ровно риск, отмеченный в аудите плана.

**Тесты.** `BrdView.EditInfoKinds` (валидность и kind конструкторов, негативные комбинации: kind vs флаги, неизвестный kind, range_len у prefix, line_deltas у range, LEGACY), kind-ассерты в `IndentRange`, `RangeUndoRedoReportsByteDelta`, `UndoRevertsSingleInsert`, series/block replace и undo/redo. Debug `ctest -LE perf` 62/62, DebugAsan 50/50. Windows-сборка не запускалась; win-правки проверены только чтением. План/аудит — `docs/notes/{plan,audit_plan}_ei_kind_2026-12-07.md`.
## 2026-12-07 — C3: TTY-мышь на core-жестах, win selection codec

**TTY.** В `tty_keys.c` добавлен `tty_mouse_hit` (row/col/cell/affinity), клики идут через `brd_edit_click` (CLICK/EXTEND/WORD/LINE), drag — через `brd_edit_drag_to` с fallback на EXTEND, release — `brd_edit_drag_end`; `mouse_point` и `mouse_select_word` удалены. Gutter остался платформенным: `BRD_EDIT_CLICK_LINE` не двигает каретку, а gutter-click ставит её в конец строки, поэтому `mouse_select_lines` сохранён. `pane_view_copy` переведён на `brd_edit_set_wrap` + `brd_edit_copy_view_from` + копию четырёх display-флагов; ручные selection/anchor/banchor и capture/restore persist убраны.

**Осознанные изменения.** Drag после двойного клика теперь расширяет по словам (`ES_DRAG_WORD`, win/mac-паритет), а не stream'ом от начала слова; тройной клик оставляет каретку на конце слова, а не в конце строки — `TtyApp.TripleClickSelectsLine` обновлён на 5 с комментарием. Новый тест `TtyApp.DoubleClickDragExtendsByWords`. Остальные mouse/split-тесты (click/drag/gutter/double/triple) зелёные без правок.

**Win.** `WinSelSnap`, `snap_encode` и `sel_snap_of` удалены из `win_edit_view.c`/`win_edit_internal.h`; два вызова в `win_edit_edit.c` переведены на `brd_edit_sel_snap(&st->core, ...)`. Core-codec побайтово совпадает, undo-payload не менялся. Windows-сборка не запускалась — правка проверена чтением.

**Гейты.** Debug `ctest -LE perf` 62/62, DebugAsan 50/50. План/аудит — `docs/notes/{plan,audit_plan}_c3_gestures_2026-12-07.md`. Дальше — C4 (`BrdDoc` подструктуры) и D; B3 ждёт MSVC.
## 2026-12-07 — D1: policy-тест слоёв ядра

**Что сделано.** `tests/check_core_layers.cmake` фиксирует направления include'ов внутри `src/core/**`: слой 0 — фундамент (pool/grid/wrap/lex/diag/...), слой 1 — doc/save/snapshot/print/view/series/glyphs, слой 2 — `brd_edit_*`. Ребро вверх разрешено только из baseline (8 записей: grid/wrap/deriv/search/bracket/diag/lex → `brd_doc.h`, mru → `brd_view_persist.h`); новое ребро вверх роняет тест. Include'ы нормализуются (`core/` префикс, относительный путь, basename); неоднозначный basename — fatal. Зарегистрирован как `core_layers` (`fast;policy`, TIMEOUT 60).

**Проверка.** Негативный кейс на копии дерева: `#include "brd_edit_state.h"` в `brd_grid.c` даёт падение с парой `brd_grid.c -> brd_edit_state.h`; без include тест зелёный. Debug `ctest -LE perf` 63/63, DebugAsan 51/51.

**C4 отложен.** Подструктуры `BrdDoc` (`BrdCellsScan`/`BrdScratch`/`BrdLexState`/`BrdDocSizes`) — ~1000 обращений к полям по всем слоям, выигрыш только в читаемости; `plan_core_fixes` сам допускает отсрочку. Следующий кандидат — D2 (UBSan), затем D3 (soak), D4 (документация); B3 ждёт MSVC. План/аудит — `docs/notes/{plan,audit_plan}_core_layers_2026-12-07.md`.
## 2026-12-07 — D2: UBSan-гейт и выравнивание пула

**Что сделано.** Добавлен `BRED4_UBSAN` (clang/gcc): `-fsanitize=undefined -fno-sanitize-recover=all -fno-omit-frame-pointer` на C/CXX compile и link (genex'ы), MSVC и одновременный ASan дают `FATAL_ERROR`; Swift-таргеты в UBSan-дереве не создаются (условие `NOT BRED4_ASAN AND NOT BRED4_UBSAN`). `build.sh` получил конфиг `UBSan` → `build/UBSan` с `-DBRED4_UBSAN=ON`; переменная флагов переименована `asan` → `san`.

**Найденная UB.** UBSan сразу упал на `flo_pool.c:156`: `FLO_GRANULARITY` был `4u`, а `FloHeader` содержит `size_t`/указатели и требует 8-байтового выравнивания — каждый следующий заголовок после первого оказывался misaligned (на x86/arm64 это «работало»). Granularity заменён на `_Alignof(FloHeader)`; блоки теперь округляются по выравниванию заголовка (до нескольких байт на аллокацию), внешнее поведение не менялось. После правки других срабатываний на core+tty нет.

**Гейты.** UBSan `ctest -LE perf` 51/51; перепроверены Debug 63/63 и DebugAsan 51/51 после смены раскладки пула. Release/Windows не запускались. План/аудит — `docs/notes/{plan,audit_plan}_ubsan_2026-12-07.md`. Остались D3 (soak), D4 (документация); C4 отложен, B3 ждёт MSVC.
## 2026-12-07 — D3: детерминированный soak-тест

**Что сделано.** `tests/test_brd_soak.c` (`slow;core`, TIMEOUT 300, Asan-env): xorshift-корпус 40–160 строк (ASCII + UTF-8, LF/CRLF, пустые и длинные строки), операции insert/delete/enter/backspace/indent/replace-all/undo-redo; undo прогоняется до `more == false`, затем redo, и сериализованный документ сравнивается байт-в-байт. Каждые 8 итераций — save→reload во втором пуле с сравнением строк/EOL/escape_count/`brd_doc_text_bytes`. После каждой успешной мутации `brd_doc_validate` + `brd_doc_verify`. Env `BRED4_SOAK_ITERS` (60) и `BRED4_SOAK_SEED` (1), никакого времени/`rand()`.

**Найдено тестом.** Doc-API байтовый: случайные байтовые колонки резали UTF-8 кластеры, и `validate` падал. В soak добавлен `snap_col` (как в UI) для insert/delete/enter/backspace, а backspace получает `count = col - brd_doc_col_step(doc,row,col,-1)`, то есть удаляет целый кластер. Это контракт вызывающего, ядро не менялось. После правки прогнаны seed 1–12 по 300 итераций — зелёные.

**Гейты.** Debug `ctest -LE perf` 64/64, DebugAsan 52/52, UBSan 52/52. План/аудит — `docs/notes/{plan,audit_plan}_soak_2026-12-07.md`. Остался D4 (документация); C4 отложен, B3 ждёт MSVC.
## 2026-12-07 — D4: актуализация документации, handoff закрыт

**Документы.** `docs/ARCHITECTURE.md` §11 переписан под текущее дерево: 65 записей ctest, 64 блокирующие (62 `fast` + 2 `slow`: stress и soak), метки `core` 56 / `policy` 7 / `tty` 9 / `win32` 1; Asan/UBSan-деревья — 52; Win32-линия добавляет свои 18 целей, perf-записи вне блокирующего гейта. `docs/notes/pool_budget.md` получил §6: `max_bytes` 256 МиБ (bulk — точно, одиночные — soft через `pool_floor`), trim сохраняет saved-baseline/redo-tail/открытую группу, A1 overflow-guard; остаток — UI-тосты, live-счётчик, дефрагментация, Release-детерминизм. В `brd_doc.h` уточнён комментарий `max_bytes`; контракты `BrdLineBytes` (borrowed, умирает на doc/pool вызове) и file-ownership в `brd_print.c` уже были документированы ранее и не дублировались. Дежурные факты обновлены на текущие счётчики 64/52/52.

**Итог.** Handoff `handoff_core_fixes_2026-12-07.md` исчерпан: C1 (разрез edit state на 7 TU), C2b (`BrdEditKind` + конструкторы), C3 (TTY-жесты на core, win selection codec), D1 (`core_layers`), D2 (UBSan + выравнивание `FloHeader`), D3 (`test_brd_soak`), D4 (документация). Debug `ctest -LE perf` 64/64 после правок. Осталось только B3 (`_Atomic` — нужна Windows/MSVC-проверка), отложенный C4 (подструктуры `BrdDoc`, readability-only) и Release-гейт по указанию автора. `bred4` не запускался.
