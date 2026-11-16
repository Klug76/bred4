## 2026-11-17 — Аудит E1–E4: остатки (п.6 и п.8)

**Sibling intra-клетка (п.6).** `brd_view_apply_edit` сохраняет `caret_cell`, если ни один EI цепочки не меняет содержимое строки каретки: добавлен `edit_touches_row` (series/line_prefix/split/merge/range), при `cell_first && !virtual && !row_touched` клетка возвращается после маппинга; виртуальная ветка теперь считает `cells` через bounded API. Правка той же строки по-прежнему снимает клетку — для полного сохранения нужен пересчёт смещения внутри кластера (отдельное поле), это осознанно оставлено. Тест `Edit.E4SiblingKeepsIntraCellOnOtherRow` (чужая правка другой строки сохраняет cell 2 в табе; правка той же строки сбрасывает).

**Render vspace/overwrite (п.8).** `render.vspace_caret_shape`: virtual cell 4 на "ab" — insert-бар и overwrite-блок в клетке 4. `render.vspace_intra_tab_caret_shape`: клетка 3 внутри таба — блок одной клетки, клетка 0 — блок на весь таб (4 клетки).

**Collect диалога (п.8).** Индентационная ветка `settings_collect_into` вынесена в `collect_indent_controls`; под `WIN_LOG_TEST` добавлен шов `win_dlg_settings_test_collect_indent`. `win_dlg_settings.c` подключён к `test_prefs_win32` (+ `res` в include). Тест `PrefsFixture.DialogIndentControlsCollect` создаёт реальные COMBOBOX/BUTTON с ID из `dlg_ids.h`, проверяет не-дефолтный выбор (8/spaces/off) и очистку при выборе дефолта (4/auto/on).

**Perf смены tab size (п.8).** `win_edit_set_tab_size` больше не зовёт `brd_grid_line_cells` для cell-first каретки (bounded + fallback `set_caret`); `goal_of_caret` вызывается только если bounded cells известны (иначе прежний goal). Тест `Edit.MegaTabSizeChangeCost`: 2,35 МБ строка, 0,2 мс, 0 `line_cells` clusters.

**Верификация.** `build.bat Debug`; `test.bat fast` 50/50 (~18,2 с); `gate.bat` 51/51 + perf 3/3 (Mega-группа 5/5, enter 1,1 мс, tab-size 0,2 мс); stress 12,9 с. Доки: PLAN и plan_vspace_tabs (п.6 — частично, п.8 закрыт).

## 2026-11-17 — Overwrite-каретка внутри CJK/emoji

**Причина.** `caret_geom` в vspace+overwrite растягивал блок на весь кластер для любого multi-cell кластера, кроме intra-tab. Поэтому при стрелках по клеткам внутри CJK/emoji `caret_cell` менялся, а блок стоял на месте до выхода из кластера — визуально «каретка не движется, потом уезжает».

**Фикс.** Блок покрывает весь кластер только на его границе (`caret_cell == cl.first_cell`); внутри multi-cell кластера (таб/CJK/emoji) — одна клетка каретки, как уже было для intra-tab. Семантика overwrite (замена кластера) не менялась, но позиция теперь видна. Тест `render.vspace_intra_wide_overwrite_caret`: клетка 1 в «字» — блок 1 клетка, клетка 0 — весь глиф (2 клетки), клетка 2 (граница) — весь следующий глиф.

**Верификация.** `build.bat Debug`; `test.bat fast` 50/50 (~18,0 с); `gate.bat` 51/51 + perf 3/3. ARCHITECTURE §10 (форма каретки) обновлён: блок шириной кластера — на границе, внутри multi-cell кластера — одна клетка.

## 2026-11-17 — Backlog: overwrite-каретка CJK/emoji; handoff E6

**Backlog.** В PLAN.md добавлен пункт по overwrite-каретке в CJK/emoji: текущее поведение (блок на одну клетку внутри wide-кластера, весь кластер — на границе) оставлено; альтернатива «блок на весь кластер + внутренний бар на точной клетке» записана для решения автора (пока не менять).

**Handoff E6.** `docs/notes/handoff_e6_2026-11-17.md`: состояние после E5 и аудита E1–E4 (что закрыто, инварианты cell-first/vspace, bounded-пути, wrap `EditTxn.wrap_note`, sibling intra-ограничение, overwrite-рендер); точки в дереве BLOCK (`brd_view_set_block`, `exec_block_move`, `block_set_active`/`drop_block`, clipboard, renderer); список решений, которые нужно зафиксировать до кода E6 (геометрия в клетках/байтах, навигация, block paste с табами/wide, undo, sibling, мышь, wrap); тест-план и открытые хвосты (paste-конверсия, wildcard override, ручная приёмка/Release). Ссылки добавлены в PLAN.md и plan_vspace_tabs.
