# Аудит docs/notes/plan_t5_2_win32_w3_2026-11-23.md (план W3)

Дата: 2026-11-23. Метод: сверка плана с win_edit_view.c / input.c / ctl.c
и core brd_edit_state.c. Код не менялся.

**Вердикт по под-срезам.** W3a — исполним как написан (P2.1 учтён);
W3b — в исходном виде неисполним (три P1, исправлены в плане);
W3c — исполним (P2.2 учтён). Core-математика — построчный порт win,
две новые публичные обёртки (`brd_edit_goal_sync`,
`brd_edit_refresh_brackets`) безопасны.

## Подтверждённые факты

1. **W3a паритет.** `max_scroll_v/h` (`view.c:501-533`) ≡ core
   `:491-523`; `clamp_scroll` (`:535-543`) ≡ `:525-535` (+ win
   `!renderer`); `scroll_to_rows/cells` (`:584-602`) ≡ `:537-555,
   631-643`; `ensure_caret_visible` (`:776-798`) ≡ `:581-602`; 
   `caret_in_viewport` (`:803-816`) ≡ `:661-675`. Core намеренно не
   зовёт `scroll_changed` — хвост платформенный.
2. **W3b паритет.** `wrap_sync_layout` (`:281-356`) ↔
   `brd_edit_wrap_sync` (`:790-865`) с теми же флагами
   (`WRAP_SYNC_*` идентичны) и focus-гейтом CARET_VISIBLE.
   `win_edit_set_wrap` (`ctl:141-203`) ↔ `brd_edit_set_wrap`
   (`:728-783`), кроме preview-гейта/`drag_block` и платформенного
   хвоста.
3. **Ширина.** `visible_cells` = floor+1 (`view.c:174-183`),
   `wrap_width_cells` = floor, min 16 (`:201-211`), core
   `es_wrap_width` берёт `vp->cells` (`:99-106`). Layout-vp для W3b —
   `{visible_rows, visible_cells-1}` (как в W0 `set_doc`, `ctl:29`).
4. **Scan.** `scan_pending` (`input:458`) ≡ `brd_edit_wrap_scan_pending`
   (`:905-908`); прямые читатели `wrap_scan_idle` — `input:458,753`,
   писатели — `:774,796`; остальные — внутри удаляемых view-функций.
   НО `brd_edit_scan_step` делает и max-cells шаг (`:875-882`), и wrap
   (`:883-902`), по одному шагу за вызов.
5. **W3c паритет.** `set_caret` (`view.c:676-696`) ≡
   `brd_edit_set_caret` (`:417-437`); `set_caret_cell` (`:702-745`) ≡
   `:444-487`; `finish_caret` (`:1046-1051`) ≡ `:683-696` (+seal/env);
   `drop_block` (`:1056-1063`) ≡ `:699-706`; `goal_of_caret` (`:629-662`)
   ≡ core static `:366-404`; `bracket_refresh` (`:20-61`) ≡ core
   `:315-360`, ключ кэша общий.
6. **Отложенное действительно используется:** `block_set_active`
   (input/block/ctl), `WinSelSnap` (edit/block/clipboard),
   `ensure_match_visible`/`match_*` (find + edit:769), `note_*`
   (edit/clipboard) — W4/W6.
7. **Тесты.** Точные scrollbar-диапазоны проверяются
   (`ScrollbarThumbTrackUsesFullRange`, `WrapNarrowPane*`,
   `WrapWidePaneDisablesHScroll`, `WrapResizeAcrossFloorClampsHScroll`,
   `WrapFloorFitFifteen`, `ScrollKeysLeaveTheCaretAlone`). Win `prof:*`
   счётчики ни один тест не читает.

## Находки

### P1 (исправлено в плане; W3b)

1. **Порядок удаления.** `wrap_anchor_clear` (ctl:356,386),
   `wrap_ensure_layout` (ctl:371,458) и `wrap_measure_viewport`
   (ctl:434) зовутся из `win_edit_copy_view`/`win_edit_restore_view*`,
   которые живут до W7. Удалять их в W3b = link error, а заявленные
   замены (`wrap_sync`/`wrap_note`) якорь не чистят. → В W3b copy/restore
   переводятся на core `brd_edit_copy_view_from`/`brd_edit_restore_view
   (_at_cell)` (+ хвосты), после чего `snap_col_here` и
   wrap_anchor/ensure/measure удаляются.
2. **`brd_edit_set_wrap` и две конвенции.** Layout нужен `cells-1`,
   внутренние clamp/reveal core — `cells`. → Передаётся layout-vp
   `{rows, cells-1}`, а в платформенный хвост добавляются
   `clamp_scroll` + `ensure_caret_visible` с reveal-vp.
3. **Scan ownership.** Оставить win max-блок и звать core «для wrap»
   нельзя: core делает max-шаг первым, публикация
   `BRED4WM_SCAN_PUBLISHED` может потеряться. → Делегируется весь
   `scan_step_timer`, гейт цикла `(doc->max_scan_active ||
   brd_edit_wrap_scan_pending)`, переход max true→false публикует
   сообщение; бюджетный цикл/update_scrollbar/Invalidate остаются.

### P2 (учтено)

4. **W3a reveal-хвост.** Core reveal не обновляет скроллбар; обёртка
   `ensure_caret_visible` зовёт `scroll_changed`. Иначе фокус/зум/
   Font size/tab-size оставят бар со старым положением.
5. **`caret_changed`.** env-хук — `edit_env_caret`, не `caret_changed`;
   после W3c остаются 3 click-пути — они переводятся на `finish_caret`,
   `caret_changed` удаляется. `env.on_caret = caret_changed` не ставить
   (двойной reveal).
6. **C4505.** Вместе с телами удаляются статики `caret_scroll_cell`,
   `ensure_caret_visible_impl`, `wrap_width_cells`,
   `wrap_measure_viewport_impl`, `goal_of_caret_impl`,
   `bracket_lex_kind`, `wrap_note_edit_apply_one`.
7. **Wrap-scan без теста.** Добавлен `Edit.WrapScanTimerFollowsPending`.
8. **`snap_col_here`.** Сырой `brd_edit_wrap()` без reconcile не годится;
   restore/copy переводятся на core (см. P1.1).

### P3 (учтено)

9. Сохранить в `win_edit_set_wrap`: preview-гейт, `drag_block=false`,
   early-return при неизменном состоянии.
10. `win_edit_set_highlight_brackets` после W3c — только core-сеттер
    (он сам refresh'ит), ручной сброс ключей убрать.
11. Guard `!renderer` сохранить в `caret_in_viewport`/`ensure…`.
12. Core-функции не проверяют `vp` на NULL — платформа всегда передаёт
    `win_edit_viewport`.
13. `scroll_changed` после core-скролла можно звать безусловно
    (лишний Invalidate на клампе) — тестов не ломает.
14. Имена оракула поправлены (`WrapDocSwitchSameLineCount`,
    `CtrlYWithWrapKeepsLayoutLineCount`, реальные split-тесты).
15. Оценка размера view.c — ~1260 строк (не 1322).
16. Архитектурные хвосты: `win_edit_set_vspace` дублирует core —
    переводится в W3c; `BRED4WM_DOC_APPLY` → `brd_edit_apply_foreign`
    оставлен до W4/W5.
