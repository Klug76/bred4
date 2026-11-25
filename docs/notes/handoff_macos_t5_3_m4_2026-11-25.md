# Handoff: T5.3 M4 mac — clipboard на core — 25.11.2026

Состояние `main` — `30a1b1a`. **M4 закрыт**: copy/cut/paste идут через
core-движок, платформа держит только бэкенд буфера (NSPasteboard) и
P3-декодер; Swift-движки вставки/копирования удалены, `forceCell`,
`EditState+Axis.swift` и clipboard-хелперы `Block.swift` убраны.
Дальше — **M5 (split/остатки fan-out)**, затем M6–M8. План среза:
`plan_macos_t5_3_m4_2026-11-25.md`; аудит M3 —
`audit_macos_t5_3_m3_2026-11-25.md`.

## 1. Что сделано

### M4a — бэкенд, env, copy/cut

- `MacClipboardBackend` (external UTF-8 + column) в `EditState.swift`;
  `clipboardBackend` — `nil` у headless-состояний.
- Env `clip_get`/`clip_set` (malloc-буфер, core освобождает `free()`),
  `writeClipboard`, P3-декодер `externalClipBytes` (escape
  `U+DC00..DCFF` → U+FFFD, `\r`/`\r\n` → `\n`).
- `SystemClipboard` (NSPasteboard + `vscode-editor-data` JSON) в
  `EditState+Clipboard.swift`; `MacSession` ставит бэкенд.
- `copy()`/`cut()`/`selectedText()`; `EditView.performCopy/Cut` — на
  core; `writePasteboard` удалён.

### M4b — paste

- `pasteText(_:column:forceFull:)` → `brd_edit_paste_bytes`;
  `paste(plain:)` → `brd_edit_paste`; `performPaste`/`debugPaste` — на
  core/env.
- Удалены `pasteSegments`, `overwritePasteStream`, `pasteCellsFrom`,
  `extendEof`, `columnPasteText`, `columnInsert`, `blockPasteText`,
  `insertPasteBlock`.
- Пустой клип без выделения: core возвращает `true` (no-op), платформа
  — `false` (`hadSelection || !bytes.isEmpty`).

### M4c — чистка

- Удалены `EditState+Axis.swift` (обе записи CMake; CRLF сохранён),
  `BlockSpan`/`blockRowSpan`/`blockBuildSpans`/`applySpansRaw`/
  `blockPasteFull`/`blockApplySpans`/`blockSpaces`/`blockDelete`,
  `pasteRowsBlob`/`columnInsertPos`, параметр `forceCell`.
- `isBlockAxis`/`hasBlockSelection` — алиасы в `Block.swift`;
  `blockIsAxis` берётся из core.

### M4 tail — аудит

- **Блокер:** split-панель создавала `EditState` без бэкенда.
  `EditState.init(doc:dirtyState:clipboard:)`; `MacSession` передаёт
  `SystemClipboard()`, `AppController.showSplit` — бэкенд первой панели.
- Меню Paste: `MacClipboardBackend.hasClipboard()` + `EditState.canPaste`
  вместо прямого NSPasteboard.
- Герметичность: `debugInstallClipboard()` ставит один fake на панель
  (фикстуры view/monkey), швы его переиспользуют; добавлен
  `testClipboardCut`.
- `selectedText()` временно снимает `env.clip_set` (буфер не пишется);
  `emptyPasteNoop` — пустой клип без выделения/на оси даёт `false`;
  `cut()` — по `content_version`; `clip_get` защищён от OOM/>4 ГиБ;
  `vscode-editor-data` проверяет `version == 1`.
- Тесты: индент-конверсия (TABS, две записи undo), CRLF/CR-копия → LF,
  empty-paste на оси, cut через память.

## 2. Инварианты и ловушки

- **Герметичность.** Системный бэкенд стоит только у состояний из
  `MacSession`; тест-швы (`debugCopyText`/`debugPaste`/`debugCut`)
  подменяют его memory-`DebugClipboard` и ходят через env-путь.
  Headless `test_edit_mac` создаёт `EditState(doc:)` без бэкенда:
  `brd_edit_copy(out_bytes)` отдаёт байты, `cut` без бэкенда вернёт
  `false` и ничего не удалит.
- **P3.** Stream-копия core несёт EOL документа; декодер публикует LF
  (старое mac-поведение), block-строки уже склеены `clip_eol` = LF;
  escape-байты → U+FFFD.
- **Пустой клип.** `len == 0` в `clip_set` — успешный no-op (буфер не
  затирается); `pasteText` сохраняет старый контракт `false` для
  пустого клипа без выделения.
- **malloc-контракт.** буфер `clip_get` выделяется `malloc`, core
  освобождает `free()`; не заменять на Swift-allocator.
- **`selectedText()`** зовёт `brd_edit_copy(out_bytes)` — в состоянии с
  системным бэкендом это упакует буфер; в GUI используйте
  `debugCopyText` (fake) или `copy()`.
- **Индент-конверсия** — core/win-паритет (вторая запись undo); на
  mac-фикстурах не срабатывает, тестовые ожидания не менялись.
- **Column-маркер** читается/пишется через `vscode-editor-data`
  (`isBlock == true`); упаковка в `SystemClipboard`.
- **Удалённое.** `EditState+Axis.swift`, clipboard-хелперы `Block.swift`
  и `forceCell` больше не существуют — не возвращать при правках.
- **Wrap-API ядра до M6.** Инвариант из M3 в силе.

## 3. Что осталось (M5–M8)

1. **M5 — split/остатки fan-out:** split → `brd_edit_copy_view_from`;
   `brd_edit_wrap_note` для composition/replace (note-модель
   `onDocNote` → `brd_edit_apply_foreign` уже сделана в M2-tail).
2. **M6 — persist/dirty/wrap:** capture/restore persist, `HAS_SOURCE`,
   reload-анкоры, `goto_line`; dirty → `brd_edit_dirty` +
   `brd_doc_mark_saved`; wrap toggle/sync/scan → core; `h_scroll` под
   wrap — 0.
3. **M7 — find:** `FindController` → `brd_edit_find`/`_live`/`_state`/
   `_hit`/`_clear`; replace остаётся платформенным.
4. **M8 — уборка:** мёртвые `wrapLayout`/`wrapDocId`/`wrapScanDone`,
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

- `src/platform/mac/edit/EditState.swift` — протокол бэкенда,
  env-хуки, `setCaretCell` без `forceCell`.
- `src/platform/mac/edit/EditState+Clipboard.swift` — `SystemClipboard`,
  P3-декодер, `copy/cut/paste/selectedText`.
- `src/platform/mac/edit/EditState+Block.swift` — только
  селекция/navigation/алиасы.
- `src/platform/mac/edit/EditView.swift` — performCopy/Cut/Paste на core.
- `src/platform/mac/edit/EditView+Debug.swift` — `DebugClipboard` и швы.
- `src/platform/mac/app/MacSession.swift` — установка `SystemClipboard`.
- `CMakeLists.txt` — `EditState+Axis.swift` удалён.
- Memo: `memo/log-macos.md`. Факты T5.3 — после M8.
