# Handoff: T5.3 M5 mac — split и wrap-нота на core — 25.11.2026

Состояние `main` — `1f1e40e` + коммит M5-документов. **M5 закрыт:**
вторая панель split стартует с вида первой через
`brd_edit_copy_view_from` (win-паритет), composition/replace
обновляют wrap-раскладку через `brd_edit_wrap_note`; Swift-порт
wrap-ноты удалён. Дальше — **M6 (persist/dirty/wrap)**, затем M7–M8.
План среза: `plan_macos_t5_3_m5_2026-11-25.md`; аудит M4 —
`audit_macos_t5_3_m4_2026-11-25.md`.

## 1. Что сделано

### M5a — wrap-нота на core

- `noteEdit` (`EditState+History.swift`) зовёт
  `brd_edit_wrap_note(core, &ei)`, затем перевзводит платформенный
  `wrapScanDone`; `refreshDirty` и синтез `BrdEditNote` для fan-out
  без изменений.
- Удалён Swift-порт `wrapNoteEdit`/`wrapReconcile`/`applyWrapEdit`/
  `seriesField` (`EditState+Persist.swift`, 112 строк).
- `noteEdit` остаётся платформенным мостом: core не публикует ноты для
  правок через doc-API (composition/replace), win держит тот же шов
  (`notify_doc_changed`).
- Тесты: composition под wrap — `totalRows` растёт, cancel
  восстанавливает; replace под wrap — рост и undo-восстановление
  (`testCompositionWrap`).

### M5b — split

- `EditState.copyViewFrom(_:rows:cells:)` —
  `brd_edit_copy_view_from` с `coreViewport` (floor+1,
  win `win_edit_viewport`-паритет).
- `AppController.showSplit`: после `attach` + `adjustSubviews`/
  `setPosition` копирует вид первой панели и зовёт
  `refreshAfterForeignEdit` (syncWrap, clamp, pull scroll, repaint).
  Вторая панель получает caret/selection/scroll/анкоры/reload-анкоры;
  display-флаги, overwrite, `vspace` и собственный wrap-layout
  остаются за dst (`brd_view_assign(..., keep_display=true)`).
- Тесты `testSplitCopy`: stream-выделение + scroll + анкоры + goal;
  display-флаги/overwrite не копируются; панели независимы;
  BLOCK-выделение; wrap-вид с собственным layout. Monkey split-риг
  стартует вторую панель с вида первой.

## 2. Инварианты и ловушки

- **Split-copy — только после раскладки.** `brd_edit_copy_view_from`
  клэмпит scroll по viewport; вызов до `attach`/`adjustSubviews`
  посчитает width=1 и обнулит позицию.
- **Чужой layout.** Копия view не должна подменять `wrap_state` dst
  указателем src: `brd_view_assign` с `keep_display=true` обязателен
  (src владеет и уничтожит свой layout).
- **Wrap-нота.** `brd_edit_wrap_note` работает с `view.wrap_state`;
  mac-layout подходит. Core-флаг `wrap_scan_idle` и платформенный
  `wrapScanDone` независимы — после core-ноты платформа обязана
  перевзвести свой.
- **`noteEdit` не удалён.** Это мост для doc-API-правок; core-команды
  публикуют ноты сами. Не дублировать wrap-порт обратно.
- **Fan-out — только нотами** (M2): `onDocNote` → `applyForeignNote` →
  `brd_edit_apply_foreign`, одну ноту на транзакцию.
- **Wrap-API ядра до M6.** Не звать `brd_edit_wrap_sync`/`set_wrap`/
  `restore_*`/`snap_col`/`swap_doc`, пока `view.wrap_state` — mac-layout:
  у core ширина `vp.cells`, у mac `max(16, cells)`.
- **Сборка.** Правка C-заголовков не пересобирает Swift-`.o` — удалять
  `build/CMakeFiles/**/*.swift.o` после изменений структуры
  `BrdEditState`/`BrdFindMatch`.
- **История.** M5a/M5b закоммичены в `b1400ab` («Give every pane a
  clipboard backend…») параллельной сессией аудита M4; содержимое
  проверено, отдельного M5-коммита кода нет.

## 3. Что осталось (M6–M8)

1. **M6 — persist/dirty/wrap:** `capturePersist`/`restorePersist` →
   `brd_edit_capture_persist`/`restore_persist` (+`HAS_SOURCE`,
   reload-анкоры, `goto_line`); dirty → `brd_edit_dirty(doc, saved_once)`
   + `brd_doc_mark_saved` (win-паритет — undo к точке сохранения
   станет чистым); wrap toggle/sync/scan budget → core
   (`brd_edit_set_wrap`/`wrap_sync`/`scan_step`), `h_scroll` под wrap —
   0; тогда core-овский `wrap_layout` становится единственным.
2. **M7 — find:** `FindController` → `brd_edit_find`/`_live`/`_state`/
   `_hit`/`_clear`, `selectMatch`/`goToDiagnostic` → core; replace
   остаётся платформенным (doc-API + P0 + `wrap_note`).
3. **M8 — уборка:** мёртвые `wrapLayout`/`wrapDocId`/`wrapScanDone`,
   OOM-hook на mac (`brd_oom_set_hook`), Release + strict perf + ASan,
   живая приёмка бандла (только с разрешения автора).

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

- **Ядро:** `src/core/brd_edit_state.{c,h}` (`brd_edit_wrap_note`,
  `brd_edit_copy_view_from`), `tests/test_edit_state.c`.
- **Mac:** `EditState.swift` (`copyViewFrom`),
  `EditState+History.swift` (`noteEdit`), `EditState+Persist.swift`
  (wrap-порт удалён), `AppController.swift` (`showSplit`),
  `EditView.swift` (`refreshAfterForeignEdit` — без изменений).
- **Тесты:** `tests/test_edit_mac.swift` (`testSplitCopy`,
  `testCompositionWrap`), `tests/test_monkey_mac.swift` (split-риг).
- **Memo:** `memo/log-macos.md`. Факты T5.3 — после M8.
