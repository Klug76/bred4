# Аудит docs/notes/plan_tty_t1_1_2026-11-20.md (план T1.1)

Дата: 2026-11-20. Метод: сверка каждого фактического утверждения и адреса
плана с кодом; проверка полноты объёма среза, тестируемости и рисков.
Код не менялся.

**Вердикт.** План портируем и согласован с дизайн-запиской; критических
противоречий нет. Найдено: 2 существенных (P1), 4 средних (P2), 4 мелких
(P3). P1/P2 исправлены в плане (и дизайн-записке) в том же коммите,
помечено; P3 приняты как есть.

## Подтверждённые факты (заявлено в плане — сверено)

1. **Адреса таблицы порта §3 сверены по определениям.** `win_edit_move.c`:
   `exec_move` :136, `wrap_step_horiz` :55, `wrap_move_to_visual` :90,
   `word_move` :22, `exec_block_move` :428, `first_nonspace_cell` :118 —
   актуальны. d2d: `d2d_col_step` :2135, wrap-ветка :2135-2165, фиксапы
   :2152-2160 (влево от первого кластера конт-строки) и :2168-2184 (влево
   от EOL на оконной карте) — актуальны. `brd_doc_col_step` —
   brd_doc.c:1059.
2. **Семантика `brd_doc_col_step`** (brd_doc.c:1059-1076): dir>0 от EOL →
   len; dir<0 — snap к началу кластера; пустая строка → 0. Утверждение
   плана «проверена» подтверждено.
3. **Wrap-API ядра, на которое опирается порт, существует**:
   `brd_wrap_cell_col` (brd_wrap.h:105), `byte_cell` (:99), `row_of_cell`
   (:90), `line_first_row` (:78), `total_rows` (:60), `width` (:58),
   `snap_byte` (:111).
4. **SELECT_ALL / CLEAR_SELECTION** — win_edit_edit.c:1535-1551 / :1560-1562:
   select-all ставит anchor (0,0), стрим (0,0)-(last,len) «включая
   финальный EOL» (VS Code-конвенция), caret через `set_caret`+`finish_caret`;
   CLEAR_SELECTION — только `brd_view_clear_selection`, без переноса
   каретки и без reveal. Соответствует кейсам матрицы `k_misc`.
5. **`BrdSpan` — core-тип** (brd_grid.h:26-33, «view-side, built by the
   renderer»), `brd_grid_col_step` (brd_grid.c:492) доступен core-коду:
   deriv-ветка `col_step_portable` осуществима, как и альтернатива через
   `BrdSpan[]` из карты — план выбрал deriv-ветку, принято.
6. **Константы**: `V_SCROLL_MARGIN_ROWS` 3, `H_SCROLL_MARGIN_CELLS` 4,
   `WRAP_MIN_WIDTH_CELLS` 16 (win_edit_internal.h:25-32) — переносится
   только 3/4/16, seal 1500 остаётся T1.2. Верно.
7. **CMake**: `bred4_add_test` определён вне WIN32-гейта
   (CMakeLists.txt:528) → `test_edit_state` соберётся на mac; модуль в
   `BRED4_CORE_SOURCES` попадает в обе obj-библиотеки; `core_pure`
   подхватит автоматически. Верно.

**Нюанс дерева**: после составления плана Windows-линия (bcb6f54, deriv-
eviction hookup + `win_edit_visible_band`) сдвинула `win_edit_view.c` на
+25 строк после :433. Все ссылки плана на этот файл обновлены на текущие:
`wrap_caret_visual` :408→433, `max_scroll_v/h` :496/:517, `clamp_scroll`
:530, `scroll_to_rows/cells` :579/:590, `col_of_cell` :603,
`goal_of_caret_impl` :624, `goal_of_caret` :659, `goal_sync_layout` :671,
`set_caret` :687, `set_caret_cell` :713, `caret_is_virtual` :758,
`caret_scroll_cell` :769, `ensure_caret_visible_impl` :787,
`caret_changed` :1046, `finish_caret` :1057, `drop_block` :1067.
`bracket_refresh` :20, адаптер :7-17, `edit_cell_of_col` :357 — до точки
сдвига, не изменились. `win_edit_move.c`, d2d, `brd_doc.c` не тронуты.

## Находки

### P1 (исправлено в плане)

1. **Таблица порта §3 была неполна — три помощника не названы, но
   требуются веткам движения**: `col_of_cell` (win_edit_view.c:603 —
   cell→byte c wrap-приоритетом `brd_wrap_cell_col`; вызывается из
   LINE_UP/DOWN/PAGE/SCREEN и `wrap_move_to_visual`/Home/End),
   `edit_cell_of_col` (:357 — потребители goal/reveal/wrap-ветки),
   `wrap_caret_visual` (:433 — потребители wrap-веток LINE/PAGE/SCREEN/
   START/END, `wrap_step_horiz`, reveal). Без них порт неполон.
   → Строки добавлены в таблицу.
2. **brk-кэш отсутствовал в структуре**: план §3 требует «кэш-ключ в
   поля стейта», но поля из win `EditState` (`highlight_brackets`,
   `brk_doc_id/version/lex_gen/row/col` — win_edit_internal.h:172,
   181-184) в структуре из дизайн-записки §2 не были объявлены; init их
   обнуляет (win_edit_ctl.c:45-49). → Поля добавлены в §2 плана и в §2
   дизайн-записки; гейт `highlight_brackets`/`has_focus` зафиксирован
   платформенным.

### P2 (исправлено в плане)

3. **Риск мега-строки §6 был переоценён**: `brd_doc_snap_col` ходит от
   landmark-сида (`brd_deriv_seed`, brd_doc.c:1109-1120), не по всей
   строке, и греет карту (`brd_deriv_note_cell`); flatten line_bytes —
   однократный (scratch-кэш, M6/M9). Заготовка-фиксап (ensure_map у
   конца) не обязательна. → §6 переписан: тест цены остаётся, завернуть
   только при деградации.
4. **Конвенция viewport не была зафиксирована**: reveal-константы
   (`cell >= h + cells - 1`, `cell - cells + 2`) завязаны на win
   `visible_cells` = floor(area/cw)+1 (win_edit_view.c:174-183, включая
   «+1»). Тесты задают viewport вручную — без конвенции кейсы reveal
   неоднозначны. → Зафиксирована в §2; в §4 добавлен кейс 13 (reveal).
5. **init-семантика не была описана** (win_edit_ctl.c:40-50: scrolls 0,
   caret (0,0), `caret_cell = -1`, `caret_voff = 0`, `goal_of_caret`,
   brk-кэш в нули). → Зафиксирована в §2.
6. **CLEAR_SELECTION без finish_caret** (win_edit_edit.c:1560-1562 —
   только clear + InvalidateRect). → Зафиксировано в §4.11; ESCAPE
   остаётся платформенным (find-widget coupling).

### P3 (принято как есть)

7. ESCAPE (win_edit_edit.c:1546-1559) не переносится в core; матричный
   esc-clears покрывается CLEAR_SELECTION (внесено в §4.11).
8. `caret_cell_now` (win_edit_move.c:14), `line_len_of` (:6) — тривиальные
   внутренние хелперы; в таблицу не внесены, на порте не сказываются.
9. `first_nonspace_cell` (:118) — нужен только BLOCK-Home-коллапсу
   (T1.3); в T1.1 dead-ветка. Двойная проверка: plain-navigation ветка
   `drop_block` (win_edit_view.c:1067, однострочник над core-API) в T1.1
   нужна и в плане §0 учтена.
10. Мини-сweep §4.12 не включал word-движение → добавлено WORD_LEFT/RIGHT
    в набор действий (дёшево закрывает комбинаторику слов по формам).

## Проверка согласованности

- Перечисление `BrdEditMove` (16 значений) покрывает все movement-ветки
  `exec_move` (кроме 4 BLOCK-команд → T1.3) + SELECT_ALL/CLEAR_SELECTION;
  `WinEditCmd`-остатки (deletes/undo/clipboard/scroll/toggle/split) —
  T1.2/T1.3/T1.4/платформа, пересечений нет.
- Заявленный объём «не в срезе» согласован с roadmap (T1.2/T1.3/T1.4) и
  дизайн-запиской §4/§5; протечки объёма не найдены.
- Инвентарь тестов §4 покрывает все movement-кейсы матрицы `k_move`
  (сверено с таблицей кейсов) и переносит mac-пробелы (goal-круговые,
  vspace, mega, wrap-affinity); дублирования нет.
