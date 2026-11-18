# Handoff: macOS-линия M9 — Swift-проводка, walk skeleton, рендер-фиксы, 18.11.2026

Снимок Mac-сессии на конец дня. Windows-линия не затронута (все правки
аддитивны, `src/platform/*` и CMake-секции строго под APPLE/Ninja);
Windows-коммиты этого дня (Go to Line, block selection, multicursor)
получены ребейзом без конфликтов. Заморозка macOS из
`handoff_state_2026-11-18.md` **снята решением автора 18.11** (Mac-сессия);
предписанный ею порядок выполнен: `-Werror` на clang включён до GUI-работ.
План линии — `docs/notes/plan_macos_ui_2026-11-18.md`; журнал —
`memo/log-macos.md`, факты — `memo/facts-macos.md`.

## 0. Что готово и проверено

- **M9.0.1 — Swift в сборке.** `enable_language(Swift)` строго при
  `APPLE AND CMAKE_GENERATOR STREQUAL Ninja` (`BRED4_MAC_SWIFT`); мост
  `src/platform/mac/bridging/` (module `Bred4Core`, umbrella
  `bred4core.h`); смок `bred4_mac_smoke` (в ctest не входит —
  NSApplication на headless-CI не проверялся). Грабль: глобальные
  `-Wall -Wextra` протягивались в swiftc — ограничены
  `$<$<COMPILE_LANGUAGE:C>:…>`. Спайк-проект вне репо:
  `~/Documents/work/cpp/bred4-spike/` (паттерн modulemap подтверждён).
- **M9.1 — walk skeleton.** `bred4_mac` (консольный таргет, bundle в
  M9.8): NSWindow + EditView (NSView, v_scroll/h_scroll, колесо,
  Shift+колесо, ресайз) + CoreText-рендер файла из argv[1]. Тест
  `test_render_mac` (36-й в ctest, headless-безопасен — без
  NSApplication, `@main` + `tests/mac_harness.swift`). PNG-дамп:
  `BRED4_MAC_PNG=<path>` (демо-строки), `BRED4_MAC_PNG_FILE=<path>`
  (произвольный файл тем же painter'ом).
- **Рендер-фиксы по результатам приёмки автора (README.md скриншот +
  `assets/foo3.txt`):** (1) базлайн строки = `rowBottom + descent` —
  раньше ascenders первой видимой строки обрезались краем окна;
  (2) GB11 ZWJ-цепочки рисуются по компонентам `comp_cells`/`comp_u16`
  (👩🏻‍💻 = лицо+ноутбук, 👨‍👩‍👧‍👦 = 4 фигуры, 🐈‍⬛, 🏳️‍🌈) — как D2D;
  одиночный кластер — одним юнитом (свой CTLine на кластер/компонент,
  шейпинг fallback на юните). Проверено PNG foo3: CJK, флаги, keycap,
  VS15/16, halfwidth, комбинирующиеся, табы, невидимые — корректны.
- **Инструменты машины:** полный Xcode 16.1 (`xcode-select` →
  `/Applications/Xcode.app`), Swift 6.0.2, CMake 4.5.0
  (`~/.local/bin/cmake`, бинарь, SHA-256 сверен), ninja 1.13.2
  (`~/.local/bin/ninja`), gh 2.104.0 (авторизован, Klug76). Git identity
  Mac: `user.name` = `user.email` = `oleg.bulychov@gmail.com` (глобально).
- **Верификация 18.11:** `ctest -LE perf` — **36/36** (35 старых + 
  `test_render_mac`); сборка чистая под `-Werror`; CI `macos-core`
  переведён на `-G Ninja` (на Makefiles Swift-таргеты не создаются —
  поведение для CI с маком прежнее, ядро собирается). GUI-приложение
  запусками автора: README.md — сетка ровная, верх не режется;
  `assets/foo3.txt` — все строки корректны.

## 1. Инварианты (переносимые без изменений)

- **Границы слоёв:** весь mac-код — только `src/platform/mac/`;
  Windows-файлы не трогать. Ядро не знает об AppKit/CoreText.
- **Рендер опрашивает ядро, не наоборот** — mac-рендерер обычный Swift,
  C-vtable `EditRendererVtbl` не нужен; D2D-ветку не трогаем.
- **Сетка — истина раскладки**: ширины/позиции только из карты кластеров
  core (`brd_grid_*`), CoreText — только шейпинг/глифы. h_scroll в
  клетках, cell_w со снапом 1/3 px, зум = пересоздание шрифта.
- **Дисциплина пула в Swift:** opaque `FloPool` импортируется как
  `OpaquePointer`; указатели в пул не хранятся между вызовами — всё
  берётся заново в кадре; `BrdLineBytes`-вид умирает от любого вызова
  doc/пула — использовать только внутри кадра.
- **Владение `raw_buf`**: `brd_file_from_mem*` забирает буфер и на
  успехе, и на отказе — `free` снаружи = double free.
- Герметичность тестов: mac-тесты без NSApplication, только
  CoreText/CoreGraphics + ядро; новые обязаны сохранять это.
- Memo: свой лог только в `memo/log-macos.md`, факты —
  `memo/facts-macos.md`; чужие (windows) не трогать. Коммит → сразу
  push; сообщения на английском.

## 2. Точки в дереве

- **Мост:** `src/platform/mac/bridging/{bred4core.h,module.modulemap}` —
  umbrella: flo_pool, brd_file, brd_detect, brd_doc, brd_width,
  brd_cluster, brd_grid, `platform/win32/render/win_edit_glyphs.h` +
  объявление `posix_vmem_ops` (production mac_vmem — будущий
  `src/platform/mac/io/mac_vmem.c`).
- **App:** `src/platform/mac/app/{main.swift,AppController.swift}` —
  NSApplication, окно, argv[1] = путь, меню Quit.
- **Edit:** `src/platform/mac/edit/EditView.swift` — владеет
  pool/file/doc (`OpaquePointer`/`UnsafeMutablePointer`), isFlipped,
  переход в физические пиксели в draw, скролл-аккумуляторы (float) →
  UInt32 кламп по line_count/max_cells.
- **Render:** `GridMetrics.swift` (Menlo 13, cellW = advance 12×'M'/12,
  снап 1/3 px, lineH = ascent+descent); `RowSource.swift`
  (brd_grid_ensure_map → brd_grid_slice(margin 4) → поиск
  sliceFirstCell по map → brd_doc_line_bytes → win_edit_glyphs_build →
  `RowDisplayData{u16, clusters(byteOff,firstCell,cells,u16Off,u16Len,
  compCells,compU16)}`; бинарный поиск mapEntry; C-массивы-кортежи
  читаются `withUnsafeBytes(bindMemory)`); `RowPainter.swift` — покластерная
  отрисовка: comp_count>1 → компоненты по своим клеточным смещениям,
  иначе кластер юнитом; в юните первый глиф на x кластера, хвостовые —
  suffix-суммы до boxW; `CTFontDrawGlyphs` (НЕ CGContextShowGlyphs —
  рисует в em-юнитах CGFont).
- **IO:** `src/platform/mac/io/DocLoader.swift` — Data→malloc-буфер →
  `brd_detect_no_bom(min(len,64КиБ), hint по ext: bat/cmd→CP866,
  md/json/yml→UTF-8)` → `brd_file_from_mem_enc` → `brd_doc_from_file` →
  `brd_cells_max_prime`; закрытие doc → file → pool.
- **Тесты:** `tests/mac_harness.swift` (expect/expectEq/finish, exit-код
  для ctest); `tests/test_render_mac.swift` — метрики/снап, glyph-policy
  interop (точный u16-паттерн из test_render_glyphs.c, escape = ED B3 BF
  во внутренних байтах!), слайсинг 8500-строки (all_simple, граница
  слайса на кластере), загрузка (trailing EOL даёт пустую строку:
  test_brd_doc.c:537; max_cells после prime — верхняя оценка),
  PNG-дамп.
- **CMake:** `BRED4_MAC_SWIFT` near top; блок `# ── mac (M9.1)` —
  таргеты `bred4_mac`, `bred4_mac_smoke`, функция `bred4_add_test_mac`
  (Swift-исходники рендера компилируются в тестовый таргет отдельно —
  Swift-таргеты не делятся типами через библиотеку!). `-Wall -Wextra`
  только для C.
- **Swift↔C импорт (сводка):** opaque typedef → `OpaquePointer`;
  определённые структуры → нормальные типы; enum-кейсы → глобальные
  константы (`BRD_HINT_NONE`); expression-макросы (`BRD_MAX_FILE_SIZE`,
  `BRD_DETECT_SLICE`) не импортируются — дублировать; `CTRunGetFont`
  не экспортирован — шрифт рана из `CTRunGetAttributes`; `Data.bytes` в
  Swift 6 — `RawSpan`, копировать `copyBytes(to:count:)`.

## 3. Зафиксированные решения

- Стек mac UI: **Swift + AppKit + CoreText** (выбор автора 18.11;
  мотивация и отвергнутые варианты — в плане линии).
- Пробные проекты — вне репо: `~/Documents/work/cpp/bred4-spike/`.
- Состояние приложения (M9.3) — `~/Library/Application Support/Bred4/`,
  те же INI-форматы, парсер `brd_ini` из core.
- IME/русский ввод (`NSTextInputClient`, marked text) — отдельный этап
  M9.6, не размазывать по другим.
- Дублирование командной логики с `win_edit_edit.c` — осознанный debt
  v1; вытягивание общего в core — после стабилизации обеих линий.
- CI `macos-core` на `-G Ninja`; dedicated build-job для Swift-таргетов
  — M9.7.

## 4. Что осталось (линия M9)

1. **M9.2 — каркас правки:** каретка (insert-бар, cell-first), ввод по
   core-примитивам, клик→клетка (`brd_grid_col_of_cell`), stream-селекция,
   undo/redo, верхний padding (диакритика первой строки сейчас у края —
   подобрать поле), IME не трогать до M9.6.
2. **M9.3 — файловый контур:** NSOpenPanel/NSSavePanel, dirty, save-тосты
   (non-blocking), MRU, settings/find/mru INI, mac-allow-list в
   fs_policy.
3. **M9.4 — паритет волна 1:** wrap-тоггл (`wrap_note_edit` контракт!),
   invisibles (show_invis сейчас жёстко false в RowSource), номера строк,
   split, find-панель (headless-шов), статус-бар, Light/Dark
   (NSAppearance).
4. **M9.5 — подсветка/диагностика** (core готов целиком).
5. **M9.6 — клавиатура/IME + `docs/keys_mac.md`** (карта Ctrl→Cmd).
6. **M9.7 — тесты/CI:** monkey-перенос, швы `mac_edit_debug_*`,
   численные рендер-тесты в ctest расширять, build-job CI.
7. **M9.8 — bundle/полировка:** MACOSX_BUNDLE, иконка, перф-гейты.
8. Мелочи известные: `bred4_mac_smoke` вне ctest; emoji-битмапы чуть
   меньше бокса (натуральный размер, как D2D — приемлемо); зум
   фиксирован (Menlo 13).

## 5. Верификация

Из корня на Mac (cmake/ninja не в PATH неинтерактивных shell — полные
пути; в интерактивном терминале достаточно `~/.local/bin` из PATH):

```sh
cmake -G Ninja -DCMAKE_MAKE_PROGRAM=$HOME/.local/bin/ninja \
      -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build -LE perf --output-on-failure --no-tests=error
BRED4_MAC_PNG=/tmp/foo3.png \
BRED4_MAC_PNG_FILE=assets/foo3.txt build/test_render_mac
```

GUI-запуск — только автором: `build/bred4_mac <file>`. Windows-гейт —
без изменений (`build.bat`/`test.bat`/`gate.bat` из AGENTS.md).

## 6. Git

Ветка `main`, HEAD `5bcbc3d Log mac renderer fixes`, дерево чистое,
синхрон с origin. Коммиты Mac-сессии 18.11: `-Werror`+чистка
предупреждений, memo-схема, identity, план M9, M9.0.1, M9.1
(`3cb88fd`), базлайн (`e34d9c4`), GB11+дамп (`a7fd5ca`, поверх
Windows-коммитов ребейзом), лог (`5bcbc3d`). Windows-работа продолжалась
параллельно без конфликтов — продолжать в том же духе: mac-правки
только в `src/platform/mac/`, `tests/*mac*`, своей секции CMake и
`memo/*macos*`.
