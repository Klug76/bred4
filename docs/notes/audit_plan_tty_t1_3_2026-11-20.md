# Аудит docs/notes/plan_tty_t1_3_2026-11-20.md (план T1.3)

Дата: 2026-11-20. Метод: вёрка адресов плана с кодом (grep по
определениям). Код не менялся.

**Вердикт.** Противоречий нет; адреса подтверждены, поправок не требуется.

## Подтверждено

1. **win_edit_block.c** — все адреса таблицы §2 вёркнуты:
   `row_cells` :115, `row_clusters_open` :122, `row_in_range` :143,
   `row_leading_ws_until` :170, `block_rows_in_indent_zone` :195,
   `axis_row_insert_span` (decl :205, def :422), `paste_cells_from`
   (decl :208, def :1161), `block_row_span` :215, `block_build_spans`
   :320, `span_set_apply` :338, `block_apply` :378, `block_col_of_cell`
   :404, `block_finish` :471, `block_commit` :485, `win_block_is_axis`
   :496, `axis_commit` :504, `axis_map_point` :522, `axis_collapse`
   :531, `axis_delete_row_span` :547, `win_block_axis_insert` :598,
   `axis_backspace_join` :617, `win_block_axis_backspace` :657,
   `win_block_axis_delete` :678, `axis_split_tab_at` :760,
   `win_block_axis_enter` :807, `win_block_collapse_to_cell` :861,
   `win_block_copy_text` :877, `win_block_delete` :943,
   `win_block_replace` :957, `block_indent_zone` :974,
   `block_outdent_left` :1040, `win_block_tab` :1101,
   `win_block_paste_rows` :1226.
2. **win_edit_clipboard.c**: `win_edit_cmd_copy` :529,
   `win_edit_cmd_paste` :1019, `win_edit_cmd_paste_ex` :1024 —
   совпадают с планом; внутренние адреса (:8/:430/:607/:705/:729/:773/
   :820/:850/:884) — по данным разведки.
3. Дубль `paste_cells_from`/`clip_cells_from` подтверждён (block.c:1161
   ≡ clipboard.c:773) — в core одна функция.

## Примечания (принято)

- `axis_row_insert_span` объявлена дважды (:205 decl, :422 def) — в
  core одна статическая функция, порядок определений учитывается.
- `blockPage` (mac-only) — вне среза, при mac-миграции T5.
- Договорённость дивергенций: copy-EOL — `clip_eol` в структуре
  (default CRLF; init выставляет явно, BRD_EOL_NONE в enum может быть 0);
  Home оси — win-оракул (непробельный затем 0).
