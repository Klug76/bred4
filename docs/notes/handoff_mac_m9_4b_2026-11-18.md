# Handoff: macOS-линия M9.4b — wrap, split, find, view-persist, 18.11.2026

Снимок Mac-сессии после волны M9.4b. Закрыты: аудит M9.4a, soft wrap
(core `brd_wrap`), две панели, find/replace, сохранение позиции каретки
и скролла в MRU, EOL-маркеры невидимых, фоновые сканы `max_cells` и
раскладки. Дополнительно найдена и устранена причина флейка Swift-сборки
(CMP0157), выполнена живая GUI-приёмка. Windows-линия не затронута:
правки только в `src/platform/mac/`, `tests/*mac*`, секциях CMake и
`memo/*macos*`. Планы — `plan_macos_m9_4_2026-11-18.md` (волны),
`plan_macos_m9_4b_2026-11-18.md` (эта волна); журнал — `memo/log-macos.md`,
факты — `memo/facts-macos.md`. Предыдущий снимок — `handoff_mac_m9_4_2026-11-18.md`.

## 0. Что готово и проверено

- **Аудит M9.4a.** Cmd-стрелки снова работают (навигация обрабатывается
  до Cmd-ветки). Open/New открывают/создают файл до dirty-вопроса, так
  что «Don’t Save» + отмена панели больше не взводит `closeConfirmed`.
  Текстовый слой (совпадения, выделение, crosshair, глифы, каретка)
  клипается по `x >= textOrigin` — горизонтальный скролл не красит
  гуттер. Crosshair-колонка не рисуется при невидимой строке каретки.
- **Wrap.** `EditState` владеет `BrdWrap`: ширина `max(16, cells)`,
  `syncWrap` (doc_id/версия/line_count/tab/ширина), измерение видимого
  окна, фоновый скан 64 строки/8192 кластера с бюджетом 2 мс при таймере
  15 мс, верхний anchor на время скана. Порт `wrap_note_edit`:
  series/line_prefix/range/split/merge/same-line. Движение: Left/Right
  через разрыв с affinity END (верхняя строка) / START (нижняя), Up/Down/
  Page с goal-колонкой внутри визуальной строки, Home/End по её границам,
  клик по `start_cell` + локальная клетка; `cellOf`/`colOfCellWrapped`
  через `brd_wrap_byte_cell`/`brd_wrap_cell_col` с fallback на grid.
  `setWrap` пересчитывает v_scroll (логическая строка ↔ визуальная).
- **Кадр wrap.** `PaintRow` (screenRow/line/isLineStart/endCell/eolMarks/
  clipEndCell); кластеры за `end_cell` не рисуются; номер только на
  первой визуальной строке; выделение пересекает байтовый span каждой
  видимой visual row; каретка — visual row + локальная клетка. EOL-маркеры
  `↓`/`←` в невидимых и их включение в выделение. `h_scroll` при wrap
  ограничен `max(0, wrapWidth - cells)` (обычно 0); `max_cells` добивается
  фон-сканом 64 строки/2 мс, после публикации скролл клампится.
- **Split.** `NSSplitView` с вертикальным делителем; вторая панель —
  свой `EditState` на тот же `BrdDoc`; View → Split. `EditState.onEdit`
  синхронно фан-аутит `BrdEditInfo` соседу (`brd_view_apply_edit`,
  `brd_view_apply_edit_point` для якоря, тот же wrap-note); undo/redo
  уведомляют каждый шаг. Dirty — общий `DocumentDirty` на документ,
  поэтому правка только во второй панели не теряется при закрытии.
  Сосед не двигает свой скролл (только кламп), каретка раскрывается при
  фокусе; статус-бар показывает активную панель.
- **Find/replace.** `FindController` — headless: sanitize, next/prev с
  переносом через край, текущий хит (каретка на его краю) как точка
  старта, `brd_find_collect` (кап 20000 для подсветки, полный список для
  replace-all), `brd_doc_replace_spans`/`replace_matches` (одна запись
  истории). `FindPanel`: ⌘F/⌘G/⇧⌘G/⌥⌘F, Case/Whole Word, Enter=Next,
  Esc/закрытие снимают подсветку. Подсветка — по видимым строкам,
  текущее совпадение акцентным цветом, палитры light/dark.
- **View persistence.** `capturePersist`/`restorePersist` через
  `BrdViewPersist` (caret row/col/cell, affinity, h/v scroll; при wrap
  v_scroll — визуальная строка). MRU: `touch(path:view:encoding:)`,
  `view(for:)`; снимок на save/open/close, восстановление при open после
  sync layout. `settings.ini` v1: ключ `wrap`.
- **Сборка (CMP0157).** Причина флейка `cannotResolveTempPath` — политика
  CMP0157 в OLD из-за `cmake_minimum_required(3.28)`: CMake склеивал
  компиляцию и линковку в один `swiftc -emit-executable -incremental`
  вызов, а `.priors` переживал запуски. Теперь до `project()` стоит
  `cmake_policy(SET CMP0157 NEW)` под `if(POLICY ...)`; режим —
  `CMAKE_Swift_COMPILATION_MODE` (Debug `incremental`, Release/прочее
  `wholemodule`); компиляция и линковка разделены. Устаревшие
  `-incremental/-wmo` из `CMAKE_Swift_FLAGS_*` старых build-каталогов
  снимаются в CMakeLists.
- **Верификация.** `ctest -LE perf` — **40/40** (было 39): новый
  `test_find_mac` + расширенный `test_edit_mac` (раскладка/разрывы/
  правки/скан/единицы скролла/sibling/общий dirty) + клип и EOL-маркеры
  в `test_render_mac`. Живая GUI-приёмка (временный `.app`, CUA) пройдена:
  wrap/End/Down/Cmd+Down, split с синхронизацией печати и Cmd+Z, find
  (1/3→3/3→replace→0/2), Esc, Cmd+S, закрытие и восстановление позиции
  Ln 6 Col 1 + wrap после перезапуска. Все шесть Swift-таргетов собираются
  одной сборкой; fresh out-of-tree build и ctest 40/40. Подробности —
  `memo/log-macos.md`.

## 1. Инварианты (переносимые без изменений)

- **Границы слоёв:** весь mac-код — только `src/platform/mac/`;
  Windows-файлы не трогать; ядро не знает об AppKit/CoreText.
- **Сетка — истина раскладки:** ширины/позиции только из карты кластеров
  core; CoreText — шейпинг/глифы. Wrap-строки — окна
  `[start_cell, end_cell)` той же клеточной оси; tab stops абсолютны к
  логической строке.
- **Affinity на разрыве:** `BRD_WRAP_AFFINITY_END` — каретка на верхней
  строке (конец строки), `START` — на нижней (начало). Left/Right на
  разрыве сначала меняют affinity, потом двигают байт; Home/End и клик
  выставляют её по месту.
- **Единицы:** v_scroll при wrap — визуальная строка, при выключенном —
  логическая; `setWrap` и `syncWrap` пересчитывают. `h_scroll` — клетки,
  при wrap не больше `wrapWidth - cells`.
- **Контракт `wrap_note_edit`:** применяется после каждой правки
  (включая каждый шаг undo/redo и каждую операцию замены) и до
  `finish_caret`.
- **Dirty — документный:** `DocumentDirty` общий для панелей; после
  первого сохранения undo не снимает dirty (как в Win32).
- **Sibling-синхронизация:** `onEdit` синхронный, указатель `BrdEditInfo`
  живёт только на время вызова; сосед применяет запись сразу.
- **Дисциплина пула:** указатели в пул не хранятся между вызовами;
  `BrdLineBytes` живёт только внутри одного вызова/кадра.
- **Герметичность тестов:** mac-тесты без NSApplication; GUI-приёмка —
  только по явному разрешению автора.
- **Файловая политика:** FS-доступ только в `DocLoader` (чтение),
  `MacSession` (документ), `AppController` (панели), `MruStore`/
  `SettingsStore` (app state); проверяется `fs_policy_mac`.
- **Сборка:** Swift-таргеты только при `APPLE && Ninja`; CMP0157 NEW
  (guarded для CMake < 3.29); Debug — incremental, Release — wholemodule;
  Ninja-пул `bred4_swift_link=1` — страховка.
- **Memo:** свой лог — `memo/log-macos.md`, факты — `memo/facts-macos.md`;
  коммит → сразу push, сообщения на английском.

## 2. Точки в дереве

- **Мост:** `src/platform/mac/bridging/bred4core.h` — добавлен
  `brd_search.h`; модуль `Bred4Core`.
- **App:** `app/{main,AppController,MacSession,MruStore,SettingsStore}.swift`.
  - `AppController` — окно, `NSSplitView`, панели, меню, dirty-флоу,
    find-панель; `panes: [EditView]`, `activePane`.
  - `MacSession` — прежний владелец `pool → file → doc`; `state` —
    состояние первой панели (для тестов), вторая панель создаёт свой
    `EditState(doc:)` с общим `DocumentDirty`.
  - `MruStore` — `touch(path:view:encoding:)`, `view(for:)`.
  - `SettingsStore` — `MacSettings.wrap`.
- **Edit:** `edit/{EditView,EditState,EditGeometry,FindController,StatusBarView}.swift`.
  - `EditState` — wrap layout/sync/scan/anchor, движение/хит-тест,
    `wrap_note_edit`, sibling `onEdit`/`applyForeignEdit`,
    `capturePersist`/`restorePersist`, find-replace примитивы.
  - `EditView` — кадр по `PaintRow`, find-highlights, scan-таймер,
    attach/detach с собственным `state`.
  - `FindController` — headless поиск/замена.
- **Render:** `render/{GridMetrics,RowSource,RowPainter}.swift`;
  `PaintRow` в `RowSource.swift`; клип/гуттер/EOL/подсветка в painter'е.
- **Тесты:** `tests/{mac_harness,test_render_mac,test_edit_mac,test_session_mac,test_find_mac}.swift`,
  `check_fs_policy_mac.cmake`; CMake-хелпер `bred4_add_test_mac` включает
  `FindController.swift`.
- **CMake:** `cmake_policy(SET CMP0157 NEW)` (guarded) до `project()`;
  `CMAKE_Swift_COMPILATION_MODE` в mac-блоке; очистка устаревших
  `-incremental/-wmo`; Swift-таргеты, Ninja-пул `bred4_swift_link=1`,
  `-Wall -Wextra` только для C.

## 3. Зафиксированные решения

- **Ширина wrap — `max(16, cells)`** (как `WRAP_MIN_WIDTH_CELLS`); ниже
  этого порога появляется горизонтальный скролл визуальной строки.
- **Оценки и скан.** Видимое окно измеряется синхронно; остальное —
  фоном (64 строки/8192 кластера, 2 мс при 15 мс). Верхний anchor
  удерживает контент при росте сумм; после полного прохода снимается.
- **Sibling не раскрывает каретку** при чужой правке (скролл — платформенный,
  как в Win32); раскрытие — при получении фокуса.
- **Dirty общий** (`DocumentDirty`), а не per-pane: документ один.
- **Find panel — `NSPanel`, не sheet** (приложение однооконное;
  sheets — вместе с остальными панелями позже). Подсветка хранится в
  `EditView` списком байтовых span'ов, кап 20000.
- **MRU хранит одну view-запись** на файл; вторая панель split при
  перезапуске стартует с начала документа.
- **Замена — same-line v1** (core не переносит строки в replace);
  многострочная строка замены отклоняется.
- **CMP0157 NEW, минимум 3.28 сохранён.** Политика включается только при
  наличии (`if(POLICY ...)`) — CMake 3.28 и ниже остаются на OLD, но
  Swift-таргеты собираются только на Mac, где CMake 4.5. `singlefile`
  и обновление тулчейна не понадобились: причина была в политике, а не
  в Swift 6.0.2.
- **Release не собирался** (правило AGENTS); каталог Release
  конфигурировался только для проверки флагов: `-O -wmo` на компиляции,
  `-O` на линковке.

## 4. Что осталось

**Паритетные пробелы:**

- **Clipboard** (⌘C/⌘X/⌘V) — не реализован; ядро готово.
- **Block selection / overwrite / virtual space** — не входили; block
  есть в Win32, решить для mac.
- **Автоиндент на Enter, умный Tab по выделению** — примитивы core есть.
- **EOL-маркеры** сделаны, пиксельный тест есть; отдельно глазами в GUI
  не проверялись.

**Дальние этапы линии:**

- **M9.5** — подсветка/диагностика (core A/B-тиры, RowCache, сканы),
  стиль→кластеры, зигзаги/гуттер/статус-бар, страница настроек.
- **M9.6** — `NSTextInputClient` (marked text), русская раскладка, dead
  keys, Option-альтернативы, `docs/keys_mac.md`.
- **M9.7** — monkey-перенос, швы `mac_edit_debug_*`, численные
  рендер-тесты, CI build-job Swift-таргетов; `bred4_mac_smoke` в ctest.
- **M9.8** — .app bundle, иконка, native-меню, перф-гейты, ручная приёмка.

**Известные мелочи:**

- `charColumn()` строит карту всей строки для статуса — дорого на
  мега-строках; нужно окно карты/кластерный счётчик wrap.
- Save As не даёт выбрать кодировку; mtime-конфликт не проверяется;
  recovery отсутствует.
- Вторая панель split не восстанавливает позицию (MRU — одна view).
- Open-диалог и dirty-флоу Open (аудит-фикс) в живом окне не проверялись —
  панель Open/Save As в прогоне не открывалась.
- Wrap-раскладка на очень больших файлах сходится фоном; тотал
  скролла до полного прохода — оценка (как в Win32).

## 5. Верификация

Из корня на Mac (полные пути cmake/ninja в неинтерактивном shell):

```sh
cmake -G Ninja -DCMAKE_MAKE_PROGRAM=$HOME/.local/bin/ninja \
      -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j 1
ctest --test-dir build -LE perf --output-on-failure --no-tests=error
```

Сборка всех Swift-таргетов одной командой — норма (флейк устранён).
Если остался старый build-каталог с pre-CMP0157 флагами, достаточно
переконфигурировать: CMakeLists снимает `-incremental/-wmo` из
`CMAKE_Swift_FLAGS_*`. Fresh-проверка:

```sh
cmake -G Ninja -DCMAKE_MAKE_PROGRAM=$HOME/.local/bin/ninja \
      -S . -B /tmp/bred4-fresh -DCMAKE_BUILD_TYPE=Debug
cmake --build /tmp/bred4-fresh -j 1
ctest --test-dir /tmp/bred4-fresh -LE perf --no-tests=error
```

GUI-запуск — только по явному разрешению автора: `build/bred4_mac <file>`.
Живая приёмка 18.11 выполнена агентом по разрешению автора через временный
`.app` (bundle id `com.bred4.accept`, копия бинаря в `Contents/MacOS`,
`open -n ... --args <file>`); процесс закрыт Cmd+W, `settings.ini` возвращён
(`wrap=0`). CUA в этой сессии доставляет `super`-аккорды (`super+Down`,
`super+z`, `super+s`, `super+f`, `super+w`), AX-клики по меню и кнопкам
работают; координатные клики в текстовой области по-прежнему смещаются
к (0,0) — для позиционирования использовать клавиатуру.

Release-сборка — только по отдельному указанию автора: `test.bat full
Release` на Windows / ручной `-DCMAKE_BUILD_TYPE=Release` на Mac; в
обычный гейт не входит.

## 6. Git

Ветка `main`. Коммиты M9.4b: `e4bd251` (wrap, EOL, аудит), `caf5ada`
(find/split/view-persist), `4998a04` (wrap scroll anchoring/scan budgets),
`96dd0fa` (handoff/docs), `b41d70f` (GUI acceptance log), `12c8f00`
(CMP0157 build fix). Дерево чистое, синхрон с origin. Windows-работа
продолжается параллельно без конфликтов: mac-правки только в своих
каталогах, своей секции CMake и `memo/*macos*`.
