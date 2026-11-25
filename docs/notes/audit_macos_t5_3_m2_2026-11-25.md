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
остались на месте. Найден один **major** в реализации (M2-A) и четыре
дефекта повторного аудита (M2-I…M2-L): пошаговый fan-out дублировал
цепочку шагов, `note->wrap` не использовался, а сам core отдавал
соседям неполный wrap-рекорд транзакции и неполный net-рекорд undo для
многострочных групп. Всё исправлено и покрыто тестами.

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

### M2-I (blocker, исправлено) — пошаговый `onEdit` дублировал цепочку

**Было.** `handleCoreNote` проходил `note->steps` и на каждый узел звал
`onEdit`; `applyForeignEdit` копировал узел вместе с `next`, а
`brd_view_apply_edit`/`apply_edit_point` сами идут по цепочке. Для ноты
«удаление выделения + вставка» сосед получал цепочку дважды, а
`clampToDocument` применялся на каждом шаге (контракт `BrdEditInfo.next`
запрещает clamp до конца цепочки). Тесты проходили случайно: в
`testAutoindent` точка соседа совпадала с местом вставки.

**Исправление.** Fan-out переведён на note-модель: `handleCoreNote`
отдаёт `onDocNote` целиком, AppController зовёт
`EditState.applyForeignNote` → `brd_edit_apply_foreign` (wrap-нота,
цепочка точек, один clamp, goal, brackets). `noteEdit` платформенных
путей синтезирует `BrdEditNote` из одного шага и идёт тем же путём.
`onEdit`/`applyForeignEdit` удалены (это часть M5, сделанная раньше).
Тесты `testSiblingSync` (добавлены замена выделения чанком и wrap-undo
сценарий), `testSiblingBlockMapping`, `testAutoindent`, monkey.

### M2-J (major, исправлено) — wrap-нота транзакции теряла удаление

**Было.** `es_txn_finish` клал в `BrdEditNote.wrap` только `ins_note`
(или локальный `wrap_note`), хотя редактирующая панель применяет
удаление отдельно в `es_txn_note_delete`. Сосед, начиная с
до-транзакционной раскладки, получал вставку без удаления: wrap-строки
разъезжались (тест «sibling wrap follows the chunk» давал 3 строки
вместо 2).

**Исправление.** Для платформенной транзакции `wrap` = вся цепочка
`note` (контракт `brd_doc.h`: «the steps themselves for a platform
transaction»); локальное применение к редактирующей панели не
изменилось. Core-фикс, действует и на win/tty.

### M2-K (major, исправлено) — net-запись undo не покрывала многострочные группы

**Было.** `es_undo_redo` для range-группы с `range.row0 != range.row1`
строил `es_range_ei`/`es_applied_group_ei`, которые инвалидировали
только `row0`. При равном числе строк до/после (замена 2 строк чанком
`x\ny`) вторая строка оставалась с exact-breaks от старого короткого
текста: после undo 24-символьная строка считалась одной визуальной
строкой (и у редактирующей панели тоже).

**Исправление.** Для многострочных диапазонов net-запись — span-
инвалидация `[row0 .. row0 + span + actual]` (`es_wrap_rows_ei`,
`is_line_prefix`); точное выравнивание оставлено для однострочных
диапазонов (win-тест `WrapRangeEditKeepsLayout`), число строк
досчитывает `es_wrap_note_edit`. Тест — wrap-undo сценарий в
`testSiblingSync`.

### M2-L (minor, исправлено) — возврат при частичном OOM

`insertText`/`insertTab` теперь возвращают
`doc.pointee.content_version != version` без `&& ok`: частично
применённая правка — это изменение, а control-only ввод и no-op
outdent по-прежнему дают `false`.

### M2-M (minor, принято) — BLOCK-снимки и `blockStarted`

Core-layout снимка восстанавливает `caret_cell` блока, но не
`caret_voff` (для BLOCK он не используется) и не платформенный
`blockStarted`; `applyForeignNote` синхронизирует флаг из `sel_mode`.
Добавлен vspace-block-undo тест (`testBlock`). Флаг удаляется в M3.

### M2-N (info) — порядок уведомления undo и частота note

Core уведомляет undo до восстановления выделения: `paneNoteEdited`
успевает обновить статус активной панели по старой каретки — один
кадр, как и до M2. `brd_edit_text` шлёт ноту на codepoint; AppController
крутит view-цикл на каждую — цена измерена strict perf (typing 6.09 мс),
приемлемо.

### M2-O (info) — wrap-API ядра и composition

Инвариант «не звать `brd_edit_wrap_sync`/`set_wrap`/`restore_*`/
`snap_col`/`swap_doc`, пока `view.wrap_state` — mac-layout» остаётся до
M6 (ширина у core `vp.cells`, у mac `max(16, cells)`). Fallback'и
composition (`commitMarkedText`/`replaceText` → `insertText`) теперь
идут core-путём; их семантику покрывают `testComposition`,
`testCompositionEdges`, `testReplacementRange` в общем гейте.

## 3. Проверено без замечаний

- **P0.** Core-layout снимков подтверждён `EditState.SelSnapRoundTrip`;
  block-undo, composition-cancel и sibling-undo зелёные.
- **Мост.** Цепочка `note->steps` применяется соседом один раз
  (`brd_edit_apply_foreign`), dirty пересчитывается, `wrapScanDone`
  гасится.
- **Wrap.** Core-правка реально меняет `view.wrap_state` (mac-layout);
  `testWrapEdits`/`testWrapScan` зелёные, фоновый скан взводится;
  wrap-нота транзакции и net-запись undo покрывают удаление и все
  затронутые строки (M2-J/M2-K).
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
  P1 `BLOCK_PAGE_UP/DOWN`; решить P7 (`setCaretCell(forceCell:)`);
  удалить `blockStarted` (флаг больше не нужен core-машине).
- **M4:** clipboard-движки; M5: остатки fan-out (split →
  `brd_edit_copy_view_from`, `brd_edit_wrap_note` для composition/
  replace); M7: find/replace/`selectMatch`/`goToDiagnostic`.
- **M8:** повторный `finishCaret` в `afterCommand`, мёртвые поля
  (`wrapLayout`, `wrapDocId`, `wrapScanDone`, `blockStarted`).
