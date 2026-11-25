# Handoff: T5.3 M3 mac — block/axis на core — 25.11.2026

Состояние `main` — `1761e1d`. **M3 закрыт**: выбор блока, навигация и
вся block/axis-правка идут через `BrdEditState`; Swift-машины
BLOCK/axis больше нет. Перед ним закрыт **аудит M2** с четырьмя
дефектами (`audit_macos_t5_3_m2_2026-11-25.md`): note-модель fan-out,
общий wrap-рекорд транзакции в ядре, span-инвалидация undo для
многострочных групп, чанк в одну запись undo. Дальше — **M4
(clipboard)**. Планы: `plan_macos_t5_3_2026-11-25.md`,
`plan_macos_t5_3_m2_2026-11-25.md`, `plan_macos_t5_3_m3_2026-11-25.md`.

## 1. Что сделано

### M2 tails (аудит)

- Fan-out на note-модель: `handleCoreNote` → `onDocNote` целиком,
  AppController → `EditState.applyForeignNote` →
  `brd_edit_apply_foreign`; `onEdit`/`applyForeignEdit` удалены.
- **Core:** `es_txn_finish` кладёт в `BrdEditNote.wrap` всю цепочку
  шагов (сосед получал вставку без удаления выделения);
  `es_undo_redo` для многострочных range-групп выдаёт span-инвалидацию
  (`es_wrap_rows_ei`) — net-запись покрывала только `row0`.
- `insertText`/`insertTab` возвращают `content_version != before`;
  чанк с выделением/overwrite открывает group (stream — range,
  BLOCK — pre).
- Тесты: `testChunkEdits`, sibling-замена-чанком, wrap-undo sibling,
  vspace-block-undo, block word-delete.

### M3a — выбор/навигация (`e5cdb67`)

- Core: `BRD_EDIT_MOVE_BLOCK_PAGE_UP/DOWN` (`vp->rows`, clamp) +
  `EditState.BlockPageMoves` (164 core-теста).
- `beginBlock` → `brd_edit_begin_block`; `extendBlock` →
  `brd_edit_extend_block`; `dropBlock` → `brd_edit_drop_block` +
  vspace-клетка через `setCaretCell`; `blockMove`/`blockPage` →
  `brd_edit_move(BLOCK_*)`; `blockHome`/`blockEnd` →
  `brd_edit_move(LINE_START/LINE_END)` (перенесены в
  `EditState+Block.swift`). `blockSetActive` удалён.

### M3b — block/axis правка (`d9d3811`)

- `insertText` (включая BLOCK), `insertNewline` (ось/BLOCK снимает
  core), `insertTab` (block/axis по indent-mode), `backspace`/
  `deleteForward`/`deleteSelection` → core; `deleteSelection`
  возвращает `content_version != before` (частичный wide-блок = false).
- Удалены `insertBlockText`, `insertBlockTab`, `blockInsert`,
  `blockIndentZone`, `blockOutdentLeft`, `blockRowsInIndentZone`,
  `blockPayloadCells`; `EditState+Axis.swift` ужат до clipboard-хелперов
  (`isBlockAxis`, `hasBlockSelection`, `axisRowInsertSpan`, `axisApply`);
  `blockDelete` оставлен для clipboard.

### M3c — уборка (`1761e1d`)

- `blockStarted` удалён из `EditState` и всех путей; `Movement.move`
  снимает BLOCK по `sel_mode`.
- `forceCell` остаётся только у `axisApply` (clipboard) — удаляется в
  M4; `setCaretCell` без `forceCell` для остальных путей.
- Добавлен Home-по-отступу тест (многострочный BLOCK).

### M3 tail — аудит

- **`brd_edit_block_insert`** (core): весь UTF-8 payload в BLOCK одной
  правкой; прямоугольник — `es_block_replace`, ось —
  `es_block_axis_insert`. Mac `insertText` для BLOCK снова чанкует
  (`insertBlockText`): plain-прогоны идут в новую точку входа,
  `\n`/`\t` внутри чанка — отдельные команды.
- Block insert/delete коммитят каретку на **активной** строке
  (`c0 + payload cells` / `c0`), а не на верхней левой клетке.
- `insertNewline` при BLOCK-прямоугольнике снимает его платформенным
  `dropBlock` (vspace-клетка/таб), ось — core.
- `backspace`/`deleteForward` возвращают `false` для BLOCK-no-op
  (частичный wide); `blockIsAxis` → `brd_edit_block_is_axis`.
- `CMakeLists.txt` восстановлен из `e5cdb67` (M3b перезаписал его LF).
- Новые тесты: block chunk typing (2 строки × 2 символа), caret после
  block insert/delete, partial-wide backspace/deleteForward.

## 2. Инварианты и ловушки

- **Clipboard до M4.** `BlockSpan`, `blockSpaces`, `blockColOfCell`,
  `blockBuildSpans`/`blockRowSpan`, `applySpansRaw`, `blockApplySpans`,
  `blockPasteFull`, `blockDelete`, `axisRowInsertSpan`, `axisApply`,
  `columnInsertPos` живут до M4. Не удалять.
- **P7 `forceCell`.** Единственный оставшийся пользователь —
  `axisApply` (clipboard). После переноса clipboard удалить параметр.
- **Tab/Home.** Block/axis Tab — indent-mode ядра (в AUTO без отступов
  литеральный `\t`); Home схлопывает BLOCK в ось только при
  `blk_r0 < blk_r1`, однострочный Home — обычное движение (блок
  снимается). Это осознанный core-паритет.
- **dropBlock.** Обёртка сохраняет vspace-клетку: снять клетку до
  `brd_edit_drop_block`, затем `setCaretCell` от байтовой колонки.
- **beginBlock/drag.** `brd_edit_begin_block` армит BLOCK-drag;
  `mouseUp` зовёт `dragEnd()`. `extendBlock` работает и после undo
  (по `sel_mode BLOCK`).
- **Note-модель.** `brd_edit_apply_foreign` применяет wrap-ноту и
  цепочку точек один раз; не разбирать `note->steps` поштучно.
- **Wrap-API ядра до M6.** Не звать `brd_edit_wrap_sync`/`set_wrap`/
  `restore_*`/`snap_col`/`swap_doc`, пока `view.wrap_state` — mac-layout.
- **Sibling.** `brd_view_apply_edit` снимает BLOCK у соседа
  (`testSiblingBlockMapping`).
- **Сборка.** `EditState+Axis.swift` остаётся в списках CMake
  (`bred4_mac`/`bred4_add_test_mac`).

## 3. Что осталось (M4–M8)

1. **M4 — clipboard** (следующий): `copy`/`cut`/`paste(_bytes)` через
   env `clip_get/set`; **P3** декодер internal→String (escape→U+FFFD,
   EOL→LF); упаковка NSPasteboard (`vscode-editor-data`, column) за
   `clip_get/set`; удалить `selectedText`/`blockText`/
   `blockPasteText`/`columnPasteText`/`overwritePasteStream`/
   `pasteSegments`, `axisApply`/`axisRowInsertSpan` и `forceCell`.
   Оракул: clipboard/column/block-paste, `debugCopyText`/`debugPaste`.
2. **M5 — split/остатки:** split → `brd_edit_copy_view_from`;
   `brd_edit_wrap_note` для composition/replace.
3. **M6 — persist/dirty/wrap:** capture/restore persist, `HAS_SOURCE`,
   reload-анкоры, `goto_line`; dirty → `brd_edit_dirty` +
   `brd_doc_mark_saved`; wrap toggle/sync/scan → core.
4. **M7 — find:** `FindController` → `brd_edit_find`/`_live`/`_state`/
   `_hit`/`_clear`; replace остаётся платформенным.
5. **M8 — уборка:** мёртвые `wrapLayout`/`wrapDocId`/`wrapScanDone`,
   OOM-hook, Release + strict perf + ASan, живая приёмка.

## 4. Проверки

```
./build.sh Debug
ctest --test-dir build -LE perf --output-on-failure
./build/test_edit_mac && ./build/test_view_mac && ./build/test_find_mac
./build/test_monkey_mac
ctest --test-dir build -R test_perf_mac_strict
```

Ожидаемо: `ctest -LE perf` 55/55; `test_edit_state` 164/164;
`test_edit_mac` all ok; monkey all ok; strict perf passed.

## 5. Файлы

- Ядро: `src/core/brd_edit_state.{c,h}` (P1, wrap-ноты, undo-span),
  `tests/test_edit_state.c`.
- Mac: `EditState+Block.swift` (селекция/navigation + clipboard-хелперы),
  `EditState+Axis.swift` (только clipboard-хелперы),
  `EditState+Editing.swift`, `EditState+Movement.swift`,
  `EditState+History.swift`, `EditState+Composition.swift`,
  `EditState.swift`, `AppController.swift`, `EditView.swift`.
- Тесты: `tests/test_edit_mac.swift`, `tests/test_view_mac.swift`,
  `tests/test_monkey_mac.swift`.
- Memo: `memo/log-macos.md` (M2 tails + M3). Факты T5.3 — после M8.
