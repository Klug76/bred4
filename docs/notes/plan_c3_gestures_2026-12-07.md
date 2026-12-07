# План C3: TTY/win на core-жесты

Источник: `handoff_core_fixes_2026-12-07.md` §5 п.4, `plan_core_fixes_2026-12-07.md` §C3.
Код этим документом не меняется. Цель — убрать платформенные копии
семантики мыши и codec'а выбора, не меняя публичный API ядра.

## 0. Границы C3

- **TTY:** одиночный/двойной/тройной клик и drag — через
  `brd_edit_click`/`brd_edit_drag_to`/`brd_edit_drag_end` с `BrdEditHit`;
  `pane_view_copy` — через `brd_edit_copy_view_from` + перенос
  display-флагов.
- **Win:** `sel_snap_of`/`WinSelSnap`/`snap_encode` удаляются, вызовы —
  на `brd_edit_sel_snap` (core уже содержит тот же LE-codec).
- **Не входит:** приватизация полей `anchor_*`/`banchor_*`/`drag_mode`/
  `find_*`/`reload_*` и вынос их из `BrdEditState`; gutter-жесты TTY
  (они не входят в core и остаются платформенными); mac (уже на core).

## 1. TTY: hit и клики

Новый helper `tty_mouse_hit(const BrdTtyApp *a, row, col, BrdEditHit *hit)`:

- те же проверки границ панели, gutter и viewport, что в `mouse_point`;
- no-wrap: `row = v_scroll + row - base`, `cell = col - gutter + h_scroll`,
  `col = brd_grid_col_of_cell(doc, row, cell)`;
- wrap: `brd_wrap_visual_to_row` → `line`, `doc_cell = wr.start_cell + cell`;
  `col = brd_wrap_cell_col(...)` с fallback на `brd_grid_col_of_cell`;
- `affinity = BRD_WRAP_AFFINITY_START` (как сейчас), `cell = -1` для
  wrap и `cell = doc_cell` для no-wrap (vspace-путь core).

Диспетчеризация `mouse_press` (текстовая часть):

- click_count 1 + shift → `BRD_EDIT_CLICK_EXTEND`, иначе `BRD_EDIT_CLICK`;
- click_count 2 → `BRD_EDIT_CLICK_WORD`;
- click_count >= 3 → `BRD_EDIT_CLICK_LINE`, затем `click_count = 0`
  (сохранить текущий сброс);
- drag: если `brd_edit_drag_active` — `brd_edit_drag_to`, иначе прежний
  fallback на EXTEND;
- release: `brd_edit_drag_end` (и `gutter_drag = false`).

Удаляются `mouse_select_word` и `mouse_point` (после переноса drag);
`mouse_select_lines` остаётся для gutter-click/drag. Клик по gutter
по-прежнему ставит каретку в конец строки — core `CLICK_LINE` этого не
делает, поэтому gutter не переводится.

**Осознанные изменения поведения (core-паритет):**
- drag после двойного клика расширяет по словам (`ES_DRAG_WORD`), а не
  stream'ом от начала слова;
- shift+клик при BLOCK расширяет блок, а не сбрасывает в stream;
- тройной клик оставляет каретку в кликнутой клетке, выделяя строку
  (win/mac), а не в конце строки.

Существующие TTY-тесты (`DoubleClickSelectsWord`, `TripleClickSelectsLine`,
`MouseDragSelects`, `ShiftArrowExtendsSelection`) должны подтвердить
новую семантику; при расхождении — править тест осознанно, а не
подгонять core.

## 2. TTY: pane_view_copy

```
brd_edit_set_wrap(dst, src->view.wrap, &vp);
brd_edit_copy_view_from(dst, src, &vp);      /* view+selection+anchors+goal */
dst->view.show_invisibles = src->view.show_invisibles;
dst->view.show_crosshair  = src->view.show_crosshair;
dst->view.overwrite       = src->view.overwrite;
dst->view.vspace          = src->view.vspace;
```

Ручные копии `sel_*`, `blk_*`, `anchor_*`, `banchor_*` и
capture/restore persist удаляются. `set_wrap` остаётся до copy: core
copy сохраняет wrap-режим назначения (display flag), а панель должна
унаследовать wrap источника.

## 3. Win: selection snapshot

- Удалить `WinSelSnap`, `_Static_assert`, `snap_encode` и `sel_snap_of`
  из `win_edit_view.c`/`win_edit_internal.h`.
- В `win_edit_edit.c` (2 вызова) — `brd_edit_sel_snap(&st->core)`.
- Codec core (`es_sel_snap_of`) побайтово совпадает с `snap_encode`;
  undo-payload не меняется.

## 4. Тесты

- TTY: существующие mouse-тесты (click/drag/gutter/double/triple/split),
  `SplitToggleFocusAndFanOut`; новый кейс «double-click + drag выделяет
  слова» (сейчас не покрыт).
- Win: `test_edit_win32`/`test_edit_matrix_win32` — только на Windows;
  mac-гейт их не заменяет.
- Гейты: Debug `ctest -LE perf`, DebugAsan; Windows — `build.bat Debug`
  на Windows-машине.

## 5. Риски

- **TTY wrap-hit:** cell→byte без affinity; сейчас TTY ведёт себя так же
  (`brd_edit_set_caret_cell`), регресс маловероятен; тесты wrap-кликов
  прогнать.
- **Drag word-семантика** меняется осознанно; проверить тестом.
- **Win-код не компилируется здесь**; правка удаляет код, ошибок
  ожидаемо мало, но проверка — Windows-сборка.

## 6. Статус (2026-12-07)

C3 выполнен в объёме TTY + win-codec:

- `tty_keys.c`: новый `tty_mouse_hit` (row/col/cell/affinity), клики —
  `brd_edit_click` (CLICK/EXTEND/WORD/LINE), drag —
  `brd_edit_drag_to` с fallback на EXTEND, release —
  `brd_edit_drag_end`; `mouse_point` и `mouse_select_word` удалены,
  gutter остался на `mouse_select_lines`.
- `pane_view_copy` → `brd_edit_set_wrap` + `brd_edit_copy_view_from` +
  четыре display-флага; ручные копии selection/anchor/banchor и
  capture/restore persist удалены.
- Win: `WinSelSnap`/`snap_encode`/`sel_snap_of` удалены из
  `win_edit_view.c` и заголовка; два вызова в `win_edit_edit.c` —
  `brd_edit_sel_snap(&st->core, ...)`.
- Осознанные изменения: drag после двойного клика расширяет по словам;
  тройной клик оставляет каретку на конце слова (`TtyApp.
  TripleClickSelectsLine` обновлён на 5 с комментарием core-паритета).
  Новый тест `DoubleClickDragExtendsByWords`.
- Гейты: Debug 62/62, DebugAsan 50/50. Windows не собирался;
  win-правки проверены только чтением. Дальше — C4.
