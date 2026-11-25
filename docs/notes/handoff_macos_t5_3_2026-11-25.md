# Handoff: T5.3 mac → `BrdEditState` — 25.11.2026

Состояние `main` — `d3ccd93`. T5.3 в работе: **M0 и M1 (a/b/c)
закрыты**, поведение mac-редактора не менялось (все mac-тесты и
monkey зелёные). Дальше — M2 (правка/undo); общий план и аудит:
`plan_macos_t5_3_2026-11-25.md`, `audit_plan_macos_t5_3_2026-11-25.md`;
срез M1: `plan_macos_t5_3_m1_2026-11-25.md`,
`audit_plan_macos_t5_3_m1_2026-11-25.md`. Решения автора: copy-EOL **LF**,
`blockPage` — **в ядро**, dirty — **правило ядра**, split — **копировать
вид**.

## 1. Что сделано

### M0 — оболочка (поведение не менялось)

- `src/platform/mac/bridging/bred4core.h` получил
  `core/brd_edit_state.h`.
- `EditState` владеет `let core: UnsafeMutablePointer<BrdEditState>`
  (allocate/init в `init`, `brd_edit_state_close` + deallocate в
  `deinit`); `view` — computed над `core.pointee.view`; 57 адресов
  `&view` заменены на `&core.pointee.view`.
- Env-трамплины `on_caret`/`on_doc_note` (`@convention(c)` +
  `Unmanaged.passUnretained(self)`), клиентские замыкания
  `onCaret`/`onDocNote`. Clip-колбэки пока `NULL` (до M4).
- `setFocused` подключён к become/resign/debug-focus;
  `set_highlight_brackets(false)` (mac не рисует скобки);
  `set_clip_eol(BRD_EOL_LF)`.
- **P0:** в ядре открыты `brd_edit_sel_snap`/`brd_edit_sel_restore`
  (обёртки над `sel_snap_of`/`restore_sel_state`) — `BrdOpSelSnap`
  де-факто имеет **core-layout**, его декодирует undo; тест
  `EditState.SelSnapRoundTrip`.
- OOM-hook (P4) отложен до M8. `swap_doc` не нужен: `doc` — `let`,
  open/new создают новую сессию/состояние.

### M1a — caret/скролл/finish

- `setCaret`/`ensureVisible`/`setScroll`/`clampScroll`/`finishCaret` →
  core; `anchorRow/Col`, `blockAnchorRow/Cell` — computed над
  `core.pointee.anchor_*`/`banchor_*`; `goalCell` — get над
  `brd_edit_goal`; `goalOfCaret()` → `brd_edit_goal_sync`.
- Часы: `nowUs()` = `clockBaseUs` + `DispatchTime` (мкс), `tick()` →
  `brd_edit_tick`, `advanceClock(ms:)` для тестов;
  `debugAdvanceMs` двигает базу и в 1.5 s зовёт `tick()` + прежний
  `sealUndo()`.
- Viewport: `coreViewport(rows:cells:)` = `{rows, cells+1}` (win
  `visible_cells`), `wrapViewport` = `{rows, cells}` (floor).
- `on_caret` в `EditView.attach` → repaint/status/blink
  (`coreCaretMoved`, без `finishCaret`).
- **Core-фикс:** `max_scroll_h` не учитывал BLOCK-клетку (только
  vspace), из-за чего reveal блока клампился в 0; теперь
  `vspace || sel_mode == BLOCK`, тест
  `EditState.BlockCaretExtendsHorizontalScroll`. Это уезжает и win —
  после pull прогнать `gate.bat`.
- `setCaretCell` **остался Swift** (P7): сверх `forceCell` mac не теряет
  клетку на устаревшей мега-строке и возвращает false для
  неразрешимой клетки; у core такого контракта нет (ставит EOL).
  Решение — в M3.

### M1b — движение

- `Move` → `BrdEditMove`; `move` = `syncWrap` + `brd_edit_move` с
  `coreViewport`/`nowUs`; `selectAll` → `SELECT_ALL`; stream-ветка
  `clearSelection` → `CLEAR_SELECTION` (BLOCK-ветка — Swift).
- Удалены `wrapStepHoriz`, `wrapMoveToVisual`, `wordStep`,
  `collapseSelection` и весь switch движения:
  `EditState+Movement.swift` 355 → 124 строки.

### M1c — мышь (stream)

- `hitTest(scrollRow:cell:) -> BrdEditHit`: логическая строка и
  байт-колонка авторитетны, `cell` — только без wrap, `affinity` —
  край визуальной строки, неразрешимая мега-клетка → nil.
- `click`/`shiftClick`/`dragTo` → `brd_edit_click`
  (`CLICK`/`CLICK_EXTEND`)/`brd_edit_drag_to`; `dragEnd` в `mouseUp`.
- Лишний `finishCaret` после core-клика убран (P8); option-block и
  block-shift остаются Swift и финишируют сами; `placeCaret`/
  `extendSelection` удалены.

### Perf-гейт (побочно закрыт долг)

`test_perf_mac` искал `assets/<name>` вместо `assets/perf/`, а
`sample_lang.json` не коммитился — тест молча пропускался. Теперь
поиск включает `perf/`, фикстура генерируется
`tools/gen_perf_assets.py` (2964 строки, 264 КБ). Strict-бюджеты
реально проверяются.

## 2. Инварианты и ловушки

- **Снимки выделения (P0).** Core кодирует/декодирует `BrdOpSelSnap`
  (`brd_edit_state.c`, `sel_snap_of`/`restore_sel_state`); mac-кодек
  (`EditState+History.swift:169-321`) ещё **старый** и несовместим.
  **До M2** перевести `captureSnapshot`/`restoreSelection` на
  `brd_edit_sel_snap`/`_restore`, иначе composition/replace-группы
  сломают block-undo и core undo не восстановит выделение.
- **P7 `setCaretCell`.** Пока Swift: `forceCell: true` (Block/Axis),
  фолбэк мега-строки («счётчик неизвестен, не ноль») и отказ
  неразрешимой клетки. Core `brd_edit_set_caret_cell` при неизвестном
  счётчике ставит каретку в EOL — не заменять вслепую.
- **P8.** После `brd_edit_click`/`brd_edit_select_match`/
  `brd_edit_goto_line` не звать `finish_caret` — core уже финиширует.
- **Viewport.** reveal/scroll/move ждут `cells = floor + 1`; wrap —
  floor. Не передавать `vp.cells` (у `EditGeometry.visibleCells` это
  floor) в core без `coreViewport`.
- **Часы.** Один `nowUs()` на действие; в тестах `debugAdvanceMs`
  двигает базу до `brd_edit_tick`, иначе виртуальный seal не сработает.
  Реальный seal-таймер зовёт `tick()` + прямой `sealUndo()` (до M2).
- **Wrар-владение до M6.** Mac всё ещё владеет Swift-раскладкой:
  `setWrap`/`syncWrap` создают `wrapLayout` и присваивают
  `view.wrap_state`; core-овский `st->wrap_layout` (создан в init)
  бездеятелен. Core-функции, читающие `view.wrap_state`, работают с
  mac-раскладкой; core wrap-API (`brd_edit_set_wrap`/`wrap_sync`/
  `scan_step`) не звать до M6.
- **BLOCK до M3.** Option-click/block-drag/`beginBlock`/`extendBlock`/
  `dropBlock`/`blockStarted` — Swift; core `CLICK_BLOCK` не используется.
- **`on_caret`** устанавливается в `attach`; замыкание не должно звать
  `finishCaret` (рекурсия). В headless-тестах `onCaret` может быть nil.
- **Сборка.** Правка C-заголовков не пересобирает Swift-`.o` — удалять
  `build/CMakeFiles/**/*.swift.o` после изменений
  `BrdEditState`/`BrdFindMatch`.
- **Core-изменение для win:** `max_scroll_h` теперь учитывает BLOCK
  (`vspace || BLOCK`). После pull — `gate.bat` на win-линии; mac-тест
  `BlockCaretExtendsHorizontalScroll` описывает контракт.
- **`setScroll`** теперь клампит (core) — win-паритет; mac-тесты
  scroll/zoom прошли без диффов.

## 3. Что осталось (M2–M8)

1. **M2 — правка/undo** (следующий): `insertText`/`insertNewline`/
   `insertTab`/`indentRows`/`backspace`/`delete*`/word-delete/undo/redo
   → `brd_edit_text/codepoint/enter/tab/cmd`; seal через
   `brd_edit_tick`; **сначала P0-кодек**; composition остаётся на
   doc-API + core-снимки + `brd_edit_wrap_note`; удалить Swift-машину
   правки. Оракул: typing/delete/indent/selection, monkey undo.
2. **M3 — block/axis:** все block-операции → core; **P1** добавить
   `BRD_EDIT_MOVE_BLOCK_PAGE_UP/DOWN`; решить **P7** (upstream
   фолбэка `setCaretCell` или оставить mac-путь); `dropBlock`-семантика
   vspace поверх core.
3. **M4 — clipboard:** `copy/cut/paste(_bytes)` через env; **P3**
   декодер internal→String (escape→U+FFFD, EOL→LF); упаковка
   NSPasteboard (`vscode-editor-data`, column) — за `clip_get/set`.
4. **M5 — fan-out/split:** `on_doc_note` → AppController → sibling
   `brd_edit_apply_foreign`; удалить `onEdit`; split →
   `brd_edit_copy_view_from`; `brd_edit_wrap_note` для
   composition/replace.
5. **M6 — persist/dirty/wrap:** capture/restore persist, `HAS_SOURCE`,
   reload-анкоры, `goto_line` → core; dirty →
   `brd_edit_dirty(doc, saved_once)` + `brd_doc_mark_saved`; wrap
   toggle/sync/scan budget → core (тогда core-овский `wrap_layout`
   становится единственным); `h_scroll` под wrap — как core (0).
6. **M7 — find:** `FindController` traversal → `brd_edit_find`/
   `_live`/`_state`/`_hit`/`_clear`; replace остаётся платформенным
   (doc-API + P0 + `wrap_note`).
7. **M8 — уборка:** удалить мёртвые поля/функции (`onEdit`,
   `wrapLayout`, `wrapDocId`, `wrapScanDone`, `blockStarted` — по мере
   срезов), OOM-hook, Release + strict perf + ASan, живая приёмка.
8. **T5.4 после:** copy-EOL/delete-line/column markers; P7/P1, если не
   решены в M3.

## 4. Проверки

```
./build.sh Debug
ctest --test-dir build -LE perf --output-on-failure
./build/test_edit_mac && ./build/test_view_mac && ./build/test_find_mac
./build/test_monkey_mac
ctest --test-dir build -R test_perf_mac      # strict-бюджеты
```

Ожидаемо: `ctest -LE perf` 55/55; `test_edit_mac` all ok (38 кейсов),
`test_edit_state` 163/163, monkey all ok; perf strict: hscroll 10.6,
vscroll 22.7, typing 6.1/6.6, caret_move 0.02, paste_64k 14.0,
lex 203 мс (Debug). Живая приёмка бандла — только с разрешения автора,
в M8.

## 5. Файлы

- Мост/состояние: `src/platform/mac/bridging/bred4core.h`,
  `src/platform/mac/edit/EditState.swift`.
- Переписаны в M1: `EditState+Movement.swift` (124 строки),
  `EditState+Editing.swift` (`clearSelection`), `EditView.swift`
  (on_caret, seal tick, mouseDown/mouseUp), `EditView+Debug.swift`
  (виртуальные часы).
- Ядро: `src/core/brd_edit_state.{c,h}` (P0-обёртки,
  `max_scroll_h` BLOCK), `tests/test_edit_state.c`
  (`SelSnapRoundTrip`, `BlockCaretExtendsHorizontalScroll`).
- Perf: `tests/test_perf_mac.swift`, `tools/gen_perf_assets.py`,
  `assets/perf/sample_lang.json`.
- Ещё не тронуты (следующие срезы): `EditState+Block.swift`,
  `EditState+Axis.swift`, `EditState+Clipboard.swift`,
  `EditState+History.swift`, `EditState+Composition.swift`,
  `EditState+Persist.swift`, `FindController.swift`,
  `AppController.swift`.
- Memo: `memo/log-macos.md` (записи M0/M1a/M1b/M1c, perf-фикстура),
  `memo/facts-macos.md` (mac-обвязка B2; факты T5.3 добавить после M8),
  `memo/facts-common.md` (`max_scroll_h` BLOCK — при следующей правке).
