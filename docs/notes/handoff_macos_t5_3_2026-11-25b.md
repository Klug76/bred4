# Handoff: T5.3 mac — состояние после M8 (T5.3 закрыт) — 26.11.2026

Сводный срез сессии: M2-аудит, M3 (block/axis), M4 (clipboard),
M5 (split/wrap-нота), M6 (dirty/wrap/persist), M7 (find) и M8
(уборка/диагностика/гейты). Состояние `main` — после коммита
M8-документов, дерево чистое. **M0–M8 закрыты**: весь mac-слой правки
работает на общем `BrdEditState`; живая приёмка пройдена ограниченным
CUA-smoke (`flo exit: 0 live blocks`, wrap/split/sibling/dirty-флоу).
Дальше — Windows-прогон `gate.bat` (общее ядро менялось) и кандидаты
T5.4; итог — `handoff_macos_t5_3_final_2026-11-26.md`. Срезовые детали:
`handoff_macos_t5_3_2026-11-25.md` (M0/M1),
`handoff_macos_t5_3_m2_2026-11-25.md` (M2),
`handoff_macos_t5_3_m3_2026-11-25.md` (M3),
`handoff_macos_t5_3_m4_2026-11-25.md` (M4),
`handoff_macos_t5_3_m5_2026-11-25.md` (M5),
`handoff_macos_t5_3_m6_2026-11-25.md` (M6),
`handoff_macos_t5_3_m7_2026-11-26.md` (M7),
`handoff_macos_t5_3_final_2026-11-26.md` (итог); планы
`plan_macos_t5_3_2026-11-25.md`, `..._m2/m3/m4/m5/m6_2026-11-25.md`,
`plan_macos_t5_3_m7/m8_2026-11-26.md`; аудиты
`audit_macos_t5_3_m2/m3/m4_2026-11-25.md`,
`audit_plan_macos_t5_3_m7/m8_2026-11-26.md`.

## 1. Что закрыто

- **M2 — правка/undo.** `brd_edit_text/enter/tab/cmd`, undo/redo и
  P0-снимки на core; Swift-машина правки удалена. Хвост аудита:
  note-модель fan-out (`onDocNote` → `applyForeignNote` →
  `brd_edit_apply_foreign`, `onEdit` удалён), core-фиксы wrap-нот
  транзакции и undo-span для многострочных групп, чанк в одну запись
  undo.
- **M3 — block/axis.** Выбор/навигация (`brd_edit_begin/extend/drop_block`,
  `BLOCK_*`, `BLOCK_PAGE_*`), block/axis-правка на core; `blockStarted`,
  `EditState+Axis.swift` (как машина) и блок-правка `Block.swift`
  удалены. Хвост аудита: `brd_edit_block_insert` (целый payload в BLOCK),
  каретка block insert/delete на активной строке, Enter-через-`dropBlock`
  под vspace, no-op-возвраты `backspace`/`deleteForward`, `blockIsAxis`
  из core.
- **M4 — clipboard.** `copy`/`cut`/`paste` через core + env
  `clip_get/clip_set`; `SystemClipboard` (NSPasteboard +
  `vscode-editor-data`) в `MacSession` и в split-панели (бэкенд
  наследуется от первой); P3-декодер; memory-fake для тест-швов.
  Удалены все paste/copy-движки, `forceCell`,
  `EditState+Axis.swift` (файл целиком) и clipboard-хелперы
  `Block.swift`. Хвост аудита: `EditState.init(clipboard:)`,
  `canPaste`/`hasClipboard()` для меню, `debugInstallClipboard()` в
  фикстурах (один fake на панель), `selectedText` не пишет буфер,
  `emptyPasteNoop` для пустого клипа/оси, `cut` по
  `content_version`, защита `clip_get` от OOM/размера, проверка
  версии vscode-JSON.
- **M5 — split/wrap-нота.** Вторая панель стартует с вида первой через
  `brd_edit_copy_view_from` (win-паритет): `EditState.copyViewFrom` +
  вызов в `showSplit` после раскладки. Платформенный Swift-порт
  wrap-ноты удалён: `noteEdit` зовёт `brd_edit_wrap_note`; `noteEdit`
  остаётся мостом для doc-API-правок (composition/replace). Тесты
  `testSplitCopy`/`testCompositionWrap`, monkey split-риг стартует с
  копии вида.
- **M6 — dirty/wrap/persist.** Dirty — computed
  `brd_edit_dirty(doc, false)` (маркер в документе ставит
  `brd_doc_mark_saved` после успешной записи); до первого save undo к
  загрузке остаётся dirty (win), после save undo к точке сохранения
  тоже dirty (`content_version` монотонен). Wrap-раскладка, анкор и скан —
  core; платформенные поля удалены, `measureViewport` остался ради
  extents до кадра. Persist/MRU — core capture/restore с `HAS_SOURCE`
  (opts из сессии); под wrap хранится логическая строка верха и
  `h_scroll = 0`, wrapped restore прибивает каретку к верху.
- **M7 — find/diagnostics.** `FindController.find` — `brd_edit_find`
  (edge/wrap-проход удалён), `current` computed из кэш-хита,
  `collect` — `brd_find_collect_capped` (кап 20000, `total` полный).
  `findClear` — при любой смене query/flags/range. `goToDiagnostic` —
  core-команда `NEXT/PREV_ERROR` (bool, select+reveal+finish);
  replace остаётся платформенным.
- **M8 — уборка/диагностика/гейты.** `DocumentDirty`/`noteSaved`/
  `refreshDirty` снесены (dirty — маркер документа), `setVspace` → core,
  `clampToDocument` удалён, мёртвые члены/алиасы сведены;
  `MacSession.makePaneState()` (обе панели с бэкендом буфера);
  `MacLog` — OOM-хук (`brd_oom_set_hook`) и `flo exit: N live blocks`
  при закрытии сессии (`exitReport`); Release/ASan/`leaks`-гейты;
  `ARCHITECTURE.md` и факты переписаны, журнал ротирован. Живая
  приёмка (CUA-smoke): wrap/split/синхронизация/dirty-флоу и
  `flo exit: 0` — ок; чистое закрытие переведено на `.notice`.

## 2. Инварианты и ловушки

- **Fan-out — только нотами.** Core шлёт одну `BrdEditNote` на
  транзакцию; `brd_edit_apply_foreign` применяет `note->wrap` и цепочку
  точек сам (clamp один раз). Не разбирать `note->steps` поштучно.
  `onEdit` не существует.
- **P0-снимки** — `captureSnapshot()` (core-layout); им пользуются
  `openGroup`/`openReplaceGroup`, block/clipboard post-снимки.
- **BLOCK-чанк.** `insertText` при BLOCK идёт в
  `brd_edit_block_insert` (весь payload одной правкой), а не в
  `brd_edit_text` по codepoint'ам. Иначе первый символ заменяет
  прямоугольник и снимает блок.
- **Каретка block-правки** — активная строка, `c0 + payload cells`
  (insert) / `c0` (delete); `insertNewline` снимает прямоугольник
  платформенным `dropBlock` (vspace-клетка), ось — core.
- **Tab/Home.** Tab — indent-mode ядра (в AUTO без отступов литеральный
  `\t`); Home схлопывает BLOCK в ось только при `blk_r0 < blk_r1`.
  Осознанный core-паритет, тесты обновлены.
- **Clipboard.** Hermetic: системный бэкенд у `MacSession` и у
  split-панели (наследуется от первой); фикстуры view/monkey ставят
  один `DebugClipboard` через `debugInstallClipboard()`; headless
  `EditState(doc:)` — без бэкенда (copy отдаёт байты, cut вернёт
  `false`). `clip_get` выделяет `malloc`, core освобождает `free()`;
  при OOM/размере >4 ГиБ — `false`. Пустой клип без выделения и на
  zero-width оси — `false` (`emptyPasteNoop`), с прямоугольником —
  удаление. `selectedText()` временно снимает `env.clip_set` и буфер не
  трогает; `cut()` возвращает `content_version`-результат; меню Paste
  спрашивает `canPaste`/`hasClipboard()`, а не NSPasteboard.
- **P3.** Stream-копия core несёт EOL документа; декодер публикует LF
  (escape `U+DC00..DCFF` → U+FFFD). Block-строки склеены `clip_eol` = LF
  (M0).
- **Две конвенции viewport.** Раскладка (`set_wrap`/`wrap_sync`) —
  `wrapViewport` (floor); reveal/scan/finish — `coreViewport`
  (floor+1). `view.wrap_state` и layout теперь всегда core-овские.
- **`measureViewport`** после `syncWrap` не удалять: ядро меряет
  строки лениво на paint, а `totalRows`/скроллбары читаются до кадра.
- **Persist под wrap** хранит логическую строку верха и `h_scroll=0`;
  wrapped restore прибивает каретку к верху (win-контракт), сохранённый
  `v_scroll` не используется.
- **Seal.** Core-правка армит seal; таймер `EditView` зовёт `tick()` +
  `sealUndo()`; прямой `brd_doc_undo_seal` — для платформенных путей.
- **Composition/replace** — на doc-API + core-снимки + `noteEdit`
  (синтезирует ноту); `cancelMarkedText` зовёт core-undo. Wrap-часть
  `noteEdit` — `brd_edit_wrap_note` + перевзвод платформенного
  `wrapScanDone`; Swift-порт не возвращать.
- **Split.** Копия вида — только после реальной раскладки (иначе clamp
  по width=1 обнулит scroll); `brd_view_assign(keep_display=true)`
  сохраняет dst `wrap_state` — не подменять его указателем src.
- **P7/P1 закрыты.** `forceCell` и `BLOCK_PAGE` отсутствуют/в core;
  `EditState+Axis.swift` удалён — не возвращать.
- **Find-кэш.** `brd_edit_find_hit` свеж только по версии документа:
  смена query/flags/range обязана звать `brd_edit_find_clear`, иначе
  старт/ранг считаются от чужого хита. `out_count` capped-collect —
  сохранённые, `out_total` — полное число.
- **Сборка.** Правка C-заголовков не пересобирает Swift-`.o` — удалять
  `build/CMakeFiles/**/*.swift.o` после изменений
  `BrdEditState`/`BrdFindMatch`.

## 3. Что осталось (после T5.3)

1. **Windows-прогон (обязателен):** общее ядро менялось (`max_scroll_h`
   BLOCK без vspace, wrap-запись undo/redo многострочной группы,
   wrap-запись ноты транзакции, каретка block delete/replace на активной
   строке). `MSYS_NO_PATHCONV=1 cmd /c gate.bat`; подозреваемые кейсы —
   `test_edit_win32` Block*/Axis*/Wrap*Undo*, monkey block/split.
2. **Живая приёмка бандла** — только с разрешения автора (чек-лист в
   `handoff_macos_t5_3_final_2026-11-26.md`).
3. **Кандидаты T5.4:** upstream `setCaretCell`-фолбэка в core, общий
   clipboard-хелпер P3, `BRED4_ASAN` для не-MSVC, зависимость
   Swift-`.o` от core-заголовков, `canCopy` в core.

## 4. Проверки

```
./build.sh Debug
ctest --test-dir build -LE perf --output-on-failure
./build/test_edit_mac && ./build/test_view_mac && ./build/test_find_mac
./build/test_monkey_mac
ctest --test-dir build -R test_perf_mac_strict
```

Ожидаемо: `ctest -LE perf` 55/55; `test_edit_state` 164/164;
`test_edit_mac` (41 кейс), `test_view_mac`, `test_find_mac`,
`test_session_mac`, `test_render_mac`, `test_monkey_mac` — all ok;
strict perf: typing ~6.1 мс, caret_move 0.02, paste_64k ~14, lex ~215
(Debug). Живая приёмка — в M8, по разрешению автора.

## 5. Файлы текущего состояния

- **Ядро:** `src/core/brd_edit_state.{c,h}` (P0, ноты, wrap-записи,
  undo-span, `brd_edit_block_insert`, P1), `tests/test_edit_state.c`.
- **Mac:** `EditState.swift` (core-указатель, env, бэкенд буфера,
  `copyViewFrom`), `EditState+Editing.swift`, `EditState+Movement.swift`,
  `EditState+Block.swift` (селекция/navigation/алиасы),
  `EditState+Clipboard.swift` (бэкенд, P3, copy/cut/paste),
  `EditState+History.swift` (`noteEdit`), `EditState+Composition.swift`,
  `EditState+Persist.swift` (обёртки core, `measureViewport`),
  `FindController.swift` (core-навигация, capped collect),
  `EditView.swift` (scan-цикл, persist-opts, `gotoProblem`),
  `EditView+Debug.swift`, `AppController.swift` (`showSplit`),
  `MacSession.swift` (`makePaneState`, `exitReport`), `MacLog.swift`
  (OOM-хук, `flo exit`), `main.swift`.
- **Удалены безвозвратно:** `EditState+Axis.swift`; block/axis-машина
  правки; clipboard-движки; `forceCell`; `blockStarted`; `onEdit`;
  Swift-порт wrap-ноты (`wrapNoteEdit`/`wrapReconcile`/
  `applyWrapEdit`/`seriesField`); платформенные `wrapLayout`/
  `wrapDocId`/`wrapScanDone` и wrap-anchor хелперы; платформенный
  `selectMatch` и собственная find-навигация; `DocumentDirty`/
  `savedOnce`/`noteSaved`/`refreshDirty`; `clampToDocument`,
  `axisEnd`/`axisHome`, `openReplaceGroup`, `blockAnchor*`,
  `debugTotalRows`, `ensureVisible`, `documentPointer`.
- **Тесты:** `test_edit_mac`, `test_view_mac`, `test_find_mac`,
  `test_session_mac`, `test_render_mac`, `test_monkey_mac`,
  `test_perf_mac`.
- **Memo:** `memo/log-macos.md` (M8; M2-аудит…M7 —
  `archive/memo-log-macos-2026-11-26.md`); факты T5.3 —
  `memo/facts-macos.md`, `memo/facts-common.md`.
