# Handoff: macOS-линия M9.4d + аудит — vertical selection, virtual space, column clipboard, ось, 18.11.2026

Снимок Mac-сессии после волны M9.4d и её аудита. Закрыты паритетные
пробелы правки: virtual space/cell-first, overwrite, BLOCK, колоночный
clipboard и zero-width ось. Аудит выполнен и зафиксирован первым пунктом
ниже; декомпозиция `EditState` (god object) и M9.5 (подсветка и
структурная диагностика) выполнены 18.11. Windows-линия не затронута:
правки только в `src/platform/mac/`, `tests/*mac*`, своей секции CMake и
`memo/*macos*`/`docs/notes/*mac*`. План —
`plan_macos_m9_4d_2026-11-18.md`; журнал — `memo/log-macos.md`, факты —
`memo/facts-macos.md`. Предыдущий снимок — `handoff_mac_m9_4c_2026-11-18.md`.

## 0. Аудит M9.4d (закрыт 18.11)

Аудит сверял реализацию с Windows E3/E4/E6/Т14/осью и дополнительно
проверял: vspace off/on, tab/wide/EOL, undo под wrap, anchor после undo,
sibling-маппинг вставок, Save As со сменой расширения, MRU intra-tab,
block page, длинные строки, overwrite Tab, column/axis undo.

**Найдено и исправлено:**

1. **Tab в overwrite mode** затирал кластеры пробелами вместо вставки
   (Windows `tab_insert_spaces`). Теперь отдельный путь: virtual pad,
   split таба внутри клетки, вставка пробелов без overwrite.
2. **End/Home на прямоугольном BLOCK** сбрасывали в STREAM. По E6 любой
   BLOCK схлопывается в zero-width ось; добавлены `blockEnd`/`blockHome`.
3. **Undo BLOCK-снимка под wrap** восстанавливал BLOCK при включённом
   wrap. Теперь под wrap снимок даёт каретку; stream-снимки больше не
   возвращают `caret_cell` (undo-семантика E3).
4. **Anchor после undo** для верхне-правого/нижне-левого активного угла
   вычислялся неверно. Теперь противоположный угол считается по
   `(row == r0 ? r1 : r0, cell == c0 ? c1 : c0)`.
5. **`setVspace(false)` с BLOCK** снимал клетку; E4 требует сохранять —
   BLOCK сохраняет `caret_cell`.
6. **MRU** восстанавливал клетку только за EOL, теряя intra-tab/wide.
   Теперь восстанавливается любой `HAS_CELL` при включённом vspace.
7. **Save As** менял расширение, но vspace оставался прежним. Теперь
   значение переразрешается по новому пути через `EditView.setVirtualSpace`;
   View → Virtual Space после снятия виртуальности сразу клампит
   scroll/status, а не только перерисовывает.
8. **Sibling-маппинг:** EI от `insert_block` в `blockPasteFull`/`extendEof`
   не помечались `is_range`/`split_col`; теперь каретка второй панели
   маппится как range-вставка.
9. **BLOCK-прокрутка за `max_cells`:** `maxH` не учитывал `caret_cell`
   блока; добавлено в `clampScroll`/`applyScrollFloats`.
10. **Alt+Shift+PageUp/Down** отсутствовал — добавлен `blockPage`.
11. **Границы оси:** Backspace в col0 и Delete на EOL обрабатывали только
    активную строку; теперь смешанные строки идут серией удалений/склеек,
    structural-решение принимается по любой короткой строке.
12. **Anchor row оси** сбрасывался в `r0` после typing/Backspace/Delete/
    End; теперь сохраняется.
13. **Длинные строки:** `blockText`, `blockPasteFull`,
    `rowInWhitespaceRange`, `axisRowCellSpan` переведены на bounded cells;
    добавлен тест на 10 000-символьной строке (copy/delete/vspace-pad).
14. **Clipboard:** marker detection получил fallback чтения
    `vscode-editor-data` из `Data`; column paste делает post-snapshot для
    redo; stale `blockStarted` очищается в
    `selectAll`/`selectMatch`/`replaceMatches`/foreign edit.

**Верификация аудита.** `ctest -LE perf` — **40/40**;
`test_edit_mac` дополнен сценариями overwrite Tab, rectangle End/Home,
BLOCK-undo под wrap, anchor после undo, vspace toggle с BLOCK, intra-tab
persist, block page, смешанные axis-границы, axis anchor, sibling
full-duplicate/column, long-line copy/delete/vspace-pad. Живая GUI-приёмка
M9.4d выполнена **до** аудита; повторный GUI-прогон после аудита не
запускался — по правилу нужно отдельное разрешение.

**Вывод.** Критических дефектов не осталось; найденные — краевые и
покрыты тестами. Архитектурный долг — разросшийся `EditState.swift`
(~3.3 тыс. строк); автор согласовал декомпозицию первым пунктом следующего
этапа.

## 1. Декомпозиция `EditState` — выполнена 18.11 (первый пункт этапа)

**Статус: выполнено.** `EditState.swift` разделён на 8 файлов: core
(state, init/deinit, queries, caret-примитивы, scrolling, dirty) плюс
`+Movement`, `+Editing`, `+Clipboard`, `+Block`, `+Axis`, `+History`,
`+Persist`. Только перемещение кода: поведение и тесты не менялись,
`private`-члены для межфайлового доступа стали `internal`, новые файлы
добавлены в `bred4_mac` и `bred4_add_test_mac`. Сборка без
предупреждений, `ctest -LE perf` — 40/40; коммит `120b355`. Ниже —
исходный план переноса, оставлен как запись решения.

**Цель.** Механически разделить god object до M9.5, чтобы подсветка,
диагностика и IME не добавлялись в один файл. Поведение и публичный API
`EditState` не меняются; тесты остаются теми же.

**Предлагаемое разбиение (Swift extensions, один тип):**

| Файл | Содержимое |
|---|---|
| `edit/EditState.swift` | stored state, init/deinit, базовые `setCaret`/`setCaretCell`, `cellOf`/`lineCells`, queries |
| `edit/EditState+Movement.swift` | `move`, word/page/visual movement, `placeCaret`, click/drag, goal |
| `edit/EditState+Editing.swift` | `insertText`/`insertBytes`, Enter, Tab, Backspace/Delete, selection delete, autoindent, `indentRows`, overwrite typing |
| `edit/EditState+Clipboard.swift` | `selectedText`, block/stream/column paste, `insertPasteBlock`, overwrite-paste, `blockText` |
| `edit/EditState+Block.swift` | BLOCK state/movement, `blockInsert`/`blockDelete`/`blockPaste*`, block spans, indent-zone/outdent-left |
| `edit/EditState+Axis.swift` | zero-width axis: insert/apply/enter/end/home/backspace/delete/join |
| `edit/EditState+History.swift` | undo/redo, `openGroup`, snapshots, `applyForeignEdit`, clamp |
| `edit/EditState+Persist.swift` | vspace policy, `capturePersist`/`restorePersist`, wrap scan helpers if they do not belong to movement |

**Ограничения:**

- только перемещение кода; никаких семантических правок и новых фич;
- `private`-члены, нужные другим файлам, становятся `internal`
  (по умолчанию) — это внутренний API одного таргета, не публичный контракт;
- новые Swift-файлы добавить в списки `bred4_mac` и `bred4_add_test_mac`
  в `CMakeLists.txt` (Swift-тесты компилируют те же исходники);
- core и Windows-файлы не трогать;
- после каждого переноса — сборка; в конце — `ctest -LE perf` (**40/40**)
  и проверка отсутствия предупреждений;
- коммит — после полного механического переноса, сообщение на английском.

**Критерий готовности:** `EditState.swift` — state + базовые примитивы;
block/axis/clipboard/history/persist — отдельные файлы; поведение
байт-в-байт и тесты без изменений. Только после этого начинать M9.5.

## 2. Что готово в M9.4d

- **D1 — cell-first и virtual space.** `setCaretCell` держит точную клетку
  внутри таба/wide и за EOL (`caret_cell`, `caret_voff`); `lineCells` —
  bounded-проход с бюджетом `BRD_GRID_MARK_CELLS`. Left/Right/Up/Down/
  Page/End/клик переведены на клетки при vspace; End — один такт к EOL;
  ввод/paste/Tab материализуют паддинг одной undo-записью; Enter паддинг
  не материализует; Backspace шагает клеткой; Delete склеивает; wrap
  снимает виртуальность; persist/MRU и sibling сохраняют `caret_voff`.
- **D1 — overwrite.** Edit → Overwrite Mode (⌥⌘O) и Insert; `OVR` в
  статус-баре; замена кластера с разрезанием таба; virtual = insert;
  overwrite-paste в stream и column; Tab в overwrite вставляет пробелы.
- **D1 — настройка vspace.** `settings.ini` version 1, `[indent]
  vspace.<ext>`; override → `brd_indent_defaults` (`txt`/untitled off,
  остальные on); View → Virtual Space пишет override и применяет к обеим
  панелям; Save As переразрешает значение.
- **D2 — BLOCK.** Клеточный прямоугольник `BRD_SEL_BLOCK`, Option+Shift+
  стрелки/Page, Alt+drag, Shift+click; обычный drag/стрелки роняют блок.
  Copy учитывает vspace, полный/разрезанный таб, частичный wide;
  `EditView` пишет plain + `vscode-editor-data`. Cut/delete/typing/Tab —
  series-правки, одна undo, undo возвращает блок. Paste: N==M/1
  построчно, N≠M и plain ⌘⇧V — full-duplicate; column paste с правой
  добивкой, EOF-ростом и split таба; пустой клип, хвостовой EOL.
- **D3 — ось.** BLOCK `c0==c1`; typing/Tab/paste в общую клетку;
  Backspace/Delete сериями, на границах склеивают все строки; Enter
  расщепляет все строки и схлопывает; End/Home дают ось на EOL/0;
  caret-bar на каждой видимой строке (`RowPainter.axisCarets`).
- **GUI-приёмка (18.11, временный `.app`, CUA).** `.c`-файл: Cmd+Right/
  Right → Col5, X материализовал `abc X`; ⌥⌘O включил OVR и X заменил
  `a`; Option+Shift построил BLOCK, Z заменил первые две клетки в трёх
  строках; ось вставила X в клетку 1 всех строк; BLOCK-copy записал
  `vscode-editor-data`, Cmd+V вставил колонку, ⌘⇧V — потоком; View →
  Virtual Space выключил/включил vspace. Приложение закрыто Cmd+W,
  `pgrep` пуст, `settings.ini` возвращён к дефолтам.

## 3. Инварианты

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
  возвращает BLOCK/ось через pre-snapshot; под wrap BLOCK не
  восстанавливается.
- **Sibling:** `onEdit` синхронный; EI-цепочка живёт только на время
  вызова; `insert_block` EI несут `is_range`/`split_col`; BLOCK после чужой
  правки снимается (core).
- **Материализация:** паддинг — только пробелы; Enter его не
  материализует; BLOCK paste паддинг не гейтится по vspace.
- **Герметичность тестов:** без NSApplication и системного clipboard;
  GUI-приёмка — только по разрешению автора.
- **Сборка:** Swift-таргеты только при `APPLE && Ninja`; CMP0157 NEW;
  Debug — incremental, Release — wholemodule.
- **Memo:** `memo/log-macos.md` / `memo/facts-macos.md`; коммит → push,
  сообщения на английском.

## 4. Точки в дереве

- `src/platform/mac/edit/EditState.swift` — cell-first/vspace, overwrite,
  clipboard, BLOCK, ось, history, persist (до декомпозиции §1).
- `src/platform/mac/edit/EditView.swift` — Option+Shift block keys,
  Alt+drag/Shift+click, block/axis caret rects, `axisCarets`,
  `vscode-editor-data`, `pastePlain`, OVR, Insert, `setVirtualSpace`.
- `src/platform/mac/render/RowPainter.swift` — `axisCarets`.
- `src/platform/mac/app/SettingsStore.swift` — `vspaceOverrides`,
  `vspace(forPath:)`, `setVspace`, INI `[indent]`.
- `src/platform/mac/app/AppController.swift` — View → Virtual Space,
  Edit → Overwrite Mode, Paste as Plain Text, vspace при open/New/Save
  As/split.
- `tests/test_edit_mac.swift`, `tests/test_session_mac.swift`,
  `tests/test_render_mac.swift`.

## 5. Зафиксированные решения

- **Порядок волн:** D1 cell-first/vspace/overwrite → D2 BLOCK/clipboard →
  D3 ось; аудит закрыт после D3.
- **Block clipboard — plain + `vscode-editor-data`,** без MSDEV.
- **Plain paste — ⌘⇧V,** игнорирует маркер; на BLOCK форсирует full-дубль.
- **vspace per-extension,** без синтаксиса; `settings.ini` version 1.
- **Overwrite — меню + Insert,** ⌥⌘O; `OVR` в статусе.
- **Ось:** structural-правки схлопывают набор кареток в одну; End/Home
  дают ось на EOL/0.
- **Block selection не сохраняется в MRU** (MRU несёт caret/scroll).
- **Декомпозиция `EditState` — первый пункт следующего этапа,** до M9.5.

## 6. Что осталось

1. **Декомпозиция `EditState`** — выполнена 18.11 (см. §1).
2. **M9.5** — выполнено 18.11: подсветка/диагностика, RowCache,
   зигзаги/гуттер/статус, F8-навигация, Settings; план —
   `plan_macos_m9_5_2026-11-18.md`. GUI-приёмка 19.11; аудит 19.11 —
   7 фиксов (per-type priority, независимость диагностики, repair
   вытесненных tier-A строк, adaptive chunk, tooltip), ctest 40/40;
   повторная GUI-приёмка 19.11 — без дефектов.
3. **M9.6** — `NSTextInputClient` (marked text), русская раскладка, dead
   keys, Option-альтернативы, `docs/keys_mac.md`.
4. **M9.7** — monkey-перенос, швы `mac_edit_debug_*`, численные
   рендер-тесты, CI build-job Swift-таргетов; `bred4_mac_smoke` в ctest.
5. **M9.8** — .app bundle, иконка, native-меню, перф-гейты, ручная приёмка.
6. **Мелочи:** ручной interop с VS Code (bred4 пишет/читает маркер;
   обратный путь — за автором); `charColumn` строит карту всей строки для
   статуса; вторая панель split не восстанавливает позицию (MRU — одна
   view-запись); autoscroll при протяжке блока/выделения мышью не
   реализован; Save As не даёт выбрать кодировку, mtime-конфликт не
   проверяется, recovery отсутствует.

## 7. Верификация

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

## 8. Git

Ветка `main`, дерево чистое. Коммиты M9.4d: `0ee83e8` (D1 + план),
`e9521f0` (BLOCK/column clipboard/ось), `9c1a7c9` (join всех строк оси),
`736ef14` (краевые фиксы аудита), `3d2cfcb` (документация аудита);
декомпозиция `EditState` — `120b355`; M9.5 — `7179393`. Ребейзы на
Windows-коммиты выполнялись автоматически; Windows-линия продолжается
без конфликтов, mac-правки аддитивны.
