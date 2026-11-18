# Handoff: macOS-линия M9 — M9.2…M9.4a, 18.11.2026

Снимок Mac-сессии после трёх этапов: **M9.2** (каркас правки), **M9.3**
(файловый контур + MRU) и **M9.4a** (гуттер, невидимые, crosshair, зум,
темы, статус-бар). Windows-линия не затронута: правки только в
`src/platform/mac/`, `tests/*mac*`/`check_fs_policy_mac.cmake`, секциях
CMake под `BRED4_MAC_SWIFT` и в `memo/*macos*`. Планы этапов —
`docs/notes/plan_macos_m9_2_2026-11-18.md`, `plan_macos_m9_3_2026-11-18.md`,
`plan_macos_m9_4_2026-11-18.md`; журнал — `memo/log-macos.md`, факты —
`memo/facts-macos.md`. Предыдущий снимок — `handoff_mac_m9_2026-11-18.md`
(M9.0.1/M9.1).

## 0. Что готово и проверено

- **M9.2 — каркас правки.** Состояние — core `BrdView` (каретка,
  нормализованное stream-выделение, скролл) + Swift `EditState` (якоря,
  goal-колонка в клетках, dirty, undo-группировка, статус-проекция).
  `EditGeometry` — единая пиксельная раскладка (поля 4/3 px, гуттер,
  hit-test, rect'ы). `EditView` — AppKit-шелл: first responder, `keyDown`,
  мышь (клик/Shift+клик/drag), таймеры мигания 500 мс и undo-seal 1.5 с.
  Ввод/Backspace/Delete/Enter/Tab идут через core-примитивы; `insertText`
  санитайзит вход (`\r\n`→Enter, `\t`→таб-стоп, C0/DEL отбрасываются).
  Undo/redo восстанавливает каретку и выделение через `BrdOpSelSnap`
  (ручная LE-упаковка 52 байт).
- **Клавиатура.** Edit-меню: Undo ⌘Z, Redo ⇧⌘Z, Select All ⌘A
  (`undo:`/`redo:`/`selectAll:` по responder chain, `NSMenuItemValidation`
  по `canUndo`/`canRedo`). Windows-алиасы в `keyDown`: Ctrl+Z,
  Ctrl+Shift+Z, Ctrl+Y. Буквы сочетаний ищутся по produced character, а на
  нелатинской раскладке — по ANSI-коду клавиши; Cmd/Ctrl-аккорд в ввод
  символа не проваливается.
- **M9.3 — файловый контур.** `MacSession` владеет `pool → file → doc`,
  путём, кодировкой/BOM/EOL; `EditView` заимствует, `AppController` владеет
  сессией, меню и диалогами. File-меню: New ⌘N, Open… ⌘O, Open Recent ▸,
  Save ⌘S, Save As… ⇧⌘S, Close ⌘W; `NSOpenPanel`/`NSSavePanel.runModal`.
  Сохранение — `brd_doc_serialize` в кодировке и с BOM файла, EOL как есть,
  `Data.write(.atomic)`, статистика замен — алертом. Dirty-флоу на
  `windowShouldClose`/`applicationShouldTerminate` (Save/Cancel/Don’t Save,
  `closeConfirmed` от двойного вопроса). Заголовок — имя файла/Untitled,
  `representedURL`, `isDocumentEdited`; Save гаснет на чистом документе.
  Пустой файл открывается пустым документом, битый — алертом без потери
  сессии. MRU — `MruStore` (`~/Library/Application Support/Bred4/mru.ini`,
  `brd_mru_*`, Open Recent до 10 пунктов + Clear Menu).
- **M9.4a — хром.** Гуттер с номерами строк (фиксированный, текущая строка
  акцентная, номера и у пустых строк, включён по умолчанию), невидимые
  (·/→/метки, по умолчанию выкл.), crosshair (строка+колонка каретки),
  зум 6..72 pt пересозданием `CTFont` (⌘=/⌘-/⌘0, дефолт 13), темы
  Light/Dark (`RowPainter.Theme`/`.dark()`) + View → Appearance
  System/Light/Dark через `NSApp.appearance`. Статус-бар из 5 частей, как
  `win_statusbar.c`: `Ln/Col` (номер кластера через `brd_grid_char_col`),
  символ `U+XXXX`/`byte 0xNN`, кодировка + BOM, EOL/Mixed, `×N`/`bin`.
  `SettingsStore` (`settings.ini` v1 через `brd_ini_*`): line_numbers,
  invisibles, crosshair, font_pt, theme; пишется при переключении.
  `fs_policy_mac` — статический allow-list (чтение — `DocLoader.swift`,
  запись — `MacSession.swift`, панели — `AppController.swift`, app state —
  `MruStore.swift`/`SettingsStore.swift`).
- **Верификация.** `ctest -LE perf` — **39/39**: прежние 36 +
  `test_edit_mac`, `test_session_mac`, `fs_policy_mac`. `test_session_mac`
  гоняет round-trip UTF-8 (смешанные EOL), CP1251 (замена эмодзи и
  статистика), UTF-16LE+BOM, Save As, пустой файл, двойной close, MRU и
  settings. `test_render_mac` дополнительно проверяет пиксели overlay:
  выделение, каретку, гуттер, crosshair, фон. Живая приёмка через
  Computer Use: Save/Close/Don’t Save, заголовок/dirty, MRU, номера строк,
  невидимые, crosshair, тёмная тема, зум 13→14, живой статус
  (`Right×3` → «Ln 1, Col 4 U+0068»), восстановление настроек после
  перезапуска.

## 1. Инварианты (переносимые без изменений)

- **Границы слоёв:** весь mac-код — только `src/platform/mac/`;
  Windows-файлы не трогать. Ядро не знает об AppKit/CoreText.
- **Сетка — истина раскладки:** ширины/позиции только из карты кластеров
  core (`brd_grid_*`, `brd_cluster_*`); CoreText — только шейпинг/глифы.
  `textOrigin = gutter + padLeft`, h_scroll в клетках, зум = пересоздание
  шрифта.
- **Дисциплина пула:** `FloPool` — `OpaquePointer`; указатели в пул не
  хранятся между вызовами; `BrdLineBytes` живёт только внутри одного
  вызова/кадра (умирает от любого doc/pool-вызова).
- **Владение `raw_buf`:** `brd_file_from_mem*` забирает буфер и на успехе,
  и на отказе — `free` снаружи = double free. `brd_doc_serialize` отдаёт
  malloc-буфер, его копируют в `Data` и сразу `free`.
- **Wrap-контракт (для M9.4b):** `wrap_note_edit` вызывается после каждой
  правки и до `finish_caret`; сейчас в `EditState` это no-op-хук, порядок
  вызовов уже стоит.
- **Герметичность тестов:** mac-тесты без NSApplication (CoreText/
  CoreGraphics + ядро); новые обязаны сохранять это. GUI-приёмка — только
  по явному разрешению автора (AGENTS.md).
- **Файловая политика:** mac-слой трогает ФС только в DocLoader (чтение),
  MacSession (запись документа), AppController (панели) и app-state
  stores (MRU/settings); проверяется `fs_policy_mac`.
- **Memo:** свой лог только `memo/log-macos.md`, факты —
  `memo/facts-macos.md`; чужие не трогать. Коммит → сразу push, сообщения
  на английском.

## 2. Точки в дереве

- **Мост:** `src/platform/mac/bridging/bred4core.h` — umbrella:
  `flo_pool`, `brd_file`, `brd_save`, `brd_detect`, `brd_doc`, `brd_width`,
  `brd_cluster`, `brd_grid`, `brd_view`, `brd_word`, `brd_deriv`,
  `brd_mru`, `brd_ini`, `win_edit_glyphs.h` + `posix_vmem_ops`.
  `module.modulemap` — модуль `Bred4Core`.
- **App:** `app/{main.swift, AppController.swift, MacSession.swift,
  MruStore.swift, SettingsStore.swift}`.
  - `AppController` — сессия, File/Edit/View-меню, панели, алерты, dirty,
    заголовок, appearance, контейнер EditView + StatusBarView (Auto Layout).
  - `MacSession` — `untitled()/open(path:)/save(to:)`, `close()`
    (идемпотентно), `encoding/bom/eolSummary/isBinary/escapeCount`.
- **Edit:** `edit/{EditView.swift, EditState.swift, EditGeometry.swift,
  StatusBarView.swift}`.
  - `EditState` — каретка/выделение/undo/dirty/статус; `insertText`
    разбирает переводы строк/табы/C0; `charColumn()` и
    `caretCodepoints()` для статуса.
  - `EditGeometry` — `gutterWidth/textOrigin`, `visibleRows/Cells`,
    `maxScroll*`, `row/cell`, `caretRect`, `selectionRect`.
  - `StatusBarView` — 5 частей, AX-value.
- **Render:** `render/{GridMetrics.swift, RowSource.swift, RowPainter.swift}`.
  `GridMetrics` — `cellW`, `digitW`, `lineH`, `ascent/descent`, `padLeftPx/
  padTopPx`. `RowSource.fetch(..., showInvis:)` → `win_edit_glyphs_build`.
  `RowPainter` — кластерная отрисовка, GB11-компоненты, гуттер, crosshair,
  палитры Light/Dark.
- **IO:** `io/DocLoader.swift` — Data → `brd_detect_no_bom` (hint по
  расширению) → `brd_file_from_mem_enc` → `brd_doc_from_file` →
  `brd_cells_max_prime`; `createEmpty()`.
- **Тесты:** `tests/mac_harness.swift`, `test_render_mac.swift`,
  `test_edit_mac.swift`, `test_session_mac.swift`,
  `check_fs_policy_mac.cmake`; CMake-хелпер `bred4_add_test_mac`
  (Swift-исходники рендера/сессии компилируются в тестовый таргет
  отдельно), `fs_policy_mac` под `BRED4_MAC_SWIFT`.
- **CMake:** `BRED4_MAC_SWIFT` (APPLE + Ninja), Swift-таргеты
  `bred4_mac`/`bred4_mac_smoke`, Ninja-пул `bred4_swift_link=1`
  (`JOB_POOL_LINK`), `-Wall -Wextra` только для C.

## 3. Зафиксированные решения

- **Владение документом — сессия, не вид.** New/Open создают новую
  `MacSession`; `EditView.detachSession()` до закрытия старой и `attach`
  после установки новой (окно не рисует освобождённый док).
- **Диалоги — `runModal`.** Приложение однооконное и не document-based;
  sheets — вместе с find-панелью (M9.4b).
- **Сохранение — кодировка файла.** `BrdSaveOpts{encoding, BRD_EOL_NONE,
  bom}`; смена кодировки в Save As и mtime-конфликт — позже (recovery/
  полировка).
- **Dirty — хранимый флаг** (как в Win32): `noteSaved()` сбрасывает;
  `refreshDirty()` = `savedOnce ? true : hist.pos > 0`. Undo после save
  остаётся грязным.
- **Undo-снапшот — ручная LE-упаковка 52 байт** в `BrdOpSelSnap.data`
  (layout Swift-структуры не контракт).
- **Клавиатура:** mac-биндинги основные, Windows-алиасы — бонус;
  Alt+Backspace на redo не занят (на mac это Option+Delete — удаление
  слова, M9.6).
- **Гуттер — хром вида** (`showLineNumbers` в `EditView`), невидимые и
  crosshair — флаги `BrdView`. Ширина гуттера — от разрядов `line_count`
  и `metrics.digitW`; он не участвует в h_scroll.
- **Тема — две явные палитры**, painter остаётся чистым CG; выбор по
  `effectiveAppearance`, `NSApp.appearance` даёт System/Light/Dark.
- **Настройки — `settings.ini` v1**, пишутся при переключении; view-
  позиция по файлам пока не сохраняется (M9.4b).

## 4. Что осталось

**M9.4b — следующая волна (не начата):**

1. **Wrap** — `brd_wrap` из core, кадр по визуальным строкам
   (`brd_wrap_visual_to_row`), контракт `wrap_note_edit` до
   `finish_caret` (хук уже стоит), affinity на разрывах, hit-test по
   `start_cell/end_cell`, выделение по визуальным строкам, скролл в
   визуальных строках, View → Word Wrap.
2. **Split** — две панели + делитель (permille), второй `BrdView` на тот
   же документ; меню View → Split.
3. **Find/replace** — отдельная панель + headless-шов, `brd_search`/
   `brd_find_prefs`, подсветка совпадений.
4. **EOL-маркеры** невидимых и расширение выделения на EOL.
5. **View persistence** — каретка/скролл по файлам через `BrdViewPersist`
   в MRU, восстановление при open.
6. **h_scroll/`max_cells`** — после prime это верхняя оценка (байты как
   клетки); фоновый shrink-скан (`brd_doc_max_cells_scan_*`) на mac не
   шагается, поэтому горизонтальный скролл уезжает в пустоту на CJK/
   длинных строках. Чинить вместе с wrap (видимая ширина в клетках).

**Паритетные пробелы, требующие расписания:**

- **Clipboard** (⌘C/⌘X/⌘V) — не реализован; ядро (`brd_doc_get_text_range`,
  `insert_external_bytes`) готово, примитивы есть.
- **Block selection / overwrite / virtual space** — в M9.2 сознательно не
  входили; block есть в Win32-линии, для mac не запланирован явно —
  решить (M9.4b/M9.5).
- **Автоиндент на Enter, умный Tab по выделению** — core-примитивы есть,
  mac-обвязки нет.

**Дальние этапы линии:**

- **M9.5** — подсветка/диагностика (core готов: A/B-тиры, RowCache, сканы),
  стиль→кластеры, зигзаги/гуттер/статус-бар (`×N`, `N err`, `bin` уже
  частично есть), страница настроек (Settings).
- **M9.6** — `NSTextInputClient` (marked text), русская раскладка, dead
  keys, Option-альтернативы, карта модификаторов, `docs/keys_mac.md`.
- **M9.7** — monkey-перенос, швы `mac_edit_debug_*`, численные
  рендер-тесты, CI build-job Swift-таргетов; `bred4_mac_smoke` ввести в
  ctest (сейчас вне его — NSApplication на headless-CI не проверялся).
- **M9.8** — .app bundle (`MACOSX_BUNDLE`), иконка, меню в native-стиле,
  перф-гейты, ручная приёмка.

**Известные мелочи:**

- Save As не даёт выбрать кодировку; mtime-конфликт не проверяется
  (перезапись без вопроса); recovery отсутствует.
- Статус-бар не показывает диагностику (`N err`) — появится с M9.5.
- `charColumn()` строит карту всей строки для статуса (как в Win32) — на
  мега-строках это дорого; вместе с окном карты в wrap-этапе.
- Zoom дефолт 13 pt (у Windows 12), диапазон 6..72.
- Гуттер для очень больших `line_count` пересчитывает ширину каждый кадр
  (дёшево), но при росте разрядности текст сдвигается без анимации — ок.

## 5. Верификация

Из корня на Mac (cmake/ninja не в PATH неинтерактивного shell — полные
пути; в интерактивном терминале достаточно `~/.local/bin` из PATH):

```sh
cmake -G Ninja -DCMAKE_MAKE_PROGRAM=$HOME/.local/bin/ninja \
      -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j 1
ctest --test-dir build -LE perf --output-on-failure --no-tests=error
BRED4_MAC_PNG=/tmp/foo3.png \
BRED4_MAC_PNG_FILE=assets/foo3.txt build/test_render_mac
```

GUI-запуск — только автором: `build/bred4_mac <file>`.

**Грабли сборки:** параллельная линковка Swift-таргетов периодически падает
`error: cannotResolveTempPath(<target>-1.swiftmodule)` (Swift 6.0.2 +
Ninja + CMake). Линковка сериализована Ninja-пулом; при повторе —
`cmake --build build -j 1`, при залипании — `cmake --build build
--clean-first -j 1` (пересоздаёт `*.priors`). Правка `CMakeLists.txt`
через Serena возвращает файл в LF — после правки проверять
`git diff --numstat` и восстанавливать CRLF
(`perl -pi -e 's/\r?\n/\r\n/' CMakeLists.txt`).

**GUI-приёмка через Computer Use:** CUA не привязывается к консольному exe
без bundle id — AX читается, но ввод/клики отказывают, window-capture пуст.
Обход: минимальный `.app` во временном каталоге (`Info.plist` с
`CFBundleIdentifier`/`CFBundleExecutable`, копия бинаря в `Contents/MacOS`,
`open -n App.app --args <file>`). Модификаторные аккорды CUA доставляет без
модификатора (⌘Z печатает `z`), координатные клики смещены на origin окна,
AX-клики по пунктам меню местами не срабатывают и enabled-состояние в дереве
бывает устаревшим — для проверки годятся печать/стрелки/Home/End/Backspace
и временные debug-клавиши без модификаторов; снимки —
`screencapture -x -R x,y,w,h` (полный экран и `-l <window_id>` на этой
машине падали, регион работает).

## 6. Git

Ветка `main`, HEAD `8277e2b` (Add mac line numbers, invisibles, crosshair,
zoom, themes, status bar), дерево чистое, синхрон с origin. Коммиты дня
после предыдущего handoff: `c044913` (аудит M9.1), `98c9117` (M9.2),
`c396eb4` (приёмка M9.2), `5e047b9` (Edit-меню и Windows-алиасы undo),
`bf86b37` (M9.3), `d9307f8` (приёмка файлового контура), `8277e2b`
(M9.4a). Windows-работа продолжалась параллельно без конфликтов —
продолжать в том же духе: mac-правки только в своих каталогах, своей
секции CMake и `memo/*macos*`.
