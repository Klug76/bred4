# План: cell-first каретка при неизвестном числе клеток строки

Фикс по находке M9.8b. Отказ line-map на мега-строках — штатный сигнал
«точное число клеток неизвестно» (`BRD_GRID_LINE_LIMIT=8000`,
`BRD_GRID_MARK_CELLS=65536`), но mac-слой трактовал его как «каретка за
EOL»: `setCaretCell` подставлял `cells = cell`, а `colOfCellWrapped`
превращал `UINT32_MAX` в `line_len`. В результате установка клетки 0 на
мега-строке уводила каретку в конец, а каждый шаг после этого шёл
`snap_col → cluster_walk` от начала строки (213 мс на 2.35 МБ).

**Статус: выполнено 19.11.** Core: `brd_grid_col_of_cell` больше не
зовёт unbounded `brd_grid_line_cells`; на stale-мега-строке без
доказуемого конца возвращается `UINT32_MAX`. Mac: `colOfCell` optional,
`setCaretCell` при неизвестном счётчике ставит по byteCol/клетке 0/окну
и отказывает вместо EOL. Новые тесты: `col_of_cell_mega_line_stays_bounded`,
`col_of_cell_stale_mega_line_refuses` (walk-stats: ни одного whole-line
счёта), `testMegaLineCellFallbacks`, perf-гейт `mega_caret` (медиана
0.01 мс). Debug 44/44, strict perf зелёный, Release 44/44 + strict perf
(0.45 с); Release-каталог удалён.

## 0. Контракт

- «Неизвестно» ≠ «конец строки». Ветка virtual/EOL допустима только при
  **известном** точном счёте клеток.
- `brd_grid_col_of_cell` больше не вызывает unbounded
  `brd_grid_line_cells` на мега-строке: сначала bounded-счётчик, затем
  goal-anchored окно. `UINT32_MAX` — «разрешить не удалось»;
  `line_len` — только когда конец доказан (счётчик известен или окно
  дошло до конца строки).
- mac `colOfCell`/`colOfCellWrapped` возвращают optional; вызывающие при
  `nil` сохраняют текущую позицию, а не прыгают в EOL.

## 1. Core

`brd_grid_col_of_cell`:

1. `cell <= 0 → 0` (без карт).
2. `brd_grid_line_cells_bounded(doc,row,BRD_GRID_MARK_CELLS,&cells)`:
   если счётчик известен и `cell >= cells` → `line_len`.
3. Иначе — `cmap_entry_at_cell` (goal-anchored окно).
4. Если окно не покрыло клетку, но его последняя запись заканчивается на
   конце строки и `cell` за ней — `line_len` (конец доказан окном).
5. Иначе — `UINT32_MAX`.

Комментарий в `brd_grid.h` обновляется. Win32-файлы не трогаются;
`win_edit_view.c:col_of_cell` уже превращает `UINT32_MAX` в `-1`, а
`set_caret_cell` сохраняет старое поведение для известных счётчиков.
Cell-first fallback Win32 остаётся его собственным backlog-пунктом.

## 2. Mac-слой

- `EditState.colOfCellWrapped`/`colOfCell` → `UInt32?`.
- `EditState.setCaretCell`:
  - известный счётчик и `cell < count` — как раньше (byteCol → окно);
  - известный счётчик и `cell >= count` — virtual/EOL как раньше;
  - счётчик неизвестен — `byteCol`, `cell == 0` или goal-окно; при
    успехе — in-line (для vspace cell-first без padding), при неудаче —
    `false`, каретка не двигается. Никакой подстановки EOL.
- `placeCaret`: `nil` → `false` (клик не меняет каретку); vspace
  использует `lineCellsBounded`, а не unbounded `lineCells`.
- `wrapMoveToVisual`, вертикальные переходы по `goalCell`, tooltip,
  `characterIndex(for:)` — обработка `nil` (сохранить колонку / вернуть
  пустой tooltip / отдать текущую каретку).
- `Home`/`End` в wrap берут `wr.start_byte`/`wr.end_byte` напрямую —
  cell→col там не нужен вовсе.

## 3. Тесты

- `test_brd_grid`: stale мега-строка (30 КиБ, таб):
  `col_of_cell(0)==0`, `col_of_cell(5)==5`,
  `col_of_cell(20003)==20000`, клетка чуть за EOL → `line_len`,
  далёкая → `UINT32_MAX`; во всех вызовах
  `line_cells_clusters` не растёт (нет whole-line счёта).
- `test_edit_mac`: `setCaretCell(0, -1)` на мега-строке → колонка 0, не
  virtual; `cell 5` → колонка 5; неразрешимая клетка → `false` и
  каретка не двигается; известный `byteCol` побеждает клетку; vspace
  cell 0 → `caret_cell=0, voff=0`.
- `test_perf_mac`: новый гейт `mega_caret` — 12 установок клетки на
  свежей мега-строке, медиана < 20 мс, worst < 100 мс (до фикса ~213 мс
  на вызов).

## 4. Верификация

- Debug: сборка без предупреждений, `ctest -LE perf` — 44/44.
- Strict perf: `ctest -L perf` — зелёный, 5 повторов для стабильности.
- Release: отдельный `build-release`, сборка и `ctest -LE perf` — 44/44,
  strict perf; каталог удаляется.
- `memo/facts-macos.md` и журнал.

## 5. Риски

- **Смена контракта `colOfCell`** — проверяется компилятором; все
  вызывающие в mac-слое перечислены и обработаны.
- **Поведение для клетки за пределами строки** меняется с «EOL» на
  «отказ/без движения» — это и есть цель; на коротких строках счётчик
  известен, поведение прежнее.
- **Win32** не трогается; core-изменение для известных счётчиков
  эквивалентно старому, для stale-мега-строк убирает лишний O(line)
  проход и может вернуть `UINT32_MAX` там, где раньше был `line_len`.
  `win_edit_view.c` уже обрабатывает `UINT32_MAX` как `-1`.
