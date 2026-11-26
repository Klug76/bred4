# Handoff: T5.3 mac — финал (M0–M8) — 26.11.2026

Состояние `main` — после коммита M8-документов, дерево чистое.
**T5.3 закрыт:** весь mac-слой правки работает на общем `BrdEditState`,
платформа оставила себе keyboard/IME/рендер/таймеры/упаковку буфера/
меню/диалоги/FS/тест-швы. Планы и срезы — `plan_macos_t5_3_2026-11-25.md`
и `plan_..._m2…m8_2026-11-26.md`; аудиты — `audit_macos_t5_3_m2/m3/m4_*`,
`audit_plan_macos_t5_3_m7/m8_2026-11-26.md`; срезовые handoff'ы M0–M7.

## 1. Что закрыто

- **M0 — оболочка.** `BrdEditState` в бандле, env-трамплины, P0-снимки,
  `set_clip_eol(LF)`, OOM-hook отложен (закрыт в M8b).
- **M1 — caret/движение/скролл/view.** Core-команды, пиксельный hit-test
  остаётся платформенным; `setCaretCell` — Swift (мега-строчный фолбэк,
  кандидат T5.4).
- **M2 — правка/undo.** `brd_edit_text/enter/tab/cmd`, undo/redo, P0,
  note-модель fan-out (`onDocNote` → `brd_edit_apply_foreign`), wrap-ноты
  транзакций и undo-групп.
- **M3 — block/axis.** BLOCK-выбор/навигация/правка в core,
  `brd_edit_block_insert`, `BLOCK_PAGE_*`, каретка block-правки на
  активной строке.
- **M4 — clipboard.** `copy/cut/paste` через core + env; `SystemClipboard`
  (NSPasteboard + `vscode-editor-data`), P3-декодер, memory-fake; хвост
  аудита — `clipboard:` у `EditState`, `canPaste`/`hasClipboard`,
  `debugInstallClipboard`, `selectedText` не пишет буфер, `emptyPasteNoop`.
- **M5 — split/fan-out.** Вторая панель стартует с вида первой
  (`brd_edit_copy_view_from`); `noteEdit` → `brd_edit_wrap_note`, Swift-порт
  wrap-ноты удалён.
- **M6 — dirty/wrap/persist.** Dirty — core-предикат; wrap-раскладка,
  анкор и скан — core (`measureViewport` платформы — только extents до
  кадра); persist/MRU — core (`HAS_SOURCE`, логический верх под wrap,
  wrapped restore пинит каретку).
- **M7 — find/diagnostics.** `FindController` → `brd_edit_find` (select+
  reveal), capped collect, `findClear` при смене query/flags/range;
  `goToDiagnostic` → `brd_edit_cmd NEXT/PREV_ERROR`.
- **M8 — уборка/диагностика/гейты.** Dirty-маркер в документе
  (`DocumentDirty`/`noteSaved`/`refreshDirty` снесены), `setVspace` →
  core, `clampToDocument` удалён, мёртвые члены/алиасы сведены;
  `MacLog` (OOM-хук + `flo exit: N live blocks` при закрытии сессии);
  Release/ASan/`leaks`-гейты; `ARCHITECTURE.md` и факты переписаны.

## 2. Инварианты и ловушки

- **Ядро — единственный источник правды.** `EditState` — оболочка
  (`doc`, env, бэкенд буфера, viewport/часы); вся правка в
  `BrdEditState`. Не возвращать снесённое (список — в
  `memo/facts-macos.md`, пункт «Снесено в T5.3»).
- **Две конвенции viewport.** Раскладка wrap (`set_wrap`/`wrap_sync`) —
  floor; reveal/clamp/scan/finish — floor+1. `measureViewport` после
  `syncWrap` не убирать.
- **Fan-out — только нотами**, одну ноту на транзакцию;
  `brd_edit_apply_foreign` применяет `steps` и `wrap` сам (clamp один раз).
  `noteEdit` — мост doc-API-правок (composition/replace).
- **Dirty** — маркер в документе (`brd_doc_mark_saved` после успешной
  записи); `savedOnce`-зеркала больше нет. До первого save undo к
  загрузке остаётся dirty (win).
- **Find-кэш** свеж только по версии документа: смена query/flags/range
  обязана звать `brd_edit_find_clear`; `current` — computed
  `brd_edit_find_hit`; capped collect: `out_count` — сохранённые,
  `out_total` — полный счёт. F3 считает `total` полным проходом
  (win-паритет).
- **Persist под wrap** хранит логическую строку верха и `h_scroll = 0`;
  wrapped restore игнорирует `v_scroll`.
- **Clipboard.** Системный бэкенд — только у сессий (`SystemClipboard`),
  панели создаются `MacSession.makePaneState()` (наследует бэкенд);
  headless-тесты без бэкенда; `clip_get` — malloc/free; `selectedText`
  снимает `env.clip_set` на время вызова.
- **Диагностика.** `MacLog.oomSink`/`poolExitSink` подменяются в тестах;
  OOM-хук best-effort (аллокация строки), хуки не зовут ядро; закрытие
  сессии с ненулевым `exitReport.blocks` = утечка пула.
- **Сборка.** Правка umbrella/core-заголовков не пересобирает Swift-`.o`:
  `find build -name '*.swift.o' -delete`. `CMakeLists.txt`/`ARCHITECTURE.md`
  — CRLF (Serena `replace_content` + проверка `git ls-files --eol`).
- **Герметичность.** `test_hermetic`/`fs_policy_mac` — новые тесты не
  трогают NSPasteboard/NSApp/desktop-фокус/FS вне владельцев.

## 3. Гейты (замеры 26.11)

- Debug: `ctest -LE perf` 55/55; `test_edit_mac` 41 кейс; view/find/
  session/render/monkey all ok; strict perf typing 5.68/6.20 мс,
  paste_64k 12.76, lex 202.8, hscroll 9.97, vscroll 22.17.
- Release (`build/Release`): 55/55; strict perf typing 1.93 (median)/
  9.72 (worst), paste_64k 3.76, lex 66.5 (33.8 МБ/с), hscroll 3.51,
  vscroll 12.78, mega 0.02.
- ASan (`build/Asan`, C): 10/10 (edit_state, tty_app, doc, history, view,
  view_persist, wrap, save, search, sesc), `detect_leaks=0`.
- `leaks --atExit`: 0 у edit/find/session/view/render/monkey.

**Живая приёмка (26.11, разрешена автором, ограниченный CUA-smoke).**
Release-бандл на фикстуре (ASCII/кириллица/CJK/emoji): строки, номера,
EOL-маркеры, статус (`Ln/Col`, `U+XXXX`, `UTF-8`, `LF`); печать,
Right×3, Backspace и ввод `ZЖ` — текст/каретка/статус совпали; View →
Word Wrap свернул 120-символьную строку в 3 visual-строки; View → Split
дал вторую панель с вида первой, ввод синхронизировался; File → Close
с правками → sheet Save/Cancel/Don’t Save, «Don’t Save» закрыл окно и
приложение, фикстур не изменился; в unified log —
`flo exit: 0 live blocks, 0 bytes`. Находка: чистое закрытие писалось
`logger.info` и не переживало процесс — переведено на `.notice`
(Release пересобран, гейты повторены). CUA на машине не умеет
модификаторные аккорды и часть меню — clipboard/IME/меню живьём не
проверялись (покрыты тестами). Читать лог только `/usr/bin/log`
(в zsh `log` — встроенная math-функция).

## 4. Что осталось

1. **Windows-прогон (обязателен).** Общее ядро менялось: `max_scroll_h`
   (каретка BLOCK без vspace), wrap-запись undo/redo многострочной
   группы, wrap-запись ноты транзакции, каретка block delete/replace на
   активной строке; аддитивно `BLOCK_PAGE_*`, `brd_edit_block_insert`,
   `brd_edit_sel_snap/restore`. Команда:
   `MSYS_NO_PATHCONV=1 cmd /c gate.bat`; подозреваемые кейсы —
   `test_edit_win32` Block*/Axis*/Wrap*Undo*, monkey block/split.
2. **Живая приёмка — выполнена ограниченным CUA-smoke** (см. §3).
   Вне живого прогона остались clipboard/IME/меню и OOM-путь: их
   проверяют тесты (`test_edit_mac`/`test_session_mac`), а модификаторные
   аккорды CUA на этой машине не доставляет.
3. **Кандидаты T5.4:** upstream мега-строчного `setCaretCell` в core;
   общий clipboard-хелпер P3; `BRED4_ASAN` для не-MSVC; зависимость
   Swift-`.o` от core-заголовков (ловушка пересборки); `canCopy` в core.

## 5. Файлы

- **Ядро:** `src/core/brd_edit_state.{c,h}`, `brd_search.*`,
  `brd_view_persist.*`, `tests/test_edit_state.c`.
- **Mac:** `app/` (`AppController`, `MacSession`, `MacLog`, `MruStore`,
  `SettingsStore`, `SettingsWindow`, `main`), `edit/` (`EditState*`,
  `EditView*`, `FindController`, `EditGeometry`, `StatusBarView`),
  `render/`, `io/`, `bridging/bred4core.h`.
- **Тесты:** `test_edit_mac`, `test_view_mac`, `test_find_mac`,
  `test_session_mac`, `test_render_mac`, `test_monkey_mac`,
  `test_perf_mac`.
- **Документы:** `docs/ARCHITECTURE.md`, `memo/facts-macos.md`,
  `memo/facts-common.md`, `memo/log-macos.md` (M8; ротация —
  `archive/memo-log-macos-2026-11-26.md`).
