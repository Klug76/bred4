# Аудит docs/notes/plan_t5_2_win32_w2_2026-11-23.md (план W2)

Дата: 2026-11-23. Метод: сверка плана с кодом (win_edit_move.c,
core brd_edit_state.c, edit_exec, CMake, тесты). Код не менялся.

**Вердикт.** Исполним как написан; P1 нет. Core-движение —
построчный порт win, карта команд/удаления/сборка верны, env-хук W1
покрывает весь caret-хвост. Две проверочные дыры (P2) и уборка мёртвых
дублей (P3) внесены в план тем же коммитом.

## Подтверждённые факты

1. **Паритет.** `brd_edit_move` (`brd_edit_state.c:1067-1380`) — порт
   `exec_move` (`win_edit_move.c:136-424`): BLOCK-диспетч, BLOCK
   Home/End-collapse, collapse-to-edge, extend-anchor, все ветки,
   vspace/goal-хвост. `es_block_move` (`:4770-4806`) ≡ `exec_block_move`
   (`:428-461`), `es_block_collapse_to_cell` (`:4219-4235`) ≡
   `win_block_collapse_to_cell` (`win_edit_block.c:861-875`),
   `word_move`/`wrap_step_horiz`/`wrap_move_to_visual`/
   `es_first_nonspace_cell`/`caret_cell_now` идентичны. Page/screen
   используют `vp->rows`, а `win_edit_viewport` отдаёт `visible_rows`.
   Единственная замена — `col_step_portable` вместо renderer `col_step`
   (та же affinity-логика и срез wrap-ряда; для не-wrap —
   `brd_doc_col_step`).
2. **Карта.** Все movement-`WinEditCmd` имеют `BrdEditMove`; BLOCK_*
   идёт через `brd_edit_move` (диспетч в `es_block_move` до switch).
   Win сейчас special-cases BLOCK и держит SELECT_ALL/CLEAR_SELECTION
   inline (`win_edit_edit.c:408-413,448-461,473-476`) — сворачиваются.
   ESCAPE остаётся платформенным (find-coupling).
3. **Кросс-TU.** `line_len_of` — единственный: декларация
   `win_edit_internal.h:266`, определение `win_edit_move.c:6-11`, вызовы
   `win_edit_input.c:233` (значение не используется, `(void)len`) и
   `:1450`, `win_edit_edit.c:457-458` (уходит с SELECT_ALL).
   `word_move`/`exec_move`/`exec_block_move` — только move-файл и
   `edit_exec`; остальные file-static. Дубликата в `win_edit_view.c` нет.
4. **Сборка.** `CMakeLists.txt:443` — единственная запись; VS-проекта в
   репо нет, тесты линкуют object-библиотеку, policy-скрипты TU не
   перечисляют.
5. **Хвосты.** В `exec_move` нет своих `win_log`/`prof`/`pending_high`;
   лог/профы — в `exec_hotkey`, `pending_high` сбрасывают вызывающие.
   caret-хвост покрыт core `brd_edit_finish_caret` + `edit_env_caret`
   (blink, seal timer, scrollbar, scan, invalidate, `BRED4WM_CARET`).
6. **Тесты.** Matrix: `MovementAndCollapse`, `HotkeyTable`,
   `InvariantSweep`; win-оракул: wrap-серии (`WrapArrowsAtRowEnds`,
   `WrapHomeAndEndPerVisualRow`, `WrapArrowDownKeepsScreenColumn`,
   `WrapShiftSelectionAcrossBreak`, `WrapArrowsAcrossLineBoundaries`,
   `WrapPageDownMovesVisualRows`, `WrapHomeAtRowEndStaysInThatRow`,
   `WrapRightArrowFromContinuationRowStart`), `ScreenTopBottomJumpsToViewportEdges`,
   goal/vspace (`StickyGoalCellSurvivesUpDown`, `VSpaceArrowsStep…`,
   `VSpaceVerticalKeepsGoalCell`, `VSpaceUpOnFirstLineKeepsGoalCell`),
   block (`BlockMoveClampsAtLastLine`, `AxisHomeFirstNonspaceThenZero`,
   `AxisEnd*`), select-all (`CtrlASelectsAllAndCopies`,
   `SelectAllCoversTrailingEmptyLine`,
   `CtrlAAnchorsSelectionAtDocumentStart`).
7. **Caret-сообщения не считаются** ни одним тестом; единственный
   счётчик — `g_doc_changed_count` (OOM), к выделению не относится.
   Core-тест `ClearSelectionKeepsCaret` прямо ожидает один caret-callback.

## Находки

### P2 (исправлено в плане)

1. **Perf-оракул `col_step` не в гейте.** Тайминговые проверки —
   `Edit.MegaLineArrowExecCost` (`test_edit_win32.c:6519-6555`,
   10/50 мс на клавишу) и `Edit.MegaWrapCaretCost` (`:6742`), target
   `test_edit_win32_perf`; `gate.bat` считает perf non-blocking. В §4
   добавлено: прогнать оба целевым прогоном.
2. **Нет win-level проверки non-wrap PAGE.** `ScreenTopBottom*` —
   SCREEN, `WrapPageDown*` — wrap; неверный маппинг PAGE прошёл бы
   (matrix `HotkeyTable` сравнивает hotkey с тем же `edit_exec`).
   В §4 добавлен `Edit.PageDownMovesViewportRows`.

### P3 (учтено)

3. **Мёртвые win-дубли:** `win_block_collapse_to_cell`
   (`win_edit_block.c:861`, decl `:211`) и `goal_sync_layout`
   (`win_edit_view.c:669`, decl `:242`) после W2 без вызовов —
   добавлены в §2 на удаление (`/WX` их не ловит, они не static).
4. **Нет теста `WrapLeftArrow*`** — §4 заменён на реальные имена
   (`WrapArrowsAtRowEnds`, `WrapArrowsAcrossLineBoundaries`).
5. **CLEAR_SELECTION:** через core добавит restart blink/
   `scan_timer_sync`, не только scrollbar/status; без doc — no-op
   (у win очищал безусловно, практически недостижимо). Отмечено в §3.
6. **Prof движения замолкает** (goal/col/caret_cell/visual/reveal) —
   осознанная потеря детализации, отмечено в §3.
7. **`false` у `brd_edit_move` — легальный no-op**, логировать нельзя
   (Alt+Shift+стрелка под wrap). Отмечено в §1.
8. **ARCHITECTURE.md:48** ещё называет `win_edit_move` — обновляется в
   W2-коммите; §4 уточнён.
9. **Мёртвый `len`** в `win_edit_input.c:233` убирается при переносе
   `line_len_of`.
