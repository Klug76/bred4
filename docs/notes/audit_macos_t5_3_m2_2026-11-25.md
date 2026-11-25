# Аудит M2: правка и undo на BrdEditState (macOS) — 25.11.2026

Аудит реализации после `plan_macos_t5_3_m2_2026-11-25.md`. Метод: ревью
диффа M2 против ядра (`brd_edit_state.{c,h}`, `brd_history.c`), целевые
regression-тесты, полный `ctest -LE perf`, strict perf. Обнаружен и
закрыт один дефект; остальные замечания — осознанные diff'ы или долг
следующих срезов.

## 1. Итог

M2 соответствует плану: правка (`insertText`/`enter`/`tab`/`cmd`),
undo/redo и снимки выделения идут через core; Swift-машина правки
удалена; BLOCK/axis и платформенные пути (composition/replace/clipboard)
остались на месте. Найден один **major**: многобуквенный чанк
(IME commit, диктовка, autocorrect) распадался на несколько записей
undo при замене выделения и в overwrite. Исправлено, покрыто тестами.

## 2. Находки

### M2-A (major, исправлено) — чанк не сворачивался в одну запись undo

**Было.** `brd_edit_text` печатает по codepoint'ам. При
`view.has_selection` первая codepoint'а открывала range-группу
(delete selection + insert) и закрывала её, а последующие символы шли
отдельными typing-записями; в overwrite соседние `brd_doc_overwrite_cp`
не коалесцируются. Итог: `insertText("ABC")` поверх выделения давал две
записи (undo возвращал `A world`, а не `hello world`), overwrite
`"XY"` — две (`aXcdef` после одного undo). Старый mac коммитил чанк
одной записью (`openReplaceGroup`/`openGroup`).

**Исправление.** `insertText` при `(has_selection || overwrite)`,
`> 1` скаляре и хотя бы одном «действенном» скаляре оборачивает
`brd_edit_text` в `brd_doc_begin_group_pre`/`brd_doc_end_group` с
`captureSnapshot()` (core-layout). Вложенные группы ядра поддерживаются
(`group_depth`), внешняя закрывается одна. Чанк без изменяемых символов
группу не открывает и не сеет предыдущий набор.
`src/platform/mac/edit/EditState+Editing.swift:11-42`.

**Тесты.** `testChunkEdits` (5 кейсов): замена выделения чанком (одна
запись, выделение восстанавливается), overwrite-чанк, vspace-чанк,
чанк с переводом строки поверх выделения, раздельные overwrite-шаги
остаются раздельными. Плюс block word-delete в `testWordDelete`.
`testSelectionReplace`/`testTypingAndUndo` не изменились.

### M2-B (minor, принято) — Bool у no-op delete

`backspace` в (0,0) и `deleteForward` в конце документа теперь
возвращают core-`true` (раньше `false`). На GUI влияет только на
`afterCommand`/repaint; тестами не зафиксировано. Политика ядра
сознательная (win W1: false = сбой). Оставляем; при появлении UI-гейта
на `changed` — вернуться.

### M2-C (minor, принято) — word-delete при BLOCK/axis

`Option+Delete` при активном BLOCK сбрасывает блок и удаляет слово от
активного угла (win parity, решение автора). Зафиксировано тестом
`testWordDelete` («word delete drops the block»).

### M2-D (minor, принято) — block Tab до M3

Потоковый Tab уже по семантике ядра (indent-mode), block Tab остался
Swift и по-прежнему вставляет пробелы. Временная несогласованность
закрывается в M3 переносом block-машины.

### M2-E (minor, принято) — возврат при частичном OOM

`insertText`/`insertTab` возвращают `ok && content_version != before`:
частично применённая правка с последующим отказом вернёт `false`, хотя
документ изменился. Только OOM-путь, старый mac в этом месте вёл себя
так же непоследовательно.

### M2-F (info) — двойной `finishCaret` в GUI

`EditView.afterCommand` после core-правки снова зовёт
`state.finishCaret` (нужен ради `syncWrap`/`pullScroll`/статуса).
Core уже сделал clamp/reveal/seal; повтор идемпотентен. Уборка — M8.

### M2-G (info) — `onEdit` и `onDocNote`

`handleCoreNote` пошагово зовёт `onEdit` (split-синхронизация жива),
`onDocNote` пока никем не заполнен. Замена на
`on_doc_note` → `brd_edit_apply_foreign` — M5.

### M2-H (info) — платформенные пути

`selectMatch`/`goToDiagnostic` (M7), replace/replaceMatches (M5),
composition и Clipboard (M4) осознанно остались на doc-API + P0 +
`noteEdit`; новых прямых правок вне этих путей нет.

## 3. Проверено без замечаний

- **P0.** Core-layout снимков подтверждён `EditState.SelSnapRoundTrip`;
  block-undo, composition-cancel и sibling-undo зелёные.
- **Мост.** Цепочка `note->steps` обходится целиком; dirty
  пересчитывается, `wrapScanDone` гасится, sibling применяет каждый шаг.
- **Wrap.** Core-правка реально меняет `view.wrap_state` (mac-layout);
  `testWrapEdits`/`testWrapScan` зелёные, фоновый скан взводится.
- **Seal/coalescing.** Набор и Enter коалесцируются, idle-seal через
  `brd_edit_tick` работает (`testTypingAndUndo`, `testAutoindent`).
- **Viewport.** `coreViewportNow()` не ломает headless-тесты.
- **Производительность.** strict perf: typing 6.09 мс, caret_move 0.02,
  paste_64k 14.02, typing_undo 6.37, lex 215.7; бюджеты с запасом.

## 4. Гейт аудита

`./build.sh Debug` без предупреждений; `ctest -LE perf` 55/55;
`test_edit_mac` 39 кейсов all ok (добавлены `testChunkEdits` и кейс
block word-delete в `testWordDelete`); `test_monkey_mac` all ok;
`test_perf_mac_strict` passed.

## 5. Рекомендации

- **M3:** block Tab/typing/delete/axis → core (закрывает M2-D);
  P1 `BLOCK_PAGE_UP/DOWN`; решить P7 (`setCaretCell(forceCell:)`).
- **M4:** clipboard-движки; M5: `onDocNote` вместо `onEdit`; M7:
  find/replace/`selectMatch`/`goToDiagnostic`.
- **M8:** повторный `finishCaret` в `afterCommand`, мёртвые поля
  (`onEdit`, `wrapLayout`, `wrapDocId`, `wrapScanDone`, `blockStarted`).
