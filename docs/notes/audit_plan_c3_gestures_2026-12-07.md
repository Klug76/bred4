# Аудит плана C3 — 2026-12-07

Проверка `docs/notes/plan_c3_gestures_2026-12-07.md` против кода до
начала работ. Блокирующих дефектов нет; уточнены ожидания тестов и
границы gutter-пути.

## 1. Что подтверждено

- **Core-жесты покрывают TTY-сценарии.** `brd_edit_click` реализует
  CLICK/EXTEND/WORD/LINE, ставит якоря и `drag_mode`;
  `brd_edit_drag_to` расширяет stream/word/block; `brd_edit_drag_end`
  снимает arm. `mouse_point` и `mouse_select_word` используются только
  в `mouse_press`/drag-ветке TTY — после миграции их можно удалить.
- **`brd_edit_copy_view_from`** копирует view (включая selection),
  `anchor_*`, `banchor_*`, reload-anchor, goal, пересобирает скобки,
  клампит скролл и под wrap делает reveal. Display-флаги
  (`show_invisibles`, `overwrite`, `crosshair`, `vspace`, `caret_visible`,
  `wrap`/`wrap_state`) остаются у назначения — поэтому TTY обязан
  вызвать `brd_edit_set_wrap` и скопировать четыре флага после.
- **Win-codec идентичен core.** `snap_encode` в `win_edit_view.c`
  побайтово повторяет `es_sel_snap_of` (тот же заголовок: byte0 flags,
  byte1 affinity, 11 LE int32 с offset 4). `sel_snap_of` вызывается
  ровно в двух местах `win_edit_edit.c`; удаление безопасно, undo-payload
  не меняется.
- **Gutter вне core.** `BRD_EDIT_CLICK_LINE` выделяет строку, но не
  двигает каретку (проверено по коду); TTY gutter-click/drag ставит
  каретку в конец строки. Значит, gutter остаётся на
  `mouse_select_lines`, как и записано в плане.

## 2. Правка ожиданий теста

`TtyApp.TripleClickSelectsLine` сейчас ждёт `caret_col == 10` (конец
строки). При переходе на `BRD_EDIT_CLICK_LINE` каретка остаётся там,
куда её поставил предыдущий WORD-клик, — на конце слова `alpha`
(колонка 5), как в win/mac. Тест нужно поправить на 5 и зафиксировать
это как core-паритет; подгонять core под старое TTY-поведение не надо.

## 3. Остальные уточнения

- **Hit под wrap.** TTY уже резолвит cell→byte через
  `brd_edit_set_caret_cell`, который внутри идёт тем же
  `brd_wrap_cell_col`/grid-fallback; новый hit-билдер повторяет эту
  логику, регресса не ожидается. `affinity` остаётся START, как сейчас.
- **vspace.** Для no-wrap hit получает `cell = doc_cell`; core CLICK в
  vspace-режиме сохраняет клетку за EOL. Для WORD/LINE cell не
  используется (`es_clamp_hit` берёт row/col), поэтому допустим и `-1`.
- **Сброс click_count.** TTY сбрасывает счётчик после тройного клика;
  core этого не делает. Сброс сохраняется — иначе следующий клик станет
  четвёртым.
- **Fallback drag.** Если `brd_edit_drag_active` ложно (например, drag
  пришёл без press после release), оставить прежнее поведение —
  `BRD_EDIT_CLICK_EXTEND` от текущего якоря; это не меняет штатный путь.
- **Двойной клик + drag** меняет семантику на word-wise (win/mac);
  существующие тесты этого не покрывают — добавить кейс.

## 4. Риски

- **Win-файлы не компилируются на mac**; удаление codec'а проверяется
  только Windows-сборкой. Компиляционных сюрпризов ожидаемо нет:
  удаляются только локальные функции и заголовочное объявление.
- **Split-copy** может дать другой `v_scroll` под wrap из-за reveal в
  core-copy; `SplitToggleFocusAndFanOut` и wrap-тесты покажут.
