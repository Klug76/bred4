# Аудит docs/notes/plan_t5_2_win32_w5_2026-11-23.md — 23.11.2026

Метод: сверка плана с `win_edit_input.c`, `win_edit_view.c`,
`win_edit_ctl.c`, `win_edit_internal.h`, core `brd_edit_state.{c,h}`,
`test_edit_state.c`, `test_edit_win32.c`, `monkey_common.c`. Код не
менялся.

**Вердикт.** W5 исполним двумя коммитами (W5a hit-test+click, W5b
drag/autoscroll). Core-машина мыши полная и покрыта core-тестами; win
дублирует её полями `dragging/drag_block/word_drag` и `drag_update`.
Пробелы: нет публичного запроса armed-drag; `pixel_to_point` мутирует
`caret_affinity`; после core-`click` нельзя звать платформенный
`finish_caret`; Alt+click под wrap требует fallback. Всё внесено в план до
реализации.

## Подтверждённые факты

1. **Core-машина полная.** `BrdEditHit`/`BrdEditClick`
   (`brd_edit_state.h:212-225`), `brd_edit_click` (`c:2372`, сам зовёт
   `brd_edit_finish_caret`), `brd_edit_drag_to` (`c:2451`, только
   `es_notify_caret` — env, без reveal), `brd_edit_drag_end` (`c:2499`),
   `brd_edit_begin_block` (`c:2504`, отказ под wrap),
   `brd_edit_extend_block` (`c:2520`). `es_block_set_active` (`c:2283`) —
   построчный эквивалент win `block_set_active` (`view.c:569`).
2. **Core-оракул семантики.** `test_edit_state.c:2662-2833`: click/vspace/
   shift/alt/word/line/block, `BlockClickRefusedUnderWrap` (`:2746`),
   `BlockDragFallsBackToStreamUnderWrap` (`:2760`), word-drag симметричен
   (`:2778-2798`), triple (`:2800`).
3. **Win-машина — только дубли.** `dragging/drag_block/word_drag/last_cursor`
   (`internal.h:91-94`) читаются лишь в `win_edit_input.c` и сбрасываются в
   `win_edit_ctl.c` (`:33-35`, `:151`, `:255`); тесты этих полей не
   трогают. `block_set_active` после W5 останется только у
   `win_edit_debug_set_block` (`ctl.c:793`).
4. **Побочный эффект hit-test.** `pixel_to_point` под wrap пишет
   `v->caret_affinity` (`input.c:66-67`); `diag_hover_target`
   сохраняет/восстанавливает affinity вручную (`:132/142`) — перенос в
   `BrdEditHit` убирает и запись, и обход.
5. **Провал wrap-hit.** `brd_wrap_visual_to_row` false → caret-точка и
   НЕтронутая affinity (`input.c:44-49`); hit обязан отдать текущую
   affinity, иначе клик по невалидной visual row сбросит край.
6. **Alt под wrap.** Win: `else if (alt && !wrap_on(st))` (`input.c:975`) —
   иначе plain-ветка; core `es_click_block` (`c:2353`) отказывает под wrap
   (`false`), значит нужен явный fallback `BLOCK → CLICK`.
7. **Двойной finish.** Win click-пути зовут `finish_caret` вручную
   (`input.c:1010`, `:1430`, `:1448`); core `click` делает finish внутри —
   платформенные вызовы убрать.
8. **Drag без reveal.** Core `drag_to` only `es_notify_caret`; win
   `drag_update` (`input.c:216-256`) тоже не reveal'ит — паритет, но env
   добавляет `update_scrollbar`/`scan_timer_sync` и `set_caret`-refresh
   скобок (осознанный хвост, §3 плана).
9. **Тесты-потребители.** `win_edit_debug_click` — monkey
   (`monkey_common.c:123`) и `DebugSeamsMatchMessageInput`
   (`test_edit_win32.c:7749`); `win_edit_debug_set_block` — 56 вызовов
   (в т.ч. `WrapDisablesBlockSelection` ставит блок до включения wrap);
   headless-capture проверяется в `DoubleClickSelectsWord` (`:863`).
10. **Perf-покрытие.** `MegaWrapCaretCost` (`test_edit_win32.c:6832`) —
    8+4 клика под wrap на мега-строке; drag-пути меряются автоскролл-
    сериями (виртуальные часы).

## Находки

### P1 (внесено в план)

1. **Нет публичного запроса drag.** `drag_mode` — публичное поле
   (`h:50`), но `ES_DRAG_*` приватны (`c:2304`); платформенным гейтам
   (WM_MOUSEMOVE/WM_CAPTURECHANGED/mouse_up/autoscroll) нужен
   `bool brd_edit_drag_active(const BrdEditState*)` — добавить в core,
   в `ClickPlacesCaretAndArmsDrag` перейти на него.
2. **Мутация affinity в hit-test.** См. факт 4: `pixel_to_hit` обязан
   вернуть affinity в `BrdEditHit`, а не писать в view; `diag_hover_target`
   перестаёт сохранять/восстанавливать.
3. **Affinity на провале wrap-hit.** См. факт 5: в hit класть текущую
   `v->caret_affinity`.
4. **Двойной finish_caret.** См. факт 7: в `edit_mouse_down` и
   `WM_LBUTTONDBLCLK` платформенный вызов убрать (иначе двойной
   clamp/reveal/seal и два `BRED4WM_CARET`).
5. **Alt+click под wrap.** См. факт 6: `BLOCK`, при `false` — `CLICK`
   тем же hit; без этого Alt-клик под wrap перестанет ставить каретку
   (Т12: block недоступен, но клик обязан работать).
6. **`win_edit_debug_set_block`.** Единственный оставшийся потребитель
   `block_set_active`; перевести на `brd_edit_begin_block` +
   `brd_edit_extend_block` + `brd_edit_drag_end` (blk_* те же; BLOCK под
   wrap теперь отвергается — monkey-инвариант «BLOCK под wrap» это и
   требует; тесты зовут сеттер только при wrap off).

### P2 (учтено)

7. **Хвост env при drag.** `drag_to` → `es_notify_caret` → `edit_env_caret`
   (`edit.c:44-53`): `restart_blink`, seal-timer при `seal_armed`,
   `update_scrollbar`, `scan_timer_sync`, invalidate, `BRED4WM_CARET`.
   Win drag делал лишь blink/invalidate/`BRED4WM_CARET`; добавка
   принимается (дифф §3 плана) и проверяется автоскролл-сериями/perf.
8. **Word-drag.** Core тянет слово под указателем в обе стороны; win
   вперёд залипал на anchor-слове (мастер-план §3) — тест
   `WordDragExtendsToPointerWord` фиксирует.
9. **Vspace.** `es_place_hit` в EXTEND/drag держит клетку
   (`set_caret_cell`), win drag ставил `caret_cell=-1`; каретка под
   virtual space идёт за клеткой (принято).
10. **ПКМ-reposition.** Общий plain-click путь в vspace ставит каретку в
    кликнутую клетку, а не в конец строки (принято; тестов на контекстное
    меню нет).
11. **Классификаторы остаются платформенными.** `last_dblclk` (double/
    triple) и `last_cursor` + автоскролл-часы — по мастер-плану §0.1.
12. **Сбросы.** `set_wrap` (`ctl.c:151`) — `drag_block=false` заменить
    `brd_edit_drag_end` (core `brd_edit_set_wrap(on)` уже `drop_block`,
    но `drag_mode` не трогает); `set_doc`/`set_preview` — то же.
13. **Capture.** `edit_mouse_up` завершает drag до `ReleaseCapture`
    (иначе WM_CAPTURECHANGED увидит живой drag); headless не берёт
    capture — guard сохранить.
14. **Порядок arm.** Win: `autoscroll_arm` → `finish_caret`; новый:
    core-click (finish внутри) → capture → `autoscroll_arm`. Arm смотрит
    только геометрию/клиентский прямоугольник, reveal на него не влияет —
    безопасно.

### P3 (учтено)

15. **Мёртвый код.** `row_from_cursor` (`input.c:780`) не вызывается —
    удалить вместе с машиной.
16. **Счётчики.** `test_edit_win32` 333 → 335, matrix 225,
    `test_edit_state` 159 (правка существующего теста, без нового).
17. **`point_in_selection`** берёт col из hit; wrap-ветка hit уже клампит
    к `[start_byte, end_byte]` (`input.c:59-61`) — семантика сохраняется.
18. **grep-гейт.** После W5b в `src/platform/win32` не должно остаться
    `dragging`/`drag_block`/`word_drag`/`block_set_active`/`pixel_to_point`;
    `last_dblclk`/`last_cursor`/`autoscroll_*` остаются.
19. **Доки.** ARCHITECTURE §«Селекция» — фраза о владении машиной мыши
    (core click/drag; win hit-test/capture/автоскролл).
20. **Strict perf.** `MegaWrapCaretCost` кликает под wrap — обязательный
    явный прогон после обоих коммитов (perf в `gate.bat` non-blocking).
