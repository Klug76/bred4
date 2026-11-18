# План: macOS M9.4d — vertical selection, virtual space, overwrite, column clipboard

Этап M9.4d Mac-линии. Решения приняты автором 18.11 после разбора
Windows-реализации E3/E4/E6/Т14 и оси мультикурсора:

- **объём** — прямоугольный BLOCK + virtual space + overwrite + колоночный
  clipboard + zero-width ось (мультикурсор), как в Windows;
- **virtual space** — per-extension сразу, без ожидания attach языков;
- **overwrite** — пункт меню + Insert (⌥⌘O как fallback), индикатор `OVR`;
- **clipboard** — plain text + `vscode-editor-data`, без `MSDEVColumnSelect`.

Windows-решения переносятся 1:1; ядро уже содержит модель: `BrdView`
(`BRD_SEL_BLOCK`, `blk_r0..c1`, `caret_cell`, `caret_voff`, `vspace`,
`overwrite`), `brd_view_set_block`, `brd_view_apply_edit`,
`brd_view_shift_rows`, `brd_grid_*`, `brd_doc_replace_spans`,
`brd_doc_insert_block`, `brd_doc_indent_range`, `BrdViewPersist` с
`BRD_VIEW_HAS_CELL`. Новых core-примитивов не требуется.

## 0. Windows-решения, принятые без изменений

**Каретка cell-first (E3/E4).** `caret_cell` — точная визуальная клетка
(внутри таба, внутри wide-глифа, за EOL); `caret_col` — ближайшая байтовая
граница кластера; `caret_voff = caret_cell - line_cells` — виртуальное
смещение. STREAM-выделение остаётся байтовым и клампится к EOL: виртуальные
клетки стримовым выделением не выделяются.

**Политика.** `vspace` действует только при выключенном wrap; включение
wrap снимает виртуальную каретку и роняет BLOCK. BLOCK под wrap недоступен.
Любая правка роняет BLOCK в STREAM; sibling-панель BLOCK снимает.

**Движение.** Left/Right — шаг клеткой (в табе/wide — по клеткам), на EOL
при vspace Right уходит в виртуальную клетку, Left возвращается; Up/Down/
Page держат goal-клетку, на короткой строке — виртуальная позиция; End —
один такт к реальному EOL, виртуальность снимается; клик правее текста при
vspace — виртуальная каретка (внутри таба/wide — `caret_col` по ближайшей
границе).

**Материализация.** Ввод/paste/Tab/overwrite дописывают паддинг (только
пробелы) одной undo-записью. Enter **не** материализует паддинг: делит
строку по концу текста, каретка `(row+1, 0)`. Backspace на виртуальной
позиции — шаг клеткой влево без правки; Delete — склейка со следующей
строкой (на последней — no-op). Tab — паддинг + пробелы до стопа (Spaces)
или паддинг + литеральный `\t` (Tabs).

**BLOCK (E6).** Прямоугольник в клетках; углы нормализованы, активный угол —
`caret_cell`. Создание: Alt+Shift+стрелки, Alt+drag, Shift+click при
активном блоке; обычный drag остаётся потоковым. Copy: vspace off —
только реальный текст без добивки; vspace on — хвосты добиваются пробелами;
таб целиком в прямоугольнике — `\t`, разрезанный — пробелы; частичный
wide-глиф — пробелы. Cut/delete/ввод/Tab — серией правок по строкам, одна
undo; Tab в зоне отступов сдвигает строки, в текстовой зоне заменяет
прямоугольник; undo возвращает блок (pre-snapshot с BLOCK).

**Column clipboard (Т14).** `MSDEVColumnSelect` + `vscode-editor-data` в
Windows; на mac — `vscode-editor-data`. Paste по матрице: на BLOCK `N==M`
или `N==1` — построчная замена, `N>1, N≠M` — full-дубль (весь фрагмент в
каждую строку, одна undo); маркерный клип в каретку — колоночная вставка с
правой добивкой до max ширины и ростом EOF; маркер приоритетнее stream-
выделения (выделение удаляется, колонка идёт от его начала); plain-команда
(⌘⇧V) игнорирует маркер и форсирует full; пустой клип очищает BLOCK, в
каретке — no-op; хвостовой EOL отбрасывается только у клипа без маркера;
overwrite-paste затирает кластеры, EOL не ест.

**Ось (zero-width BLOCK).** BLOCK с `blk_c0 == blk_c1` и `blk_r0 < blk_r1`;
отдельного массива кареток нет — каретки выводятся из строк блока и общей
клетки. Alt+Shift+↑/↓ создаёт ось, Alt+Shift+←/→ расширяет в прямоугольник.
Ввод/Backspace/Delete/Tab/Enter/paste работают на всех строках; структурные
правки (склейка, Enter, full-дубль) сохраняют текст, но схлопывают ось в
одну каретку. Под wrap ось недоступна. Отрисовка — тонкий caret-bar на
каждую видимую строку оси.

## 1. Волны этапа

- **D1 — cell-first + vspace + overwrite.** Фундамент: без него BLOCK и ось
  не на что опереть. Меняет движение, хит-тест, рендер каретки, статус,
  persist, настройки.
- **D2 — BLOCK + column clipboard.** Прямоугольник, создание/движение,
  рендер, блочные правки, форматы `vscode-editor-data`, матрица вставки.
- **D3 — zero-width ось.** Мультикурсорные каретки поверх BLOCK, серии
  правок, схлопывание.

Гейт после каждой волны; D1 можно принять отдельно, D2/D3 — только вместе
с GUI-сценариями.

## 2. D1 — cell-first, virtual space, overwrite

**EditState.**
- `setCaretCell(row:cell:byteCol:updateGoal:)` — порт
  `win_edit_view.c:set_caret_cell`: `keepCell = vspace && !wrap`; при
  `cell < line_cells` и `keepCell` сохраняет клетку, `caret_col` — ближайшая
  граница (`colOfCell`/`brd_grid_col_of_cell`); при `cell >= line_cells` —
  `caret_col = len`, `caret_voff = cell - line_cells`.
- `lineCells(row)` — `brd_grid_line_cells_bounded` с бюджетом
  `BRD_GRID_MARK_CELLS` (Swift-константа 65536); fallback на `caret_cell -
  caret_voff`/byteCol, как в Windows.
- `setCaret` по-прежнему снимает виртуальность (`caret_cell=-1`,
  `caret_voff=0`) — единственный путь её снятия.
- `goalOfCaret` уже читает `caretCell()`; менять не нужно.
- `setVspace(_:)`: при выключении виртуальную каретку клампить к EOL; при
  включении — только флаг. `setWrap(true)` клампит виртуальную каретку и
  (в D2) роняет BLOCK.
- `clampToDocument`/`applyForeignEdit`: сохранять `caret_voff` и
  `caret_cell` при vspace; ядро `brd_view_apply_edit` уже восстанавливает
  `caret_cell` строки каретки. Виртуальность снимается только при
  исчезновении строки.
- `capturePersist` уже пишет `caret_cell` + `BRD_VIEW_HAS_CELL`;
  `restorePersist` восстанавливает виртуальную клетку через `setCaretCell`,
  если vspace on, `!wrap` и `caret_cell > line_cells`; иначе clamp к EOL.

**Движение.**
- Left/Right при vspace — шаг клеткой: `caret_cell` (или `cellOf` для
  обычной каретки) ±1; при клетке внутри текста `caret_col` по
  `colOfCell`; на/за EOL — `setCaretCell`.
- Up/Down/Page при vspace — после выбора строки: `goalCell > lineCells`
  → `setCaretCell(row, goalCell, len)`, иначе `setCaretCell(row, goal,
  colOfCell)`.
- End — `setCaret(row, len)` (один такт); Home — `setCaret(row, 0)`;
  wordLeft/wordRight от виртуальной позиции — сначала `setCaret(row, len)`,
  затем обычный word-step.
- `placeCaret` (клик) без wrap при vspace: `cell > lineCells` →
  `setCaretCell(row, cell, len)`; иначе `setCaretCell(row, cell,
  colOfCell)`; при vspace off — прежний `setCaret`.
- Extend (Shift): `brd_view_set_stream(anchor, caret_col)` — конец
  клампится к EOL, виртуальная каретка остаётся клеточной (Windows E3).

**Правки.**
- `insertPlainText`: виртуальная каретка → паддинг `caret_cell - lineCells`
  пробелов + текст одним `brd_doc_insert_external_bytes` (одна undo).
- `insertTab`: виртуальная → паддинг + пробелы до стопа (Spaces) или
  паддинг + `\t` (Tabs), одна запись.
- `pasteText`: в первый piece блоба добавить паддинг (одна группа/запись).
- Enter/Backspace/Delete — по правилам §0; Enter не меняется.
- `applyForeignEdit`/`clampToDocument` — сохранять `caret_voff`.
- `ensureVisible`/`clampScroll`/`EditView.applyScrollFloats`: `maxH`
  включает `caret_cell + 1`, когда vspace и каретка виртуальна, иначе
  `h_scroll` клампится раньше, чем каретка доскроллится.

**Overwrite.**
- `toggleOverwrite()`/`setOverwrite(_:)` — `view.overwrite`.
- `insertPlainText` при overwrite без выделения: для каждого скаляра
  `brd_doc_overwrite_cp`; несколько скаляров — в одной `openGroup`, каждый
  EI в `noteEdit` (wrap/sibling). На виртуальной позиции overwrite = insert
  (паддинг + cp).
- `EditView`: Insert (`NSInsertFunctionKey`) и ⌥⌘O; пункт Edit → Overwrite
  Mode с validation/state; статус-бар — префикс `OVR` в позиции.
- Overwrite-paste (затирание кластеров) — D2 вместе с column clipboard.

**Настройки.**
- `MacSettings.vspaceOverrides: [String: Bool]`; INI `[indent]
  vspace.<ext> = 0|1` (version 1 не меняется, старые файлы читаются).
- Effective: override по расширению (lowercase) → иначе
  `brd_indent_defaults(brd_lang_from_path(path)).vspace` (txt/без
  расширения — off, остальные — on). Untitled — ключ `vspace.untitled`.
- View → Virtual Space (checkbox, state из активной панели); toggle
  пишет override и применяет к обеим панелям. При open/New/install
  `applyVspace()` после sync layout.
- `SettingsStore.load/save` — динамические ключи через `withCString`;
  `clamp` не нужен.

**Рендер/статус.** Каретка уже рисуется по `caretCell()`; при vspace
`caretScreenCell` уходит за текст, клип по `textOrigin` сохраняется.
Статус `Col` уже берёт `caret_cell` при cell-first; добавить `OVR`.
Crosshair-колонка/строка — по `caretScreenCell`, без изменений.

**Тесты D1.** Right/Left по клеткам за EOL и обратно; клик правее текста;
Up/Down goal на коротких строках; End; Backspace-шаг; Delete-склейка;
ввод/paste/Tab с паддингом (байты точные, одна undo); Enter на виртуальной
колонке без паддинга (N×Enter → пустые строки); wrap-policy (virtuality
снимается, клик/End клампятся); persist round-trip виртуальной клетки;
sibling сохраняет `caret_voff`; overwrite (замена ASCII/CJK/wide, ввод за
EOL, undo одной записью); per-ext resolve/INI round-trip.
Рендер: caret за EOL и внутри wide-глифа в offscreen-пикселях.

## 3. D2 — BLOCK и column clipboard

**Состояние.** `blockAnchorRow/blockAnchorCell` в `EditState`; `view` —
`BRD_SEL_BLOCK`, `blk_r0/c0/r1/c1` (клетки). `captureSnapshot` уже несёт
блок-поля; `restoreSelection` перестаёт отбрасывать `isBlock` —
восстанавливает прямоугольник через `brd_view_set_block` и активную
клетку. `dropBlock()` возвращает STREAM-каретку в активный угол.

**Создание/движение.** Alt+Shift+←/→/↑/↓ — `blockMove` (клетки, границы
документа); Alt+drag — блок; Shift+click при активном блоке — расширение;
обычный drag — stream. `blockSetActive(row,cell)` ставит `caret_cell`,
`caret_col` по `colOfCell`, goal. Под wrap BLOCK недоступен.

**Рендер.** В `EditView.draw` — прямоугольные rect'ы по строкам
`blk_r0..blk_r1`, клетки `c0..c1` (клип по h_scroll/gutter, vspace —
пустые клетки тоже); каретка — по активному углу; каретки оси (D3) — bar
на каждой строке. `RowPainter` принимает block-rect'ы отдельно от stream.

**Правки.**
- Ввод поверх BLOCK — per-row series через `brd_doc_replace_spans`
  (payload в каждую строку, таб/wide по правилам E6), одна undo.
- Cut/Delete — per-row удаление прямоугольника, одна undo; undo
  возвращает блок.
- Tab — зона отступов: `brd_doc_indent_range` по строкам; текстовая зона:
  замена прямоугольника шагом (indent/outdent), как Windows.
- Copy — `win_block_copy_text`-порт: vspace on/off, полный/разрезанный
  таб, wide, добивка; пишет `NSPasteboard.string` + `vscode-editor-data`
  (`version:1,isBlock:true,multicursorText:[...]`), stream copy снимает
  маркер.
- Paste — detection маркера (JSON), матрица §0; для BLOCK — per-row
  replace или full-дубль; в каретку — колоночная вставка с правой
  добивкой/EOF; под wrap — по логическим строкам.
- Plain paste ⌘⇧V — игнорирует маркер, full на BLOCK.
- Overwrite-paste — затирание кластеров по строке, EOL не ест.

**Sibling/undo.** `brd_view_apply_edit` для BLOCK снимает selection;
sibling после чужой правки — STREAM. Undo pre-snapshot с BLOCK возвращает
прямоугольник; post — по типу операции (BLOCK или каретка).

## 4. D3 — zero-width ось

- Ось — BLOCK с `blk_c0 == blk_c1`, `blk_r0 < blk_r1`; Alt+Shift+↑/↓
  создаёт/двигает, Alt+Shift+←/→ расширяет в прямоугольник.
- Каретки выводятся из строк оси и общей клетки; активная — `caret_cell`;
  короткие строки виртуальны (vspace on), при vspace off — кламп к EOL.
- Ввод/Tab — `brd_doc_replace_spans` по строкам (таб режется, wide не
  разрезается, за EOL — паддинг), клетка оси сдвигается на ширину payload.
- Backspace/Delete — серия по строкам, таб теряет клетку, wide целиком;
  границы строк склеивают, ось схлопывается в одну каретку.
- Enter — расщепление каждой строки по общей клетке, снизу вверх, одна
  undo, схлопывание.
- End/Home — схлопывают BLOCK в ось; paste N==M/1 — по строкам, N≠M —
  full-дубль и схлопывание.
- Отрисовка — caret-bar на каждую видимую строку, нулевая ширина не
  расходует слоты selection-fill.

## 5. Критерии приёмки

- Клик/стрелки за EOL при vspace; ввод/paste/Tab материализуют паддинг
  одной undo; Enter не материализует; wrap снимает виртуальность.
- vspace per-extension: txt off, .c on по умолчанию; переключение
  View → Virtual Space переживает перезапуск; файл другого расширения
  получает свой дефолт.
- Overwrite: Insert/⌥⌘O, `OVR` в статусе, замена кластера, wide/CJK,
  виртуальная позиция.
- BLOCK: Alt+Shift/Alt+drag/Shift+click, прямоугольник и каретки, copy/
  cut/delete/ввод/Tab одной undo, vspace on/off, wrap off.
- Column clipboard: round-trip внутри bred4; вставка из VS Code по
  `vscode-editor-data`; N==M/1/N≠M; plain ⌘⇧V; правая добивка; EOF.
- Ось: создание, ввод/Backspace/Delete/Enter/paste на всех строках,
  схлопывание, undo.
- `ctest -LE perf` зелёный; GUI-приёмка — по разрешению автора.

## 6. Риски

- **vspace + wrap:** не оставить путей, где `caret_cell` утекает в wrap-
  раскладку; включать vspace-ветки только при `!wrap`.
- **Sibling:** `caret_voff` теряется при clamp/undo — тесты на чужую
  правку и на undo после материализации.
- **BLOCK + undo:** pre-snapshot должен нести прямоугольник; иначе undo
  после блочной правки вернёт STREAM.
- **Мега-строки:** не вызывать `brd_grid_line_cells` в горячем пути;
  bounded + `caret_voff`.
- **Column paste:** full-дубль и правая добивка создают структурные
  вставки; EI-цепочка/sibling/wrap-уведомления обязательны.
- **Axis:** серии правок снизу вверх; после склейки/Enter ось схлопывается
  осознанно.
- **Герметичность:** vspace/overwrite/BLOCK-тесты — headless; clipboard
  форматы — только строки/швы, `NSPasteboard` в GUI-приёмке.

## 7. Верификация

```sh
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure --no-tests=error
```

GUI — только по разрешению автора: временный `.app`, vspace за EOL,
overwrite, BLOCK/ось, column paste из VS Code, закрытие и `pgrep`.
