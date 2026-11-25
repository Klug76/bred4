# Аудит плана T5.3 M1 — 25.11.2026

Метод: сверка `plan_macos_t5_3_m1_2026-11-25.md` с кодом (чтение/grep),
проверка сигнатур, поведения и тест-вызовов. Код не менялся.

## 1. Подтверждено

- `brd_edit_move`/`brd_edit_set_caret(_cell)`/`goal_sync`/`goal`/
  `finish_caret`/`ensure_caret_visible`/`set_scroll`/`clamp_scroll`/
  `max_scroll_v/h`/`click`/`drag_to`/`drag_end` есть в
  `brd_edit_state.h` и используются win/tty.
- `brd_edit_finish_caret` делает clamp+reveal+seal+`on_caret`
  (`brd_edit_state.c:3128-...`); `brd_edit_click` сам зовёт
  `finish_caret` во всех ветках (`:2393-2453`).
- Текущий Swift-порт: `EditState.swift:245-459`,
  `EditState+Movement.swift:1-355`; якоря/goal — `EditState.swift:32-37`.
- Вызовы `move`/`click`/`shiftClick`/`dragTo` идут только из
  `EditView` (`:1797-1850`) и тестов; сигнатуры можно сохранить.
- Тесты кликают напрямую `state.click(row:cell:)`
  (`test_edit_mac.swift:151-218`) — viewport у состояния может быть 0.

## 2. Уточнения и новые пробелы

1. **P7 `forceCell` подтверждён — и расширен реализацией.** Core
   `keep_cell = vspace && !wrap` (`brd_edit_state.c:466`); mac зовёт
   `setCaretCell(..., forceCell: true)` в Block/Axis (8 мест:
   `EditState+Block.swift:40,404,476`, `EditState+Axis.swift:69,153,166,
   316,355`). Сверх аудита: mac `setCaretCell` ещё и (а) не теряет
   клетку на устаревшей мега-строке (счётчик «неизвестен, не ноль» —
   `testMegaLineCellFallbacks`), (б) возвращает false для неразрешимой
   клетки и не двигает каретку. У core этого нет: `set_caret_cell` при
   неизвестном счётчике ставит каретку в EOL. Поэтому в M1a
   `setCaretCell` остался Swift-путём поверх core-полей целиком, не
   только force-ветка; в M3 — решение: upstream-фолбэк в core или
   оставить mac-путь.
2. **P8 двойной finish подтверждён.** `EditView.performMouseDown`
   зовёт `state.click(...)` и затем `state.finishCaret(...)`
   (`EditView.swift:1800-1803`). Core click уже финиширует — лишний
   вызов убрать в M1c.
3. **P9 — block h-scroll: решено в ядре.** Core `max_scroll_h`
   добавлял только vspace-клетку (`brd_edit_state.c:510-524`), а
   `caret_scroll_cell` уже учитывал BLOCK (`:573-577`) — reveal блока
   клампился в 0. В M1a core-условие расширено до
   `vspace || sel_mode == BLOCK`, тест
   `EditState.BlockCaretExtendsHorizontalScroll`; mac post-step в
   `clampScroll` удалён. Это win-паритетный фикс (win получает его
   pull'ом) — отметить в handoff.
4. **`clearSelection` и BLOCK.** Core `CLEAR_SELECTION` чистит любую
   селекцию (`brd_edit_state.c:1117-1120`), mac для BLOCK делает
   `dropBlock` (сохраняет клетку под vspace). В M1b ветвить: block →
   старый путь, stream → core.
5. **`selectAll` и двойной finish.** Core `SELECT_ALL` сам зовёт
   `finish_caret` (`:1105-1115`); `EditView` после `state.selectAll()`
   вызывает `afterCommand` (там свой `finishCaret`). В M1b двойной
   вызов безвреден (clamp/reveal идемпотентны), но лишний notify;
   убрать в M2, когда core-команды начнут финишировать все правки.
6. **`setScroll` теперь клампит.** Mac просто присваивал
   (`EditState.swift:432-435`); core `brd_edit_set_scroll` клампит по
   `vp` (`:160-171`). Это win-паритет; проверить wheel/scrollbar-тесты
   `test_view_mac`.
7. **Viewport в кликах тестов = 0.** `coreViewport` обязан клампить
   `rows >= 1`, `cells+1 >= 1`, иначе `finish_caret`/`max_scroll` с
   нулевой геометрией дадут большой `h_scroll`. Позиционирование caret
   от vp не зависит, но тесты сравнивают scroll в других местах.
8. **`drag_end`.** В core есть (`:2520`); mac `mouseUp` его не зовёт
   (`EditView.swift:1815-1818`). Добавить `state.dragEnd()` в M1c
   (сброс `drag_mode`; влияние на block-ветку проверить в M3).
9. **`on_caret`.** Core зовёт колбэк из finish/clear-selection; в
   `EditView.attach` замыкание должно делать restart blink + статус +
   `needsDisplay`, но не `finishCaret` (рекурсия). В headless-тестах
   `onCaret` остаётся nil.
10. **Часы.** `nowUs()` = база + `DispatchTime` (мкс); `debugAdvanceMs`
    двигает базу перед `brd_edit_tick`, иначе виртуальные 1.5 s не
    закроют seal. Реальный таймер seal — `tick()`; прямой
    `sealUndo()` до M2 сохранить (идемпотентно).
11. **`goalCell` только на чтение** — запись есть лишь в
    `goalOfCaret` (`EditState.swift:249,251`); computed-get безопасен.
    `anchorRow/Col` и `blockAnchorRow/Cell` пишутся в History/Editing
    (10+ мест) — computed get/set обязателен.
12. **`placeCaret` остаётся до M1c**, но после M1b `move` её не
    использует; не удалять раньше, её вызывает `hitTest`-предшественник.

## 3. Риски, которые план отмечает верно, и что добавить

- **Collapse/affinity diff.** Core-путь и Swift-порт писались
  параллельно; расхождение на границах wrap — либо баг core (фикс +
  тесты win/tty), либо mac-diff. Оракул — movement/wrap-группы.
- **Порядок block/collapse.** Mac `move` сначала dropBlock, потом
  collapse; core `brd_edit_move` — drop_block в общем пути. Порядок
  влияет на `blockStarted`/vspace-клетку; проверить block-тесты уже в
  M1b (они не входят в M1c).
- **`afterCommand`** (EditView) после core-команд продолжит звать
  `finishCaret`; до M2 это ок, но в M1c после `click` убрать.
- **Page-размер** — core берёт `vp->rows`, mac тоже; cells не влияет.

## 4. Приёмка среза

- M1a: `ctest -LE perf` + `test_edit_mac`/`test_view_mac`/monkey; в
  `test_view_mac` отдельно scroll/zoom/resize.
- M1b: движение/goal/collapse/vspace/wrap; monkey base/block.
- M1c: mouse/drag/autoscroll, `test_perf_mac` strict (фикстура есть).
- Регресс-критерий: поведение не меняется, кроме перечисленных
  win-паритетных diff'ов (setScroll-кламп, block h-scroll оставлен).
