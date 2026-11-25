# Handoff: T5.3 M2 mac — правка и undo на core — 25.11.2026

Состояние `main` — `17ea46e` (после `23ee137` M2a, `ccc2f5b` M2b,
`17ea46e` M2c). **M2 закрыт**: правка и undo/redo идут через
`BrdEditState`, Swift-машина правки удалена, снимки выделения —
core-layout. Поведение изменилось осознанно: Tab следует indent-mode
ядра, word-delete — паритет с win (§2). Дальше — **M3 (block/axis)**.
Общий план: `plan_macos_t5_3_2026-11-25.md`; срез M2:
`plan_macos_t5_3_m2_2026-11-25.md`; предыдущий срез M1:
`handoff_macos_t5_3_2026-11-25.md`.

## 1. Что сделано

### M2a — снимки выделения (P0)

- `captureSnapshot` → `brd_edit_sel_snap(core, &snap)`;
  `restoreSelection` → `brd_edit_sel_restore`; удалены `Snapshot`,
  `encodeSnapshot`/`decodeSnapshot`, `snapshotBytes`.
- Все платформенные группы (composition/replace, block/axis,
  clipboard post-snap) пишут core-layout; `brd_doc_undo` его читает.

### M2b — правка на core

- `insertText` (stream) → `brd_edit_text`; `insertNewline` →
  `brd_edit_enter`; `insertTab` → `brd_edit_tab`; `backspace`/
  `deleteForward`/`deleteSelection` → `brd_edit_cmd(DELETE_BACK/FWD)`;
  `deleteWord*` → DELETE_WORD_*.
- Удалены `insertPlainText`, `insertBytes`, `insertVirtualBytes`,
  `overwriteText`, `overwriteOne`, `autoindentPrefix`, `indentRows` и
  первая перегрузка `replaceSpan`; `EditState+Editing.swift` 551 → 247.
- BLOCK/axis-ветки остались Swift до M3: `insertBlockText` (чанки →
  `blockInsert`), `insertBlockTab`, `axisEnter`/`dropBlock`, axis
  backspace/delete, `blockDelete`.
- `handleCoreNote` — мост: `refreshDirty()`, `wrapScanDone = false`,
  `onDocNote?(note)` целиком. `noteEdit` платформенных путей
  синтезирует `BrdEditNote` из одного шага и идёт тем же путём.
- Возвраты `insertText`/`insertTab` — по `content_version`;
  `coreViewportNow()` поднят в `EditState.swift`. Чанк с выделением/
  overwrite (>1 скаляра) открывает range-группу, чтобы undo-запись была
  одна.

### M2 tail — аудит

- Fan-out переведён на note-модель раньше M5: `onEdit`/
  `applyForeignEdit` удалены; AppController → `EditState.applyForeignNote`
  → `brd_edit_apply_foreign` (wrap-нота, цепочка точек, один clamp,
  goal, brackets). Пошаговый обход дублировал цепочку шагов.
- **Core-фикс 1.** `es_txn_finish` кладёт в `BrdEditNote.wrap` всю
  цепочку транзакции: раньше сосед получал вставку без удаления
  выделения и его wrap-раскладка разъезжалась.
- **Core-фикс 2.** `es_undo_redo` для многострочных range-групп выдаёт
  span-инвалидацию `[row0 … row0+span+actual]` (`es_wrap_rows_ei`);
  net-запись покрывала только `row0`, и вторая строка оставалась с
  устаревшими breaks после undo.
- Добавлены `testChunkEdits` (5 кейсов), sibling-регрессии (замена
  выделения чанком, wrap-undo), vspace-block-undo в `testBlock`;
  monkey и strict perf зелёные.

### M2c — undo/redo

- `undo`/`redo` → `brd_edit_cmd(UNDO/REDO)`; удалены `stepHistory`,
  `noteHistoryStep`, `restoreSelection`. `EditState+History.swift`
  322 → 136 строк. Восстановление выделения, dirty и wrap-нота — через
  core-нотификацию.

## 2. Инварианты и ловушки

- **Поведенческие diff'ы (решения автора 25.11).** Tab — семантика
  ядра: в AUTO-документе без отступов вставляется литеральный `\t`, в
  пробельном — пробелы до стопа; intra-tab/vspace — правила core.
  Однострочное stream-выделение + Tab = удалить выделение и вставить
  шаг (не indent строки). Word-delete — win parity: undo не
  восстанавливает выделение, no-op в начале/конце возвращает `true`.
  Ожидания обновлены в `testTypingAndUndo`, `testInputSanitizing`,
  `testVspace`, `testOverwrite` (2 кейса), `testWordDelete` и
  key-routing `test_view_mac`; в `testSmartTab` добавлен кейс
  «однострочное выделение + Tab».
- **Мост нотификаций.** Core шлёт один `on_doc_note` на транзакцию;
  нота применяется целиком (`brd_edit_apply_foreign`), не по шагам:
  `brd_view_apply_edit` сам идёт по `next`, а `wrap` несёт цепочку
  транзакции (или NET-запись undo). Пошаговый fan-out дублировал шаги.
  `onEdit` больше нет; `onDocNote` заполняет AppController.
- **P0.** Любой новый платформенный код, пишущий `BrdOpSelSnap`,
  обязан брать `captureSnapshot()` (core-layout). Старый Swift-кодек
  удалён безвозвратно.
- **BLOCK/axis до M3.** Не маршрутизировать block-ветки в core:
  `insertText`/`insertNewline`/`insertTab`/`backspace`/`deleteForward`/
  `deleteSelection` держат Swift-префиксы. Core-функции уже умеют
  BLOCK, но перенос — предмет M3.
- **Wrap до M6.** Core `es_wrap_note_edit` пишет в `view.wrap_state`,
  то есть в mac-layout; `handleCoreNote` только гасит
  `wrapScanDone`. Core wrap-API (`brd_edit_set_wrap`/`wrap_sync`/
  `scan_step`) не звать.
- **Composition/replace.** Остаются на doc-API + `noteEdit`
  (`wrapNoteEdit` + `refreshDirty` + синтезированная нота) +
  core-снимки. После M2c `cancelMarkedText` зовёт core-undo, который
  восстанавливает pre-snapshot группы.
- **Возвраты Bool.** `content_version` — признак правки для
  `insertText`/`insertTab`; виртуальный backspace двигает только
  каретку и возвращает core-`true`.
- **Seal.** Core-правка армит seal; таймер `EditView` зовёт `tick()` +
  `sealUndo()`; прямой `brd_doc_undo_seal` остаётся для платформенных
  путей (composition/replace).
- **Viewport.** Правка использует `coreViewportNow()` (`max(1, …)`) —
  в headless `viewportRows/Cells` = 0.
- **Сборка.** Правка C-заголовков не пересобирает Swift-`.o` — удалять
  `build/CMakeFiles/**/*.swift.o` после изменений
  `BrdEditState`/`BrdFindMatch`.

## 3. Что осталось (M3–M8)

1. **M3 — block/axis** (следующий). Все block-операции →
   `brd_edit_move(BLOCK_*)`, `brd_edit_begin_block`/`extend_block`/
   `drop_block`, `brd_edit_click(CLICK_BLOCK)`; `EditState+Axis.swift`
   (insert/enter/backspace/delete/Home/End) уже внутри
   `brd_edit_text/enter/cmd`; block typing/Tab/delete → core;
   **P1** `BRD_EDIT_MOVE_BLOCK_PAGE_UP/DOWN`; решить **P7**
   (`setCaretCell` forceCell); `dropBlock`-семантика vspace поверх
   core. Оракул: block/axis/vspace-группы `test_edit_mac`, monkey block.
2. **M4 — clipboard:** `copy/cut/paste(_bytes)` через env; **P3**
   декодер internal→String (escape→U+FFFD, EOL→LF); упаковка
   NSPasteboard — за `clip_get/set`. Оракул: clipboard/column/block-paste,
   `debugCopyText`/`debugPaste`.
3. **M5 — split/остатки fan-out:** split → `brd_edit_copy_view_from`;
   `brd_edit_wrap_note` для composition/replace. Note-модель
   (`onDocNote` → `brd_edit_apply_foreign`) уже сделана в M2-tail;
   `onEdit` удалён.
4. **M6 — persist/dirty/wrap:** capture/restore persist, `HAS_SOURCE`,
   reload-анкоры, `goto_line`; dirty → `brd_edit_dirty(doc, saved_once)`
   + `brd_doc_mark_saved` (win-паритет, diff §3 общего плана); wrap
   toggle/sync/scan → core; `h_scroll` под wrap — 0.
5. **M7 — find:** `FindController` → `brd_edit_find`/`_live`/`_state`/
   `_hit`/`_clear`; replace остаётся платформенным.
6. **M8 — уборка:** мёртвые поля (`wrapLayout`, `wrapDocId`,
   `wrapScanDone`, `blockStarted` — по мере срезов), OOM-hook,
   Release + strict perf + ASan, живая приёмка.

## 4. Проверки

```
./build.sh Debug
ctest --test-dir build -LE perf --output-on-failure
./build/test_edit_mac && ./build/test_view_mac && ./build/test_find_mac
./build/test_monkey_mac
ctest --test-dir build -R test_perf_mac_strict
```

Ожидаемо: `ctest -LE perf` 55/55; `test_edit_mac` all ok (39 кейсов),
`test_edit_state` 163/163; monkey all ok; strict perf: typing 6.09,
caret_move 0.02, paste_64k 14.02, typing_undo 6.37, lex 215.7 (Debug).
Живая приёмка бандла — только с разрешения автора, в M8.

## 5. Файлы

- Переписаны в M2: `src/platform/mac/edit/EditState+Editing.swift`
  (247), `EditState+History.swift` (136), `EditState.swift`
  (`handleCoreNote`, `coreViewportNow`), `EditState+Movement.swift`
  (удалён приватный viewport-хелпер).
- Тесты: `tests/test_edit_mac.swift` (Tab/word-delete + single-row Tab),
  `tests/test_view_mac.swift` (key routing).
- Не тронуты (следующие срезы): `EditState+Block.swift`,
  `EditState+Axis.swift`, `EditState+Clipboard.swift`,
  `EditState+Composition.swift`, `EditState+Persist.swift`,
  `FindController.swift`, `AppController.swift`.
- Memo: `memo/log-macos.md` (запись M2). Факты T5.3 — после M8.
