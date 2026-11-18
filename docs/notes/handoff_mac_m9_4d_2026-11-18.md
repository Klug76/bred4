# Handoff: macOS-линия M9.4d — vertical selection, virtual space, column clipboard, ось, 18.11.2026

Снимок Mac-сессии после волны M9.4d. Закрыты паритетные пробелы правки:
virtual space (cell-first каретка), overwrite, BLOCK/прямоугольное выделение,
колоночный clipboard и zero-width ось мультикурсора. Windows-линия не
затронута: правки только в `src/platform/mac/`, `tests/*mac*`, секциях
CMake/`memo/*macos*` и `docs/notes/*mac*`. План —
`plan_macos_m9_4d_2026-11-18.md`; журнал — `memo/log-macos.md`, факты —
`memo/facts-macos.md`. Предыдущий снимок — `handoff_mac_m9_4c_2026-11-18.md`.

## 0. Что готово и проверено

- **D1 — cell-first и virtual space.** `EditState.setCaretCell` держит
  точную клетку внутри таба/wide и за EOL (`caret_cell`, `caret_voff`);
  `lineCells` использует bounded-проход с бюджетом `BRD_GRID_MARK_CELLS`.
  Left/Right/Up/Down/Page/End/клик переведены на клетки при vspace; End —
  один такт к реальному EOL, клик правее текста — виртуальная каретка.
  Ввод/paste/Tab материализуют паддинг одной undo-записью; Enter паддинг не
  материализует; Backspace шагает клеткой; Delete склеивает; wrap снимает
  виртуальность; persist/MRU и sibling сохраняют `caret_voff`.
- **D1 — overwrite.** Edit → Overwrite Mode (⌥⌘O) и Insert; `OVR` в
  статус-баре; замена кластера через `brd_doc_replace_spans`, таб режется
  на пробелы; на виртуальной позиции overwrite = insert; overwrite-paste
  затирает кластеры в stream и column-вставке, EOL не ест.
- **D1 — настройка vspace.** `settings.ini` version 1, секция `[indent]`,
  ключ `vspace.<ext>`; effective — override → `brd_indent_defaults`
  (`txt`/untitled off, остальные on). View → Virtual Space показывает
  состояние активной панели, пишет override и применяет к обеим панелям.
- **D2 — BLOCK.** Клеточный прямоугольник `BRD_SEL_BLOCK`/`blk_*`, активный
  угол — `caret_cell`; создание Option+Shift+стрелками, Alt+drag и
  Shift+click; обычный drag/стрелки роняют блок. Copy учитывает vspace,
  полный/разрезанный таб и частичный wide; `EditView` пишет plain +
  `vscode-editor-data` (`version:1,isBlock:true,multicursorText`).
  Cut/delete/typing/Tab — series-правки, одна undo; Tab в indent-zone
  сдвигает строки, вне — заменяет прямоугольник, Shift+Tab снимает шаг
  слева; undo возвращает блок. Paste: N==M/1 построчно, N≠M и plain ⌘⇧V —
  full-duplicate; column paste в каретку/stream с левым паддингом, правой
  добивкой, EOF-ростом и split таба; пустой клип чистит блок; хвостовой EOL
  отбрасывается только у клипа без маркера.
- **D3 — ось.** BLOCK с `c0==c1`, `r0<r1`; typing/Tab/paste идут в общую
  клетку каждой строки (tab split, padding, wide snap); Backspace/Delete —
  сериями по строкам, на границах (col0/EOL) склеивают все строки оси;
  Enter расщепляет каждую строку и схлопывает ось; End/Home переводят блок
  в ось на EOL/0; отрисовка — caret-bar на каждую видимую строку
  (`RowPainter.axisCarets`).
- **Верификация.** `ctest -LE perf` — **40/40**. `test_edit_mac` покрывает
  vspace (движение/клик/типизация/paste/Tab/Enter/Backspace/Delete/wrap/
  persist/sibling), overwrite (ASCII/CJK/tab/virtual/overwrite-paste),
  BLOCK (copy/delete/typing/indent zone/outdent/full/partial wide), column
  (caret/selection/N==M/1/full/right pad/EOF/tab split/overwrite/empty), ось
  (создание/типизация коротких строк/Enter/End/paste/full/tab/Backspace/
  Delete/join). `test_session_mac` — per-ext vspace round-trip и дефолты;
  `test_render_mac` — пиксельный axis-bar.
- **GUI-приёмка (18.11, временный `.app`, CUA).** `.c`-файл: Cmd+Right/
  Right → Col5, ввод X материализовал `abc X`; ⌥⌘O включил OVR и X заменил
  `a`; Option+Shift+стрелки построили BLOCK, Z заменил первые две клетки в
  трёх строках; ось (Option+Shift+Down×2) вставила X в клетку 1 всех строк;
  BLOCK-copy записал `vscode-editor-data`, Cmd+V вставил колонку, ⌘⇧V —
  потоком; View → Virtual Space выключил/включил vspace. Приложение закрыто
  Cmd+W, `pgrep` пуст, `settings.ini` возвращён к дефолтам (override
  `vspace.c` удалён).
- **Аудит 18.11 (после приёмки).** Исправлены краевые дефекты: Tab в
  overwrite mode теперь вставляет пробелы (virtual pad, intra-tab split), а
  не затирает кластеры; End/Home на любом BLOCK схлопывают его в ось
  (`blockEnd`/`blockHome`); BLOCK-снимок под wrap больше не возвращает
  BLOCK, stream-снимки не возвращают `caret_cell`; anchor после undo
  считается по активному углу; `setVspace(false)` сохраняет cell у BLOCK;
  MRU восстанавливает intra-tab/wide cell, а не только за EOL; Save As
  переразрешает vspace по новому расширению, View → Virtual Space сразу
  клампит scroll/status; EI от `insert_block` в `blockPasteFull`/`extendEof`
  помечаются `is_range`/`split_col` для sibling; `maxH` учитывает cell
  BLOCK; добавлен Alt+Shift+PageUp/Down (`blockPage`); ось на границах
  (Backspace col0 / Delete EOL) обрабатывает все строки, mixed-row серия;
  anchor row оси не сбрасывается; long-line блоки (copy/delete/paste)
  используют bounded cells. Аудит-фиксы покрыты `test_edit_mac`;
  GUI-повторная приёмка после аудита не запускалась (нужно отдельное
  разрешение).

## 1. Инварианты

- **Границы слоёв:** весь mac-код — только `src/platform/mac/`; ядро не
  знает об AppKit/CoreText; Windows-файлы не трогать.
- **Cell-first:** `caret_cell` — точная клетка, `caret_col` — ближайшая
  байтовая граница, `caret_voff` — смещение за EOL; `setCaret` снимает
  виртуальность, `setCaretCell` — единственный путь её поставить.
- **vspace только при выключенном wrap;** включение wrap снимает
  виртуальность и роняет BLOCK. BLOCK/ось под wrap недоступны.
- **STREAM-выделение остаётся байтовым** и клампится к EOL; BLOCK —
  клеточный прямоугольник; ось — BLOCK с `c0==c1`.
- **Одна undo-запись** на paste (включая матрицу/дублирование), cut,
  overwrite-paste, autoindent, smart Tab, блочные правки, ось; undo
  возвращает BLOCK/ось через pre-snapshot.
- **Sibling:** `onEdit` синхронный; EI-цепочка живёт только на время
  вызова; BLOCK после чужой правки снимается (core).
- **Материализация:** паддинг — только пробелы; Enter его не
  материализует; BLOCK paste паддинг не гейтится по vspace.
- **Герметичность тестов:** без NSApplication и системного clipboard;
  GUI-приёмка — только по разрешению автора.
- **Сборка:** Swift-таргеты только при `APPLE && Ninja`; CMP0157 NEW;
  Debug — incremental, Release — wholemodule.
- **Memo:** `memo/log-macos.md` / `memo/facts-macos.md`; коммит → push,
  сообщения на английском.

## 2. Точки в дереве

- `src/platform/mac/edit/EditState.swift` — `setCaretCell`, `lineCells*`,
  `setVspace`, `toggleOverwrite`, `insertVirtualBytes`, `overwriteText`,
  `overwritePasteStream`, `selectedText`/`blockText`, `blockMove`,
  `beginBlock`/`extendBlock`, `block*Spans`, `blockApplySpans`,
  `blockPasteText`/`blockPasteFull`, `blockIndentZone`/`blockOutdentLeft`,
  `axis*` (insert/apply/enter/end/home/backspace/delete/join), `canCopy`.
- `src/platform/mac/edit/EditView.swift` — Option+Shift block keys,
  Alt+drag/Shift+click, block/axis caret rects, `axisCarets` в painter,
  `vscode-editor-data` copy/детект, `pastePlain`, OVR, Insert.
- `src/platform/mac/render/RowPainter.swift` — `axisCarets`.
- `src/platform/mac/app/SettingsStore.swift` — `vspaceOverrides`,
  `vspace(forPath:)`, `setVspace`, INI `[indent]`.
- `src/platform/mac/app/AppController.swift` — View → Virtual Space,
  Edit → Overwrite Mode, Paste as Plain Text, применение vspace при
  open/New/split.
- `tests/test_edit_mac.swift`, `tests/test_session_mac.swift`,
  `tests/test_render_mac.swift`.

## 3. Зафиксированные решения

- **Порядок волн:** D1 cell-first/vspace/overwrite → D2 BLOCK/clipboard →
  D3 ось; D1 можно принимать отдельно.
- **Block clipboard — plain + `vscode-editor-data`,** без MSDEV: на mac
  реальный сосед — VS Code; колоночный маркер пишется и читается, plain
  copy снимает маркер.
- **Plain paste — ⌘⇧V** (пункт Edit), игнорирует маркер и на BLOCK
  форсирует full-дубль.
- **vspace per-extension**, без синтаксиса (attach языков ещё нет);
  `settings.ini` остаётся version 1, старые файлы читаются.
- **Overwrite — меню + Insert**, ⌥⌘O как fallback; `OVR` в статусе.
- **Ось:** structural-правки (склейка/Enter/full-дубль) схлопывают набор
  кареток в одну; End/Home дают ось на EOL/0.
- **Block selection не сохраняется в MRU** (MRU несёт caret/scroll).

## 4. Что осталось

- **Ручной interop с реальным VS Code:** bred4 пишет маркер и читает его
  (проверено через `NSPasteboard`/CUA); обратный путь VS Code → bred4 —
  за автором.
- **M9.5** — подсветка/диагностика (core A/B, RowCache, сканы),
  стиль→кластеры, зигзаги/гуттер/статус-бар, страница настроек.
- **M9.6** — `NSTextInputClient` (marked text), русская раскладка, dead
  keys, Option-альтернативы, `docs/keys_mac.md`.
- **M9.7** — monkey-перенос, швы `mac_edit_debug_*`, численные рендер-тесты,
  CI build-job Swift-таргетов; `bred4_mac_smoke` в ctest.
- **M9.8** — .app bundle, иконка, native-меню, перф-гейты, ручная приёмка.
- **Мелочи:** `charColumn` строит карту всей строки для статуса; вторая
  панель split не восстанавливает позицию (MRU — одна view-запись);
  autoscroll при протяжке блока/выделения мышью не реализован (общий пробел
  mac-слоя); Save As не даёт выбрать кодировку, mtime-конфликт не
  проверяется, recovery отсутствует.

## 5. Верификация

Из корня на Mac:

```sh
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure --no-tests=error
```

Полные пути: `/Users/gladiator/.local/bin/cmake`,
`/Users/gladiator/.local/bin/ninja`. GUI — только по явному разрешению
автора: временный `.app` (`com.bred4.accept...`), файл `.c` для vspace по
умолчанию, после прогона — Cmd+W и `pgrep -fl bred4_mac`; `settings.ini`
возвращать к дефолтам, если менялся.

## 6. Git

Ветка `main`, дерево чистое. Коммиты M9.4d: `0ee83e8` (D1 + план),
`e9521f0` (BLOCK/column clipboard/ось), `9c1a7c9` (join всех строк оси),
`736ef14` (краевые фиксы аудита); далее — коммит этого handoff. Ребейзы на
Windows-коммиты выполнялись автоматически; Windows-линия продолжается без
конфликтов, mac-правки аддитивны.
