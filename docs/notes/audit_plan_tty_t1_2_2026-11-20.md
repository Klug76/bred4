# Аудит docs/notes/plan_tty_t1_2_2026-11-20.md (план T1.2)

Дата: 2026-11-20. Метод: вёрка каждого адреса и сигнатуры плана с кодом
(по определениям, grep). Код не менялся.

**Вердикт.** Противоречий нет. 1 средняя находка (исправлена в
дизайн-записке до кода), 2 мелких примечания приняты.

## Подтверждено

1. **Адреса таблицы порта §2** — все вёркнуты по определениям:
   `delete_selection_ops` :20, `delete_selection` :47,
   `notify_doc_note` :136, `applied_group_ei` :224, `edit_txn_begin`
   :241, `caret_cluster_strict` :317, `replace_tab_edit` :335,
   `type_cp` :380, `enter_indent_copy` :532, `type_enter` :546,
   `stream_selected_rows` :687, `indent_lines` :696,
   `line_series_commit` :785, `convert_indent_lines` :812,
   `trim_trailing_ws` :841, `handle_tab` :952, `backspace` :977,
   `delete_fwd` :1029, `delete_word` :1087, `delete_line` :1154,
   `acc_step_note` :1223, `undo_redo` :1285, `edit_exec` :1459.
2. **Сигнатуры core** (brd_doc.h): `brd_doc_backspace(+new_row/col)`,
   `brd_doc_delete_fwd` без выходной позиции (каретка не двигается),
   `brd_doc_delete_range(r0,c0,r1,c1,ei)`,
   `brd_doc_indent_range(+int8_t *deltas)`, `brd_doc_enter(+new)`,
   `brd_doc_undo/redo(…out_more, BrdGroupRange*, BrdOpSelSnap*)`,
   `brd_doc_begin_group_range(+is_insert)`, `brd_doc_group_post_sel`,
   `BRD_SEL_SNAP_BYTES` 52 (brd_history.h:75).
3. `BrdGroupRange {has_range,row0,col0,row1,col1,is_insert}`
   (brd_doc.h:459-463) — поля плана верны.

## Находки

### P2 (исправлено)

1. **Дизайн-записка §4 требовала «52-байтный кодек байт-в-байт совместим
   с win-структурой» — недостижимо**: win кодирует `memcpy`-ем своего
   `WinSelSnap` (is_block в байте 1, affinity в байте 48), mac — явным
   little-endian с другим расположением (is_block — бит 1 байта 0,
   affinity — байт 1);layouts независимы и уже сейчас различаются.
   → Дизайн-записка поправлена: core определяет свой явный LE-кодек
   (мак-стиль, поля плана §1/§2), win/mac пере-кодируют в T5.

### P3 (принято)

2. `handle_tab` в плане указан как путь «text/CMD_OUTDENT» — корректно:
   Tab приходит строкой через `brd_edit_text` (\t), Shift+Tab — командой
   `CMD_OUTDENT`; отдельного `brd_edit_tab` не нужно.
3. `kill_seal` — единственный вызов TOGGLE_OVERWRITE (win_edit_edit.c
   :1567-1573) подтверждён агентом; WM_DESTROY-kill — платформенная
   обвязка, в core не переносится.
