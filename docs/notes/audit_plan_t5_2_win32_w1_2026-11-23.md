# Аудит docs/notes/plan_t5_2_win32_w1_2026-11-23.md (план W1)

Дата: 2026-11-23. Метод: проверка каждого утверждения плана по коду
(win_edit_edit.c/input.c/view.c/ctl.c, core/brd_edit_state.c,
brd_history.c, тесты). Код не менялся.

**Вердикт.** Карта команд, env-хвост и keep/delete-списки в целом верны,
core-функции — точные порты win. Но в исходном виде план неисполним: один
P1 (несовместимый sel-snap кодек), один /WX-брейкер (`applied_group_ei`)
и ряд недописанных шагов (seal для win-путей, scan_timer_sync, экспорт
`restart_seal_timer`, логирование). Все исправлены в плане тем же
коммитом; P3 приняты как есть/учтены в реализации.

## Подтверждённые факты

1. **Карта §2 реальна.** Все маршрутизируемые `WinEditCmd` имеют
   `BrdEditCmd` в `brd_edit_cmd` (`brd_edit_state.c:3180-3254`);
   `es_type_cp` (`:1905-2026`), `es_type_enter` (`:2045-2175`),
   `es_handle_tab` (`:2713-2727`), `es_indent_lines` (`:2190-2256`),
   `es_backspace/delete_fwd/delete_word/delete_line` (`:2737-2948`),
   `es_undo_redo` (`:3017-3122`), `es_find_escape/error` (`:3126-3176`) —
   построчные порты win-функций. Отличия: bool-возврат, нет `win_log`,
   `col_step_portable` вместо renderer `col_step`, нет `note_caret_cell`.
2. **BLOCK живёт в core.** `brd_edit_cmd` разбирает axis/rect для
   DELETE_BACK/FWD (`:3187-3198`), `es_type_cp` (`:1912-1920`),
   `es_handle_tab` (`:2717-2718`); block-движок — порт win
   (`es_block_delete/replace` `:4305-4335`). Убирать win-ветки из
   `edit_exec` (`win_edit_edit.c:1496-1519`) корректно.
3. **Точки входа.** `type_cp`/`type_enter`/`handle_tab` зовутся только
   из `win_edit_input.c:932,941,961,966`, `win_edit_ctl.c:976-980` и
   внутри `win_edit_edit.c` (`handle_tab→type_cp:972`); тесты — через
   `win_edit_debug_tab`, `WM_CHAR`, `win_edit_debug_char`.
4. **Хранимое до W4/W6 действительно нужно.** `EditTxn`/`edit_txn_*` —
   только `win_edit_clipboard.c:892-910,1005-1010,1108-1110`;
   `win_edit_delete_selection` (clipboard:547), `after_edit`
   (clipboard:548,1264; replace:2070/2086/2160), `range_ei*`
   (clipboard:1211-1213; replace:2067/2087), `caret_cluster_strict`
   (clipboard:1132), `note_caret_cell` (clipboard:900,1123). Удалить
   EditTxn в W1 = экспортировать приватный `EsTxn` либо тащить W4 в W1.
5. **Env-хвост.** Win `finish_caret` = clamp + `update_scrollbar` +
   `caret_changed` (blink, seal timer, ensure, Invalidate,
   `BRED4WM_CARET`) — `win_edit_view.c:1038-1060`; core
   `brd_edit_finish_caret` = clamp + ensure + `seal_arm` + `on_caret`
   (`brd_edit_state.c:677-696`). Предложенный хук воспроизводит
   недостающее; порядок безопасен: seal arm до хука, `ES_UNDO_SEAL_US` =
   1500 мс = `UNDO_SEAL_MS`.
6. **Viewport.** `visible_cells` = floor+1 (`win_edit_view.c:174-183`),
   `wrap_width_cells` = floor (`:194-204`); core reveal/clamp берут
   `vp->cells` (`brd_edit_state.c:491-535,581-602`). Entry-точки W1
   ширину layout не пересобирают (`es_wrap_ensure_layout` достижим
   только из set_wrap/restore/swap_doc: `:736,5747,5784,6060`).
7. **Числа и тесты.** `win_edit_edit.c` — 2172 строки; в
   `test_edit_win32` 330 UTEST; matrix — 157 кейсов + 56 биндингов +
   12 sweep-акций. Все названные кейсы существуют.

## Находки

### P1 (исправлено в плане)

1. **Sel-snap кодеки несовместимы.** Core: `data[0]` — bit0 has_sel,
   bit1 is_block; `data[1]` — affinity; 11 LE int32 с offset 4
   (`brd_edit_state.c:1384-1421,1432-1482`). Win: `memcpy(WinSelSnap)` —
   has_sel в [0], is_block в [1], affinity в [48]
   (`win_edit_view.c:1094-1120`). История хранит байты как есть
   (`brd_history.c:45,62-63,235-237`). После перевода undo на core
   BLOCK-снапшоты от clipboard/block/replace (`win_edit_clipboard.c:1057,
   1108-1110,1241`; `win_edit_block.c:366,485-494`;
   `win_edit_edit.c:2046-2048`) декодируются как STREAM —
   `BlockCutCopiesDeletesAndRestoresBlockOnUndo` (test_edit_win32:
   1419-1425), `BlockPasteRowsByRows`, `BlockPasteNeqMDuplicates`,
   monkey_block `undo_all` падают. → В W1 `snap_encode` переписывается
   на core-layout; `snap_decode`/`restore_sel_state`/`win_sel_snap_has_sel`
   удаляются вместе с win-undo.

### P2 (исправлено в плане)

2. **`applied_group_ei` станет мёртвым** (`win_edit_edit.c:224`, вызовы
   только `:1211,1340,1360`) — `/W4 /WX` (`CMakeLists.txt:52,459`) уронит
   сборку. Удаляется.
3. **§4/§5 противоречили друг другу** про `EditTxn` — в §4 добавлено
   явное исключение (остаётся для clipboard до W4).
4. **§6 неверен про replace.** `kill_seal` звался только из
   TOGGLE_OVERWRITE (`win_edit_edit.c:1569-1570`); replace напрямую
   `brd_doc_undo_seal` не зовёт (seal — в history-слоях:
   `brd_history.c:75-83`, `brd_doc_replace_spans` 436-441,
   `brd_doc_replace_matches` 331-336). §6 переписан: таймер делает
   `brd_edit_tick` + прямой `brd_doc_undo_seal`, `kill_seal` удаляется.
5. **`restart_seal_timer` — static** (`win_edit_view.c:1038`) — нужен
   экспорт в internal.h; взводить только при `core.seal_armed`
   (TOGGLE_OVERWRITE гасит флаг намеренно).
6. **Seal win-путей.** `finish_caret`/`caret_changed` не arm'ят
   core-seal (`win_edit_view.c:1044-1060`), а tick без флага — no-op
   (`brd_edit_state.c:3305-3310`). Поэтому в таймере остаётся прямой
   `brd_doc_undo_seal` (для core-путей идемпотентен).
7. **`scan_timer_sync` выпадает.** Win `wrap_note_edit` его звал
   (`win_edit_view.c:1315`), core `es_wrap_note_edit` — нет
   (`brd_edit_state.c:1600-1619`); без него TIMER_SCAN взводится только
   ближайшим WM_PAINT. Добавлен в `on_caret`.
8. **Один viewport-helper — ловушка.** `win_edit_viewport` с
   `cells=visible_cells` годится для reveal/clamp, но core
   `es_wrap_width` берёт `vp->cells` напрямую (`brd_edit_state.c:99-106`)
   при требуемом floor. В плане зафиксировано: W1 layout не трогает;
   layout-helper (`visible_cells-1`) — W3.
9. **Счётчик notify есть только в `test_edit_win32`**, matrix note лишь
   пересылает (`tests/test_edit_matrix_win32.c:366-373`). Оракул-список
   исправлен на `OomKeystroke*`, `SplitSiblingPartial*`.
10. **Неполный оракул.** В matrix нет BLOCK-кейсов; добавлены
    `test_monkey_win32`/`test_monkey_split_win32`, block/axis-серии,
    `DebugSeamsMatchMessageInput`, E4/E5/VSpace, `CtrlYWithWrap*`,
    block cut/paste-undo (прямо проверяют P1).

### P3 (принято/учтено)

11. Block-пути после W1 реально зовут только copy/delete/paste_rows
    (clipboard); `win_block_tab/replace/is_axis/axis-insert/enter`
    становятся мёртвыми до W4 — учтено в §5.
12. Мёртвые объявления в `win_edit_internal.h` (179-181, 237-239,
    254-255, 262-268, 272) вычищаются; `caret_line_len`,
    `restore_sel_state`, `win_sel_snap_has_sel`, `kill_seal` — dead.
13. Внутренние `prof:`/ERROR-логи уходят с машиной; политика W1 в §8:
    ERROR на false мутирующих и на неудачный undo/redo, DEBUG на пустой
    undo/redo.
14. TOGGLE_OVERWRITE через core добавит `update_scrollbar`/
    `BRED4WM_CARET` (win делал только blink+invalidate) — безопасно,
    статус OVR обновится.
15. Toast'ы NEXT/PREV — только при живом doc (old-код проверял).
16. `col_step_portable` — единственная алгоритмическая замена
    (renderer `col_step` → core fallback), зафиксировано.
17. `brd_edit_tick`+KillTimer при `now < deadline` потерял бы seal;
    снято прямым seal'ом в таймере (см. P2-6).
