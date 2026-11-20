# Аудит docs/notes/plan_tty_t1_4_2026-11-20.md (план T1.4)

Дата: 2026-11-20. Метод: вёрка адресов и подписей плана с кодом (grep по
определениям и телам). Код не менялся.

**Вердикт.** Противоречий нет; адреса подтверждены. Две поправки
уточняющего характера приняты в реализацию (ниже).

## Подтверждено

1. **win_edit_view.c** — адреса §2: `wrap_on` :187, `wrap_width_cells`
   :194, `wrap_ensure_layout` :206, `wrap_measure_viewport_impl` :245,
   `wrap_sync_layout` :276, `wrap_anchor_clear/reseat/apply`
   :447/:454/:472, `max_scroll_v` :496 (anchor-floor :508-509),
   `max_scroll_h` :517, `scroll_to_rows`/`scroll_to_cells` :579/:590,
   `wrap_note_edit_apply_one` :1211, `wrap_note_edit` :1296. Тела
   sync/anchor/note прочитаны целиком — семантика в плане соответствует.
2. **win_edit_ctl.c**: `win_edit_set_wrap` :169 (тело :169-231: drop
   BLOCK, top-line pinning, ensure_line(top..caret), anchor-пин,
   affinity START, off-ветка visual_to_row → line), `restore_view` :402
   (wrap-ветка: h/v=0 → sync → set_caret → pin caret-строки → measure →
   clamp → reseat), `restore_view_at_cell` :465 (wrap cell→col +
   `brd_deriv_note_cell`, иначе grid), `restore_source_impl` :500
   (`brd_file_source_point`/`source_line_start`), `capture_persist` :546,
   `restore_view_persist` :589, `capture_reload_anchor` :638 (вне среза —
   подтверждено платформенным составом: reload_src override).
3. **win_edit_input.c**: max_cells-шаг :725, wrap-часть scan-тика
   :755-800 (reseat stale → цикл scan_step до бюджета → done → idle →
   anchor apply → clamp → инвалидации), `BRED4WM_DOC_APPLY` :1505-1526
   (wrap_note_edit(note->wrap) ПЕРЕД apply_edit — порядок плана верен).
4. **win_edit_edit.c**: SCROLL_* :1618-1635, `exec_find_error` :1432,
   wrap-сайты: delete_selection :62, edit_txn_note_delete :283,
   edit_txn_finish :290-291 (+ notify с wrap-парой :310), ent_wrap в
   `type_enter` :546/:603/:656 (оба пути — plain и с indent-copy —
   ставят tx.wrap_note = &ent_wrap, ent_wrap = ei от enter, next=NULL),
   line_series_commit :789, backspace :1024, delete_fwd :1056/:1080,
   delete_word :1118/:1127/:1137/:1146, delete_line :1213, undo_redo
   :1368, replace_one :2024 (сайты :2069/:2085), replace_all :2106 (:2157).
5. **core**: `scroll_to_rows/cells` :401/:409, `max_scroll_v` :361,
   `brd_edit_apply_foreign` :2411, `es_undo_redo` :2179 (wrap_ei-блок
   :2219-2251, комментарий «consumed by the platform wrap layer, T1.4»
   :2214-2218), `es_delete_selection` :1234 (rei :1246 → notify :1247),
   `es_txn_note_delete` :1202, `es_txn_finish` :1210 (es_after_edit
   :1214 ДО notify :1231 — wrap вставляется перед es_after_edit),
   `es_type_enter` :1468, `es_line_series_commit` :1713 (win-оракул
   :785-807: wrap_note_edit — первый оператор, до block_set_active/
   apply_edit; комментарий core «wrap realignment — T1.4» :1712),
   `es_backspace` :1907, `es_delete_fwd` :1952, `es_delete_word` :2003,
   `es_delete_line` :2052, `es_indent_lines` :1603,
   `es_convert_indent_lines` :1741, `es_trim_trailing_ws` :1770,
   `edit_cell_of_col` :64, `brd_edit_state_init` :4516 (wrap_layout
   создаётся eagerly — поля wrap-владения дополнить обнулением).
6. **Константы/подписи**: `WRAP_MIN_WIDTH_CELLS 16` (internal.h:31),
   `SCAN_STEP_ROWS 64` (:35), `WRAP_SCAN_CLUSTER_CAP 8192` (:55),
   `SCAN_BUDGET_MS 2.0` (:34), `WRAP_SYNC_WIDTH_CHANGED/CARET_VISIBLE`
   (internal.h:72-73), `brd_diag_next(doc,row,col,dir,&s)` (brd_diag.h:135),
   `brd_doc_source_offsets` (brd_save.h:44), `brd_file_source_point`/
   `brd_file_source_line_start` (brd_file.h:107/:113), `BrdViewPersist`
   (brd_view_persist.h:21-32), `brd_deriv_note_cell` (brd_deriv.h:86).
7. **Примитивы persist уже core** — порт capture/restore действительно
   тонкий; `BrdSaveOpts` из brd_save.h включается в тесты напрямую.

## Поправки (принято)

1. `es_line_series_commit` — wrap-нота до ВСЕЙ кареточной части, включая
   block-ветку (win :789 стоит первым оператором); план формулировал
   «перед notify» — уточнено «первым оператором функции».
2. В `es_txn_finish` win применяет wrap ДО `after_edit`, но ПОСЛЕ
   `edit_txn_note_delete` (del-нота применена при сборке в note_delete,
   :283). Значит del-нота на пути с выделением реалайнится ДВАЖДЫ, если
   finish тоже подаст её — в win finish подаёт `tx.wrap_note ?: ins_note`,
   del-ноту — только через notify-пару. Реализовать 1:1: del-note →
   wrap в note_delete; ins/wrap_note → wrap в finish.

## Примечания (принято)

- `has_focus`-гейт CARET_VISIBLE не портируется (в core нет фокуса) —
  флаг считается всегда; платформа при необходимости игнорирует его.
- `brd_edit_scan_step` — один квант за вызов (win циклит до 2 мс):
  платформа (T3) сама крутит бюджет; контракт возврата true = был шаг.
- Replace-wrap-сайты (:2024-:2157) — не переносить до find-среза T4
  (в core нет replace-движка).
