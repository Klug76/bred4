# Аудит плана core-P2 — 2026-12-13

Независимый проход по `docs/notes/plan_core_p2_2026-12-13.md` против кода (read-only). Вердикт:
**approve-with-changes** — все девять дефектов реальны, кроме указанного в плане места CP6; механизм
CP8 в первой редакции плана не достигал дефекта, CP1 не учитывал существующий UAF `line_deltas`,
часть тестов была вакуумной. Поправки внесены в план; ниже — что подтверждено и что исправлено.

## Подтверждено

- **Контракт EI.** `series`/`block_runs` — сырые указатели в payload истории в перемещаемом пуле
  (`brd_doc_series.c:391-392,524-525`; `brd_doc_block.c:586-592`; `brd_doc_undo.c:296-305,321-323,
  347-349`), валидны только в синхронном notify (`brd_doc.h:137-147`).
- **Пять отложенных цепочек CP1 реальны:** `es_paste_column` (`brd_edit_clip.c:296,340-346,
  388-395`); `es_block_axis_delete` (`brd_edit_block.c:751-769`); `es_block_axis_enter`
  (`:858-874`); `es_block_paste_rows` dup (`:1402-1460`); `es_undo_redo` (`brd_edit_core.c:
  1630-1648,1678-1687`). Размеры pin верны: series `count*20`, runs `count*16`, deltas
  `delta_rows+1`; accessor'ы побайтные (`brd_view.h:108-127`).
- **CP2:** cluster-ветки у Backspace нет (`brd_edit_core.c:1386-1408`), Delete удаляет кластер
  целиком (`:1436-1447`); `es_caret_cluster_strict` исключает левый край (`:467-480`).
- **CP3:** `brd_edit_text` не строгий (`:1914-1924`), путь достижим из tty (`tty_decode.c:673-688`).
- **CP4:** delete+insert с потерей TAB и возвратом успеха подтверждены (`:486-529,599-602`);
  частичный контракт Enter-inside-TAB (`:736-745`).
- **CP5:** dup-путь с `force_full` и padding подтверждён (`brd_edit_clip.c:463`;
  `brd_edit_block.c:1395-1459`); mac отклоняет пустой клип только для no-selection/оси
  (`EditState+Clipboard.swift:130-142`); `EmptyClipOverBlockClearsRect` остаётся валидным
  (`tests/test_edit_state.c:2103-2116`).
- **CP6:** реальный дефект — `es_paste_column` (UINT32_MAX → `(int)-1` → кламп 0,
  `brd_edit_clip.c:346,388`; `brd_doc.c:1550-1553`). Остальные вызывающие `col_of_cell`
  обрабатывают sentinel (`brd_edit_wrap.c:128-133`, `brd_edit_persist.c:106-119`,
  `win_edit_view.c:304-310`, `EditState.swift:368-376`).
- **CP7:** флаг считается после reset (`brd_edit_wrap.c:301-331`); порядок «resize → sync →
  reveal» подтверждён (`win_edit_input.c:1005-1023`, `tty_app.c:261-291`).
- **CP8:** `memchr` только при `dc % tab_size != 0` (`brd_wrap.c:380-383`), точки монотонны
  (`:444-476`); квадратичный сценарий — resync-walk split/merge (`:1134-1147,1227-1235`).
- **CP9:** линейный поиск и wrap-around (`brd_wrap.c:1598-1612`); все писатели `WRAP_EST` —
  `line_invalidate` (`:833`), `wrap_insert_line` (`:1001`), `reset` (`:655`), `set_width` (`:722`),
  `set_tab_size`→reset (`:734`); per-line `scan_row--` (`:1047`) может увести ниже `at`.
- **mac `noteEdit`:** между созданием EI и notify вызываются только `brd_edit_set_caret`,
  `brd_view_apply_edit[_point]`, `brd_edit_wrap_note` — heap-структуры, документ/пул не мутируются
  (`EditState+History.swift:40-65`; `EditState+Editing.swift:280-341`). Код mac не меняется.
- **CSV-находка — by design:** многострочные quoted-поля зафиксированы как ограничение
  (`handoff_lex_csv_brackets_2026-11-12.md:95-96`), не P2-дефект.

## Поправки (внесены в план)

1. **Пропущенный UAF CP1.** `es_block_indent_zone` освобождает `deltas` (`brd_edit_block.c:1075`)
   до `es_notify_doc_changed` (`:1097`), а `ei.line_deltas` на них указывает; sibling читает в
   `brd_view.c:318-324`. Воспроизводится Block Tab по отступным строкам в split view; детерминирован
   под ASan. Исправление: `free(deltas)` после notify/finish + sibling-тест.
2. **Политика OOM pin.** Пин «по шагу» мог упасть посреди цепочки после мутаций. Принят
   `BrdEiArena`: одна арена на операцию, размер известен до правок, OOM — до первой мутации и
   return false. Для `EsNoteChain` fallback на последний шаг безопасен: EI последнего успешного
   `apply_op` создаётся после последней мутации, неудачный apply не мутирует
   (`brd_doc_undo.c:443-446,462-466`).
3. **Dup-ветка CP1:** `brd_doc_insert_block` возвращает single EI (`brd_doc.c:2577-2579`), пинятся
   только split-series и `be.ei`.
4. **CP2, порядок проверки.** Early-return `row == 0 && col == 0` (`brd_edit_core.c:1397`) стоит
   до `col == 0`; cluster-проверку ставить до него, иначе TAB в начале строки 0 — no-op. Тот же
   дефект у Ctrl+Backspace (`es_delete_word`, `:1474-1521`) — cluster-guard добавлен и туда.
5. **CP3, правило замены.** Один FFFD на байт для malformed/truncated: `C0 80` → два FFFD,
   truncated `E2 82` → два FFFD; суррогатная последовательность потребляется целиком → один FFFD.
   Декодер не дублируется: `external_next` (`brd_sesc.c:171-204`) выносится в
   `brd_sesc_utf8_next`, им пользуются и sanitize, и `brd_edit_text`.
6. **CP4, атомарность.** `brd_doc_replace_spans` действительно атомарен
   (`brd_doc_series.c:145-235`), но caret-after пишется отображением до-редакционной позиции
   (`:526-533`) и не умеет встать в середину replacement без нового API. Оставлен bool-фикс по
   контракту Enter; тест — детерминированный через `brd_doc_debug_set_budget`, а не цикл
   `flo_debug_fail_at` (retry `doc_gap_reserve`/history может съесть одноразовый отказ).
7. **CP5:** условие оси — `es_block_is_axis` (`blk_c0 == blk_c1 && blk_r0 < blk_r1`,
   `brd_edit_block.c:519-524`), не только `blk_c0 == blk_c1`; в `es_block_paste_rows` передаётся
   локальный `force_full = plain && n > 0`, сам `plain` не мутируется (он же управляет
   `column = false`).
8. **CP6:** `brd_edit_block.c:1431` — не дефект: `insert_range_prepare` отвергает `col > line_len`
   (`brd_doc.c:2287`), dup-путь падает корректно. Тест через `brd_alloc_fail_at` недостижим:
   `es_split_tab_at` съедает одноразовый отказ, а `brd_grid_col_of_cell` повторяет сборку карты в
   том же вызове. Введён шов `brd_grid_debug_fail_col_of_cell(bool)`; перевод `brd_deriv` на
   `brd_calloc` не нужен.
9. **CP7:** guard должен включать `brd_wrap_line_count(w) == doc->line_count` (иначе старый layout
   от сдвинутого документа); тестовая каретка — cell 25 (visual 11 при width 24), не cell 0.
10. **CP8:** сценарий «вставка в начало» не вызывает `memchr`: binary search не находит old-точку.
    Тест переписан на `brd_wrap_line_split` со split, кратным width и не кратным tab_size, и TAB в
    конце хвоста. Счётчик и тест добавляются до фикса.
11. **CP9:** формулы уточнены: `invalidate` опускает `scan_row` до early-return; `wrap_insert_line`
    — после вставки; `lines_removed` — один раз по фактическому count; split/merge покрыты
    косвенно. Это же чинит отрицательный `scan_row`.
12. **Гейты:** базовая линия 75/75 и 64/64 вырастет; в плане — «75 + новые». Добавлены
    `git pull --rebase` перед push и Windows `test.bat fast`/`gate.bat` после core-пакета.
13. **CSV:** ограничение продублировать в `docs/ARCHITECTURE.md` (§CSV), чтобы было durable.

## Тесты

- **Оставить/уточнить:** `BackspaceInsideTabDeletesTab` (+ row 0, wide glyph, left edge,
  Ctrl+Backspace), `TypeInvalidUtf8ReplacesWithFffd` с точными FFFD-счётчиками,
  `TabSplitInsertFailureReportsFalse` через бюджет, оба CP5-теста, `WrapSync...` с cell 25,
  `SplitResyncProbesTabsOnce`, `IdleScanStepProbesNothing`, `InvalidateBehindCursorProbesLocally`,
  `RemovalBelowCursorKeepsScanRow`, sibling-тест Block Tab (ASan).
- **Убраны как вакуумные/недостижимые:** undo replace-all (нет edit-state команды; series-шаг
  undo идёт последним и не протухает), `ColumnPasteMapOom` через `brd_alloc_fail_at`,
  edit-at-start для CP8.
- **Добавлено:** цепочки >64 шагов не строить (`brd_edit_info_valid`, `brd_view.c:122-123`),
  непустой plain-dup, пустой plain по не-оси с `plain=false` без изменений.

## Риски

- Арена `2*m*20` на dup-paste больших прямоугольников — заметная аллокация; OOM до мутаций.
- CP3 меняет tty-ввод битых байт; проверить tty/mac IME-тесты.
- CP5 меняет dirty/undo пустого plain-клипа; обновить комментарий mac `emptyPasteNoop`.
- CP9-инвариант поддерживается кодом, не типами; регрессионные тесты обязательны.
- Новые stats-поля накопительные process-global — только дельты.
