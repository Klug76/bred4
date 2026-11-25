# Handoff: T5.3 M6 mac — dirty, wrap и persist на core — 25.11.2026

Состояние `main` — `95f8ce9` плюс коммит M6-документов. **M6 закрыт:**
dirty считается core-предикатом, wrap-раскладка и скан полностью
принадлежат ядру, persist/MRU-снимок идёт через
`brd_edit_capture_persist`/`restore_persist` с `HAS_SOURCE`. Дальше —
**M7 (find)**, затем M8. План среза:
`plan_macos_t5_3_m6_2026-11-25.md`.

## 1. Что сделано

### M6a — dirty

- `EditState.dirty` — computed `brd_edit_dirty(doc, savedOnce)`;
  `DocumentDirty.dirty` и `refreshDirty()` удалены; `noteSaved()` →
  `savedOnce = true` + `brd_doc_mark_saved`.
- `testDirty`/`testFind` обновлены под win-правило; monkey больше не
  требует clean после undo без save.
- Уточнение: undo после save к точке сохранения остаётся dirty
  (`content_version` монотонен). Диф от старого mac только до первого
  save: undo к загруженным байтам больше не очищает dirty.

### M6b — wrap

- Удалены `wrapLayout`/`wrapDocId`/`wrapScanDone` и `brd_wrap_destroy`
  в `deinit`; `wrapEnabled`/`wrapLayout` — computed над `view` и
  `brd_edit_wrap(core)`.
- `setWrap`/`syncWrap`/`wrapScanStep`/`wrapScanPending` — обёртки
  `brd_edit_set_wrap`/`brd_edit_wrap_sync`/`brd_edit_scan_step`/
  `brd_edit_wrap_scan_pending`; раскладка — `wrapViewport` (floor),
  reveal/scan/finish — `coreViewport` (floor+1).
- `EditView.stepScans`: один core-цикл (wrap+max); платформенные
  `captureWrapTopAnchor`/`applyWrapTopAnchor` и отдельный max-cells-
  скан удалены.
- `measureViewport` оставлен: core меряет лениво на paint, а
  `totalRows`/скроллбары читаются до кадра.
- `handleCoreNote`/`applyForeignNote`/`noteEdit` больше не трогают
  платформенный scan-флаг.

### M6c — persist

- `capturePersist(diskOpts:)` → `brd_edit_capture_persist`;
  `restorePersist` → `brd_edit_restore_persist` с wrap-viewport
  (floor), затем `finishCaret` (floor+1).
- `EditView.capturePersist` собирает `BrdSaveOpts` из сессии
  (encoding/eol/bom) — MRU-снимок несёт `HAS_SOURCE`.
- Под wrap persist хранит логическую строку верха и `h_scroll = 0`;
  wrapped restore прибивает каретку к верху (win-контракт).
- `testWrapPersistence` обновлён; `testPersistSource` в
  `test_view_mac` проверяет source-анкор и restore.
- `goto_line` и reload-анкоры на mac отсутствуют (нет UI) — N/A.

## 2. Инварианты и ловушки

- **Две конвенции viewport.** `set_wrap`/`wrap_sync` —
  `wrapViewport` (floor); reveal/scan/finish — `coreViewport`
  (floor+1). Ошибка сдвигает раскладку на клетку.
- **`measureViewport`** после `syncWrap` не удалять: core меряет
  строки лениво, а extents читаются до следующего кадра.
- **Persist — только после wrap.** Core-restore под wrap зовёт
  `brd_edit_wrap_sync` и владеет `view.wrap_state`; перенос persist
  раньше wrap создал бы два layout'а.
- **Dirty.** После save undo к точке сохранения остаётся dirty —
  `content_version` монотонен. До первого save undo к загрузке тоже
  dirty (win). Не «чинить» обратно на `hist.pos`.
- **Wrap-нота.** `noteEdit` — мост doc-API-правок; его wrap-часть —
  `brd_edit_wrap_note`. `wrap_scan_idle` теперь единственный
  scan-флаг (платформенного нет).
- **`setVspace`** пока платформенный дубль core — кандидат в M8.
- **Сборка.** Правка C-заголовков не пересобирает Swift-`.o` — удалять
  `build/CMakeFiles/**/*.swift.o` после изменений структуры
  `BrdEditState`/`BrdFindMatch`.

## 3. Что осталось (M7–M8)

1. **M7 — find (следующий):** `FindController` → `brd_edit_find`/
   `_live`/`_state`/`_hit`/`_clear`, `selectMatch`/`goToDiagnostic` →
   core; replace остаётся платформенным (doc-API + P0 +
   `brd_edit_wrap_note`); подсветка — `brd_find_collect_capped`.
2. **M8 — уборка:** мёртвые поля/функции, `setVspace` → core,
   OOM-hook (`brd_oom_set_hook`), Release + strict perf + ASan, живая
   приёмка бандла (только с разрешения автора).

## 4. Проверки

```
./build.sh Debug
ctest --test-dir build -LE perf --output-on-failure
./build/test_edit_mac && ./build/test_view_mac && ./build/test_find_mac
./build/test_monkey_mac
ctest --test-dir build -R test_perf_mac_strict
```

Ожидаемо: `ctest -LE perf` 55/55; `test_edit_state` 164/164;
`test_edit_mac` 41 кейс all ok; `test_view_mac`, `test_find_mac`,
`test_session_mac`, `test_render_mac`, `test_monkey_mac` all ok;
strict perf passed.

## 5. Файлы

- **Ядро:** `src/core/brd_edit_state.{c,h}` (wrap/persist/dirty —
  без изменений в M6), `tests/test_edit_state.c`.
- **Mac:** `EditState.swift` (computed dirty/wrap, deinit),
  `EditState+Persist.swift` (обёртки core, `measureViewport`),
  `EditState+History.swift` (`noteEdit`), `EditState+Composition.swift`
  (без `refreshDirty`), `EditView.swift` (scan-цикл, persist-opts).
- **Тесты:** `tests/test_edit_mac.swift` (`testDirty`,
  `testWrapPersistence`), `tests/test_view_mac.swift`
  (`testPersistSource`), `tests/test_find_mac.swift`,
  `tests/test_monkey_mac.swift`.
- **Memo:** `memo/log-macos.md` (M6). Факты T5.3 — после M8.
