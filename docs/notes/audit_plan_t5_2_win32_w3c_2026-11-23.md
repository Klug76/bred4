# Аудит docs/notes/plan_t5_2_win32_w3c_2026-11-23.md — 23.11.2026

Метод: сверка плана с `win_edit_view.c`/`ctl`/`input`/`edit`/`block`/
`clipboard` и core `brd_edit_state.c` на `main` после W3b (`2bf719e`).
Код не менялся.

**Вердикт.** W3c исполним как записан. Один P1 (порядок/семантика
focus-refresh: win-вызовы после `brd_edit_set_focus` избыточны, но
удалять их можно только при реальном переходе фокуса — guard'ы это
дают) и один P1 про `finish_caret` (env-хвост заменяет win-tail; seal/
scan-нюансы проверены). P2/P3 учтены; новых core-пробелов, кроме двух
тонких обёрток, нет.

## Подтверждённые факты

1. **Паритет caret-примитивов.** `brd_edit_set_caret` (`core:416-436`)
   ≡ win `set_caret` (`view:456-476`, включая `brd_doc_join_col`);
   `brd_edit_set_caret_cell` (`core:444-487`) ≡ win (`view:482-525`,
   cell-bounded, `caret_voff`, `col_of_cell` — оба wrap-aware);
   `brd_edit_drop_block` (`core:2527` → `drop_block:699-706`) ≡ win
   (`view:785-792`).
2. **`finish_caret`.** Core (`core:690-695`) = clamp + статический
   `caret_changed` (`:682-688`) = ensure + `seal_arm` +
   `env.on_caret`; env W1 — blink, seal-таймер при `seal_armed`,
   update_scrollbar, scan_timer_sync, Invalidate, `BRED4WM_CARET`.
   Старый win finish = clamp + update_scrollbar + restart_blink +
   restart_seal_timer + ensure + Invalidate + CARET. Core finish всегда
   arm'ит seal → env перезапускает таймер; `TIMER_UNDO_SEAL` уже =
   `brd_edit_tick` + `brd_doc_undo_seal`. Лишний `scan_timer_sync` —
   безопасное добавление W1.
3. **Один env-tail.** Core-команды идут через `edit_core_cmd` →
   `brd_edit_cmd` (env внутри); `after_edit`/`finish_caret` — только
   платформенные EditTxn/find/block/click пути (`edit.c:130-136`,
   block/input/ctl), двойного reveal нет.
4. **Focus.** `brd_edit_set_focus` (`core:929-934`) сам зовёт
   `bracket_refresh`; `edit_gain_focus`/`edit_lose_focus`
   (`input:872-897`) защищены `if (st->core.focused) return;`, т.е.
   win-вызов `bracket_refresh` после сеттера — повторный no-op
   (кэш-ключи совпадают). Удаление безопасно.
5. **Highlight-сеттер.** `brd_edit_set_highlight_brackets`
   (`core:936-942`) на enable ставит `brk_row=-1` (кэш-ключ не совпадёт
   с каретной строкой) и refresh'ит, на disable refresh чистит пару.
   Ручной сброс `brk_doc_id/version` + повторный win-refresh в
   `ctl:237-238` избыточны.
6. **Lex-gen.** `brd_lex_attach` инкрементирует `doc->lex_gen`
   (`brd_lex.c:33,117,180`), `brd_lex_gen` его читает (`:196-198`) —
   core-refresh после `win_edit_lex_refresh` пересоберёт пару
   (`BracketRefreshAfterLexChange` — оракул).
7. **`caret_is_virtual`** — в win не вызывается нигде, кроме своего
   определения (`view:527-533`) и декларации `internal.h:227`; мёртвая.
8. **Vspace.** `brd_edit_set_vspace` (`core:916-927`) = сеттер +
   возврат cell→byte (не BLOCK) + clamp + reveal (focused); win
   (`ctl:166-180`) — то же плюс update_scrollbar/Invalidate/лог.
   Preview-гейт и early-return остаются платформенными (лог молчит).
9. **Bracket-код в view.c** использует `brd_lex_*`/`BrdBracket*`
   только внутри `bracket_refresh`/адаптера — после удаления include'ы
   `brd_bracket.h`/`brd_lex.h` не нужны.
10. **Тесты** внутренние win-хелперы не зовут; `debug_goal` читает
    `core.goal_cell`, `debug_focus` — core-сеттер. `block_set_active`,
    drag-прямые записи `caret_*`, `caret_cluster_strict`, `note_*`,
    `match_*` остаются до W4/W5 по плану.

## Находки

### P1 (учтено)

1. **Focus-refresh.** План убирает win-вызовы после
   `brd_edit_set_focus`; это корректно только при реальном переходе
   (guard'ы есть). Если guard'ы когда-нибудь снимут, refresh пропадёт —
   зафиксировано в плане (§4, §7).
2. **`finish_caret` — единственный env-tail.** Замена win-тела на
   `brd_edit_finish_caret` меняет три вещи: seal-таймер теперь только
   при `seal_armed` (finish arm'ит всегда), добавляется
   `scan_timer_sync`, порядок update/ensure меняется (update после
   ensure). Все три эквивалентны по наблюдаемому результату; doc-less
   finish по-прежнему нотифицирует CARET (старый win тоже).

### P2 (учтено)

3. **Prof goal.** `goal_ms/goal_n` замолкают (update_goal теперь в core);
   тестов/логов, считающих их, нет — W3a-прецедент.
4. **Bracket-refresh на пустом doc.** Core ставит `brk_row=-1` при
   потере фокуса даже без doc; win выходил раньше. Не наблюдаемо:
   `swap_doc` сбрасывает `brk_doc_id`, тесты с doc.
5. **Triple-click.** Выделение ставится без движения каретки;
   `finish_caret` ревилит текущую каретку (как старый `caret_changed`)
   и добавляет clamp — безопасно.
6. **Viewport в finish/set_vspace** строится через геометрию; все
   call-site'ы — после `WM_CREATE` (renderer есть), как и
   `win_edit_set_doc`.
7. **`win_edit_set_tab_size`** оставляет win `col_of_cell` для BLOCK
   (core-версия идентична, но публичной нет) — правка только в
   non-block ветке.

### P3 (учтено)

8. Счётчики: `test_edit_state` 157 → 158, `test_edit_win32` 332 без
   изменений; ctest 53.
9. `debug_set_selection` оставляет `set_caret` + `goal_sync` (второй
   вызов избыточен, но сохраняет прежний порядок debug-шва).
10. Оракул назван реальными именами; strict perf и Release — по
    правилам.
