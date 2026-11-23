# Аудит docs/notes/plan_t5_2_win32_w3b_2026-11-23.md — 23.11.2026

Метод: сверка плана с `win_edit_view.c`, `win_edit_ctl.c`,
`win_edit_input.c`, `win_edit_edit.c`, `win_edit_internal.h` и core
`brd_edit_state.{c,h}` на текущем `main` (после W3a `a9a8c93`). Код не
менялся.

**Вердикт.** W3b исполним в записанном порядке. Три P1: (1) `snap_col_here`
нужен не только restore — у debug-пути нет core-замены, план её добавляет;
(2) core copy/restore/set_wrap смешивают layout- и reveal-конвенции, поэтому
layout-vp + платформенный хвост обязательны; (3) делегирование scan меняет
порядок max/wrap и требует явной политики публикации/краски. P2/P3 учтены в
плане; поведенческих диффов, ломающих тесты, не найдено.

## Подтверждённые факты

1. **Паритет core.** `brd_edit_set_wrap` (`core:727-782`) ≡ win
   `win_edit_set_wrap` (`ctl:141-203`) минус preview/`drag_block`/хвост
   бара; `brd_edit_wrap_sync` (`core:789-864`) ≡ `wrap_sync_layout`
   (`view:281-356`) с теми же флагами и focus-гейтом; `brd_edit_wrap_note`
   (`core:1620-1624`) ≡ `wrap_note_edit` (`view:1158-1183`) минус
   `scan_timer_sync` и prof; `brd_edit_scan_step` (`core:868-902`) —
   max-шаг + wrap-шаг с reseat/apply/clamp/idle; `brd_edit_wrap_scan_pending`
   (`core:904-907`) ≡ `scan_pending`-хвост (`input:458`).
2. **Владение.** `st->wrap_layout` создаётся/уничтожается core
   (`brd_edit_state_init/close`), `view.wrap_state` — заимствование;
   `wrap_ensure_layout` (`view:213-244`) — win-дубль `es_wrap_ensure_layout`
   (`core:107-143`), включая min-width floor.
3. **Кто зовёт удаляемое.** `wrap_ensure_layout` — `snap_col_here`
   (`ctl:371`) и `restore_at_cell` (`ctl:458`); `wrap_measure_viewport` —
   `restore_view` (`ctl:434`) и `wrap_sync_layout` (`view:354`);
   `wrap_anchor_*` — `set_wrap` (`ctl:147`), `copy_view` (`ctl:356`),
   `restore_view` (`ctl:386,436`), `wrap_sync` (`view:309,323`),
   `wrap_note` (`view:1178`), scan (`input:761,762,789,796`).
   Все точки закрываются планом до удаления (P1.1).
4. **Snap.** `es_snap_col` (`core:5745-5759`) — приватный; `snap_col_here`
   (`ctl:367-380`) делает то же плюс `brd_wrap_ensure_line` и
   `brd_deriv_note_cell`. Второй потребитель — `debug_set_selection`
   (`ctl:908,915`), не restore. `MegaWrapCaretCost` (`test_edit_win32.c:6765`)
   проверяет отсутствие `line_cells`-прогулок на selection-delete после
   такого сида, значит выбросить measure/seed нельзя.
5. **Viewport.** `win_edit_viewport` = floor+1 (`edit:20-24`);
   layout-ширина = floor (`view:201-211`, `ctl:29`); core `es_wrap_width`
   берёт `vp->cells` как есть (`core:98-105`); `es_restore_view`
   внутри зовёт `brd_edit_wrap_sync` (`core:5765-5820`), а затем
   clamp/reveal; `brd_edit_restore_view_at_cell` зовёт
   `es_wrap_ensure_layout` (`core:5822-5848`); `brd_edit_copy_view_from`
   ширину не трогает — только clamp/reveal (`core:6045-6047`).
6. **Scan.** `brd_edit_scan_step` за один вызов делает один max-шаг
   (`ES_SCAN_STEP_ROWS=64`) и один wrap-шаг
   (`ES_WRAP_SCAN_CLUSTER_CAP=8192`), константы совпадают с win
   (`internal.h:36,56`); публикация в win привязана к завершению
   max-пасса (`input:730-736`); win wrap-цикл крутится в бюджете
   (`input:766-782`); TTY уже делегирует этот цикл целиком
   (`tty_scan.c:213-218`) — прецедент.
7. **Copy/restore диффы.** Core-copy сбрасывает `brk_*` и зовёт
   `bracket_refresh` (`core:6039-6045`); win-copy не трогает bracket-кэш
   (`ctl:322-362`). Core-restore не делает отдельного `goal_of_caret`
   (`win set_caret`/core `brd_edit_set_caret` уже его делают — `view:669`,
   `core:435`). Core restore не armed'ит `scan_timer`, win — тоже
   (`ctl:382-443`), т.е. `wrap_scan_idle=false` после core-sync сейчас
   лечится только `WM_PAINT`/`scan_timer_sync` из других путей.
8. **Тесты.** Split-copy оракул — `SplitCopyViewHandsOverFullState`,
   `SplitCopyViewFollowsSelectionOff`, `E4CopyViewKeepsBlockCell`;
   restore — `RestoreViewKeepsCaretClearsSelection`,
   `RestoreViewSnapsToCluster`, `RestoreViewAtCellKeepsVisualColumn`,
   `WrapRestoreViewRevealsCaret` (все вне floor). Floor-серии —
   `WrapFloorFitFifteen`, `WrapNarrowPaneKeepsMinimumWidthAndScrollsH`,
   `WrapResizeAcrossFloorClampsHScroll` — проверяют `h_scroll`/бар после
   LINE_END, не restore/pad.

## Находки

### P1 (исправлено в плане)

1. **`snap_col_here` в debug-пути.** План W3 (`plan_t5_2_win32_w3`) говорит
   «заменяется core restore/snap», но публичного snap в core нет:
   `es_snap_col` статичен. Замена на `brd_doc_snap_col` (mac-путь) меняет
   side-effect — пропадают `brd_wrap_ensure_line` и
   `brd_deriv_note_cell`, что бьёт по `MegaWrapCaretCost`
   (`ASSERT_EQ(line_cells_clusters)`). → Добавлена публичная
   `brd_edit_snap_col` (тонкая обёртка `es_snap_col`) + core-тест; debug-путь
   зовёт её с layout-vp. Формулировка плана поправлена.
2. **Две конвенции в restore/set_wrap.** `brd_edit_set_wrap` и
   `brd_edit_restore_view(_at_cell)` внутри синкают ширину (нужен floor), а
   в конце clamp/reveal (нужен floor+1). Одна vp не годится: с reveal-vp
   раскладка переразобьётся на клетку, с layout-vp clamp/reveal в узкой
   панели уедут на клетку. → Передаётся layout-vp, платформенный хвост
   делает `clamp_scroll` + `ensure_caret_visible` с reveal-vp. Для
   `copy_view` (ширины не трогает) — сразу reveal-vp. План это фиксирует
   (§2-§3); остаточный сдвиг reveal-пада на floor — §7.
3. **Scan ownership.** Оставить win max-блок и звать core «только для wrap»
   нельзя: core чередует шаги, публикация max-пасса потеряется. → Весь
   `scan_step_timer` делегируется; `wrap_pending` снимается до цикла и
   используется для бара/краски; переход max `true→false` ловится после
   каждого шага и публикует `BRED4WM_SCAN_PUBLISHED`. Invalidate-политика
   повторяет win: при якоре — только если clamp ушёл от
   `wrap_anchor_vrow`; без якоря — при любом сдвиге `v_scroll`.

### P2 (учтено)

4. **`copy_view` guard.** `brd_edit_copy_view_from` возвращает `bool`;
   старый win молча выходил при чужом/пустом doc. Хвост
   (`update_scrollbar`/Invalidate) выполняется только при `true`.
5. **Bracket-кэш.** Core-copy refresh'ит пару, win — нет: осознанный дифф,
   split-оракул зелёный; план помечает его.
6. **`scan_timer_sync` в restore.** Новый: core-sync ставит
   `wrap_scan_idle=false`, win-restore не arm'ил TIMER_SCAN. Тестов,
   требующих «таймер выключен после restore», нет.
7. **Prof.** `measure`-счётчики перестают наполняться (W3a-прецедент);
   `wrap_note`-замер остаётся платформенным, чтобы не терять диагностику.
8. **Floor-reveal pad.** Core-reveal layout-vp может сесть на клетку правее;
   хвостовой clamp возвращает бар в win-диапазон. Floor-тестов на
   restore/set_wrap-pad нет (см. факт 8), дифф принят.
9. **Константы.** `SCAN_STEP_ROWS`/`WRAP_SCAN_CLUSTER_CAP` —
   единственные потребители `input:723,768,769`; `WRAP_MIN_WIDTH_CELLS`
   — `wrap_width_cells`; `WRAP_SYNC_*` — `edit_resize`;
   `V/H_SCROLL_MARGIN_*` уже мертвы. После удаления в win остаются только
   core-имена (`BRD_EDIT_WRAP_SYNC_*`, `BRD_EDIT_WRAP_MIN_WIDTH_CELLS`).
10. **`core.wrap_anchor` в `edit_resize`** (`input:1108`) — платформенное
    чтение политики reveal; остаётся до W3c/W8, план это отмечает.

### P3 (учтено)

11. `set_wrap`: preview-гейт, early-return при неизменном состоянии
    (лог «wrap:» молчит, как win), `drag_block=false` только в on-ветке,
    лог/падение core без хвоста.
12. Оракул и strict perf названы реальными именами; Release не входит в
    обычный гейт.
13. Счётчики: `test_edit_win32` 331 → 332, `test_edit_state` 156 → 157;
    ctest-набор (53) не меняется.
