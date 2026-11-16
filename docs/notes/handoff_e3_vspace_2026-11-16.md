# Handoff: E3 — Virtual space за концом строки (16.11.2026)

E1 и E2 закрыты и приняты гейтом: `tab_size` по документу, режим отступа
Auto/Spaces/Tabs, секция `[indent]`. Все гейты зелёные: `test.bat fast`
50/50, `gate.bat` 51/51 + perf 3/3. E3 — **только каретка за концом
строки**; полный Т13 (внутри таба и широких кластеров) — E4, автоотступ
на Enter — E5, vertical selection — E6. Общий план —
`docs/notes/plan_vspace_tabs_2026-11-16.md`. Согласованные решения:
**Enter не материализует пробелы**; под wrap vspace выключен; выделение
остаётся байтовым и клампится у EOL; BLOCK не трогаем.

## 0. Уже готово (не переделывать)

- Ядро: `BrdDoc.tab_size`, `BrdDoc.indent_mode`, `brd_doc_set_tab_size`,
  `brd_doc_set_indent_mode`, `brd_doc_indent_spaces` (brd_doc.c).
- Prefs: `WinTypeSyntax.vspace` (уже −1/0/1), INI `[indent]
  vspace.<ext>@<syntax> = on|off` — **parse/serialize/equality уже есть**;
  `BrdIndentPrefs.vspace` (brd_indent.h); resolver
  `win_prefs_indent_for_ext_ex/-for_path_ex` возвращает vspace; дефолт —
  txt off, остальные on (`brd_indent_defaults`).
- Диалог: `IDC_SETTINGS_VSPACE_TYPE` (2152) уже стоит в группе Indentation,
  init выставляет CheckDlgButton из resolved vspace; в .rc он ещё
  `WS_DISABLED`; в collect блока для vspace нет.
- Pane: `win_edit_set_tab_size`, `win_edit_set_indent_mode`; при Apply
  `settings_apply` уже вызывает `indent_policy_apply()` безусловно.
- Тестовые швы: `win_edit_debug_view` (отдаёт BrdView, включая
  `caret_cell`), `win_edit_debug_click`, `win_edit_debug_goal`,
  `win_edit_debug_metrics`, `win_edit_debug_set_selection`,
  `win_edit_debug_focus/modifiers`. Клик в тестах уже эмулируется через
  `WM_LBUTTONDOWN` (test_edit_win32.c:138, 817, 1319).

## 1. Представление и инварианты

Незыблемое: `caret_col <= line_len`; виртуальная позиция — это
`caret_cell > line_cells(row)` при `caret_col == line_len` (STREAM).
`caret_cell` (`BrdView`, brd_view.h:39) уже персистится через
`BRD_VIEW_HAS_CELL` (brd_view_persist.h:15).

Добавить в `BrdView` (brd_view.h, рядом с `wrap`):
- `bool vspace;` — политика панели (как `wrap`: display-флаг, не
  персистится);
- `int32_t caret_voff;` — виртуальное смещение `caret_cell - line_cells`
  на момент установки (0 = не виртуально). Нужно для
  `brd_view_apply_edit` (см. §4), потому что после правки в sibling-панели
  старых клеток строки уже нет.

Новый pane-хелпер в `win_edit_view.c` (рядом с `set_caret:630-649`):

`void set_caret_cell(EditState *st, int row, int32_t cell, int byte_col,
bool update_goal)`:
- clamp row; `len = brd_doc_line_len`; `cells = brd_grid_line_cells(doc,row)`;
- если `cell < (int32_t)cells` → `set_caret(st,row, byte_col_or_resolved, update_goal)` (виртуальность снимается);
- иначе `caret_row=row`, `caret_col=min(byte_col,len)`,
  `caret_cell=max(cell,cells)`, `caret_voff=caret_cell-cells`,
  affinity START; `goal_of_caret` при update; `bracket_refresh`.
`set_caret` дополнить: `caret_cell = -1; caret_voff = 0;`

`goal_of_caret_impl` (win_edit_view.c:572-601): для STREAM без wrap —
если `caret_cell >= 0`, goal = `caret_cell` (ветка как у BLOCK), иначе
`brd_grid_cell_of_col`.

`brd_view_assign` (brd_view.c): `vspace`/`caret_voff` — часть display-
состояния: при `keep_display` сохранять dst-шные, иначе копировать.

## 2. Движение

`exec_move` (win_edit_move.c:110-345). Ввести локальные `int32_t vcell=-1`
и в конце: `vcell >= 0 ? set_caret_cell(st,row,vcell,len,update) :
set_caret(st,row,col,update)`.

- **CHAR_RIGHT**: при `col == len && !wrap_on(st) && v->vspace` —
  `vcell = (caret_cell >= 0 ? caret_cell : cells) + 1` (на любой строке,
  включая последнюю). Иначе — существующая логика (переход на след. строку).
- **CHAR_LEFT**: если виртуально (`caret_cell > cells`) —
  `vcell = caret_cell - 1`; если `vcell >= cells` остаёмся виртуальными
  (`col=len`), иначе `col = col_of_cell(st,row,vcell)` и обычный `set_caret`.
  Прочие случаи — как сейчас (в т.ч. переход на конец предыдущей строки).
- **LINE_UP/DOWN/PAGE_*/SCREEN_***: после `col_of_cell(st,row,goal_cell)`,
  если `!wrap && vspace && goal_cell > cells` → `vcell = goal_cell`
  (колонка сохраняется, каретка визуально не прыгает).
- **LINE_END** (win_edit_move.c:304-320): без wrap и `col < len` — как
  сейчас (`col=len`). Если `col == len && vspace` — двухтактный End:
  `vcell = h_scroll + visible_cells(st) - 1`, не меньше текущего
  `caret_cell`/`cells`; это «последняя видимая клетка вьюпорта».
  Под wrap и в DOC_END — без изменений.
- **Extend (shift)**: `brd_view_set_stream(anchor_row, anchor_col, row, len)`
  (конец выделения остаётся байтовым, у EOL), затем виртуальная каретка
  через `set_caret_cell`. Collapse-путь (127-151) не трогать.

`caret_scroll_cell` (win_edit_view.c:673-688): без wrap и
(`sel_mode==BLOCK` || `vspace`) при `caret_cell>=0` → `*cell = caret_cell`.

`max_scroll_h` (win_edit_view.c:486-494): `content = max(content,
vspace && !wrap && caret_cell>=0 ? caret_cell+1 : 0)` — чтобы
`ensure_caret_visible` мог доскроллить до виртуальной клетки.

**Клик** (`edit_mouse_down`, win_edit_input.c:958-1017), обычная ветка
(1002-1014): после `pixel_to_point` взять
`cell = (int32_t)cell_of_client_x(st,x)`; если `!wrap && view.vspace &&
cell > cells(row)` → `set_caret_cell(st,row,cell,len,true)` и
`anchor_col = len`, `banchor_cell = cell`; иначе как сейчас.
Драг (`drag_update`) не менять — выделение байтовое, конец клампится.

## 3. Рендер

- `caret_geom` (render/win_edit_renderer_d2d.c:1342-1385): в non-BLOCK
  ветке перед обычным путём: если `!view_wrap(view) && view->vspace &&
  view->caret_cell >= 0` — формула как у BLOCK:
  `x = origin_x + (caret_cell - h_scroll)*cell_w`, ширина `cell_w`;
  return. BLOCK-ветку не менять.
- `ensure_caret_visible`/`caret_scroll_cell`/`max_scroll_h` — из §2.
- Selection/caret blink/EOL markers — без изменений (выделение байтовое;
  виртуальные клетки не подсвечиваются).

## 4. Материализация и правки

Хелпер в win_edit_edit.c:
`static bool caret_is_virtual(EditState *st)`:
`!wrap_on(st) && view.vspace && sel_mode==STREAM && caret_cell>=0 &&
caret_cell > brd_grid_line_cells(doc,caret_row)`.

- **Ввод символа / overwrite** (`type_cp`, win_edit_edit.c:311-371):
  при виртуальной каретке и без выделения — одной операцией
  `brd_doc_insert_bytes` вставить `pad = caret_cell - cells` пробелов
  **плюс** байты cp (закодировать cp в UTF-8; если готового энкодера нет,
  добавить локальный `static uint32_t utf8_put(uint8_t*, uint32_t cp)`).
  Это одна undo-запись и один `BrdEditInfo` — sibling-панели получают
  корректный маппинг. Overwrite на виртуальной позиции = тот же insert
  (перезаписывать нечего). С выделением — существующий путь txn.
- **Paste** (win_edit_clipboard.c:512-573): при виртуальной каретке
  добавить pad в первую часть блоба (расширить `paste_blob_build`/
  подготовку первой сегментной части на `pad` пробелов), чтобы остался
  **один** `brd_doc_insert_block` и одна undo-группа. Если проще двумя
  операциями в `edit_txn`-группе — связать `BrdEditInfo pad; pad.next=&rins`
  (как delete+insert сегодня), но один undo обязателен.
- **Enter** (`type_enter`, win_edit_edit.c:374-410): **не менять**.
  `brd_doc_enter(row, col)` при виртуальной каретке получает `col=len`,
  делит строку по концу текста; байты старой строки не меняются,
  каретка — `(row+1,0)` от `brd_doc_enter`; виртуальность снимается
  (`after_edit` → `set_caret`).
- **Backspace** (`backspace`, win_edit_edit.c:545-585): если виртуально и
  `col > 0` → только `set_caret_cell(row, caret_cell-1, len, true)` +
  `finish_caret`, без правки; при `caret_cell-1 == cells` — обычный
  `set_caret(row,len)`. При `col == 0` (пустая строка) — существующая
  склейка со строкой выше.
- **Delete** (`delete_fwd`, 587-625): если виртуально и `col > 0` —
  no-op (нечего удалять; каретка на месте). При `col == 0` и `len == 0` —
  существующая склейка со следующей строкой.
- **Tab**: `tab_insert_spaces` (win_edit_edit.c:480-534) уже считает
  `n = tab_size - caret_cell % tab_size` и вставляет пробелы одним
  `brd_doc_insert_bytes` — при виртуальной каретке это сразу даёт pad до
  стопа. В режиме Tabs на виртуальной позиции — `type_cp(0x09)`
  (литеральный таб в конец текста, без паддинга).
- **Multi-pane** (`brd_view_apply_edit`, brd_view.c:254-297): BLOCK-ветку
  не трогать. Для STREAM: если `v->caret_voff > 0` и строка каретки жива —
  после штатного маппинга `caret_col` поставить `caret_col = line_len(row)`,
  `caret_cell = brd_grid_line_cells(doc,row) + caret_voff`; если строка
  исчезла/схлопнулась — снять виртуальность (`caret_cell=-1, voff=0`).
- **Persist/restore**: capture (win_edit_ctl.c:515-534) уже пишет
  `caret_cell` + `BRD_VIEW_HAS_CELL`. Restore (556-589 и
  `win_edit_restore_view_at_cell`:434-461): если `vspace` включён и
  `p->caret_cell > line_cells(row)` — восстановить через
  `set_caret_cell(row, caret_cell, len, true)`; иначе существующий путь
  (clamp к EOL). Порядок: политика применяется в `panes_set_doc` до
  restore-view — проверить на месте.

## 5. Настройки/UI

- `res/bred4.rc`: убрать `WS_DISABLED` у `IDC_SETTINGS_VSPACE_TYPE`.
- `win_dlg_settings.c`: в collect (рядом с блоком `indent.` mode) добавить:
  resolve `indent` → `want = IsDlgButtonChecked(pages[1],
  IDC_SETTINGS_VSPACE_TYPE)==BST_CHECKED`; при `want != indent.vspace` —
  `win_prefs_set_indent_syntax(values, ext, syntax, 0, -1, want)`.
  Init уже корректен (CheckDlgButton из resolved vspace).
- `win_main.c` `indent_policy_apply`: добавить
  `win_edit_set_vspace(g_panes[i], indent.vspace)`.
- Pane setter `win_edit_set_vspace(HWND,bool)` (win_edit_ctl.c/.h):
  `view.vspace = on`; при выключении — если каретка виртуальна, `set_caret(
  row, len)`, `goal_of_caret`, reveal/invalidate.
- `win_edit_set_wrap` при включении wrap: виртуальную каретку клампить
  к EOL (`set_caret(row,len)`) — vspace под wrap не действует.

## 6. Тесты

- `test_edit_win32.c` (новый suite; включать vspace через новый сеттер):
  right/left шаги клетками и возврат в текст; клик правее текста
  (`win_edit_debug_click`) → `caret_cell > cells`, `caret_col == len`;
  двухтактный End (первый — EOL, второй — `h_scroll+visible_cells-1`,
  брать из `win_edit_debug_metrics`); Up/Down сохраняют goal; ввод/overwrite
  материализуют pad (байты точные, одна undo); paste с виртуальной позиции
  (одна undo, байты); Enter — без паддинга, `(row+1,0)`, N×Enter → пустые
  строки без хвостовых пробелов; Backspace/Delete по правилам §4 (в т.ч.
  Backspace на пустой строке склеивает); Tab Spaces/Tabs; wrap-политика
  (включение wrap снимает виртуальность, End клампится); BLOCK-регрессия;
  persist: capture → restore (новый HWND или `win_edit_restore_view_persist`)
  сохраняет виртуальную клетку.
- `test_brd_view.c`: unit на `brd_view_apply_edit` — виртуальная каретка
  сохраняет `caret_voff` при правке строки и при правке соседней строки.
- `test_brd_view_persist.c`: round-trip `caret_cell > line_cells`
  (флаг HAS_CELL).
- `test_edit_matrix_win32.c`: `InvariantSweep` — добавить измерение
  vspace {off,on} (в `open_text` + `win_edit_set_vspace`); инвариант
  `caret_col <= line_len` уже проверяется; undo/redo байт — как сейчас.
  Плюс несколько явных кейсов движения за EOL.
- `test_monkey_win32`/`monkey_split`: последовательности «движение →
  правка» при vspace (по возможности; если сложно — отдельные edit-кейсы
  обязательны).
- Перф: гейт `gate.bat` (perf 3/3) — виртуальная каретка не должна
  добавлять обходов строк (только `brd_grid_line_cells` из кэша).

## 7. Инварианты и риски

- `caret_col <= line_len` всегда; байты за EOL не появляются без действия;
  каждое действие — одна undo-запись; под wrap vspace выключен;
  селекция байтовая и клампится к EOL; BLOCK не изменяется.
- `set_caret` по-прежнему всегда снимает виртуальность — не оставлять
  обходных путей, где это ломает движение.
- Undo/redo восстанавливает байтовую каретку у EOL (операции хранят
  байты); виртуальная клетка после undo снимается — это осознанно.
- Mega-строки: движение/клик — O(1) (`brd_grid_line_cells` кэширован);
  материализация pad ограничена размером `caret_cell - cells`.
- Риски: off-by-one в двухтактном End; потеря виртуальности в
  sibling-панели без `caret_voff`; восстановление виртуальной клетки при
  `vspace off` (должен быть clamp к EOL).

## 8. Верификация

`build.bat Debug` → `test.bat fast` → `gate.bat`; в конце E3 —
`test.bat full` (Release/ASan — по явному указанию автора). Доки:
`docs/keys.md` (Virtual space включён; двухтактный End; Enter без
паддинга), `docs/ARCHITECTURE.md` (§каретка: виртуальная клетка и
`caret_cell`), `docs/PLAN.md` (закрыть пункт vspace/Т13-задел, очередь
E4–E6), memo.md. Ручная приёмка — Delphi-сценарии из
`docs/notes/vspace.md` (пустая строка, колонка 150; шаг по пустым
клеткам; двухтактный End), за автором.

## Решения по умолчанию (подтвердить при старте)

1. Delete на виртуальной позиции — no-op (каретка не двигается).
2. End-цель — `h_scroll + visible_cells - 1` (последняя видимая клетка),
   не меньше текущей.
3. Undo после материализации даёт байтовую каретку у EOL (виртуальность
   не восстанавливается).
4. Tab в режиме Tabs на виртуальной позиции — литеральный `\t` в конец
   текста, без паддинга.

## Уточнено при старте (16.11, решение автора)

1. **Delete** на виртуальной позиции — склейка со следующей строкой (как
   Delete в конце строки, VS Code-паритет), не no-op; на последней строке —
   no-op.
2. **End** — один такт: реальный конец текста, виртуальность снимается;
   второго такта (правый край окна) нет.
3. **Backspace** на виртуальной позиции — шаг на клетку влево без правки,
   в том числе на пустой строке; склейка с предыдущей строкой — только
   когда каретка уже физически в col 0.
4. **Паддинг** — только пробелы (ввод/paste/Tab/overwrite); Tab после
   паддинга вставляет литеральный `\t` (Tabs) или пробелы до стопа
   (Spaces), одной undo-записью.

## Карта файлов

- `src/core/brd_view.h/.c` — `vspace`, `caret_voff`, `brd_view_assign`,
  ветка STREAM в `brd_view_apply_edit`.
- `src/platform/win32/win_edit_view.c` — `set_caret_cell`, `set_caret`,
  `goal_of_caret_impl`, `caret_scroll_cell`, `max_scroll_h`.
- `win_edit_move.c` — right/left, vertical, двухтактный End, extend.
- `win_edit_input.c` — клик (обычная ветка `edit_mouse_down`).
- `render/win_edit_renderer_d2d.c` — `caret_geom`.
- `win_edit_edit.c` — `caret_is_virtual`, `type_cp`, `backspace`,
  `delete_fwd`, `tab_insert_spaces` (Tabs-ветка).
- `win_edit_clipboard.c` — pad в paste.
- `win_edit_ctl.c/.h` — `win_edit_set_vspace`, restore virtual.
- `win_main.c` — `indent_policy_apply`.
- `win_dlg_settings.c`, `res/bred4.rc` — включение checkbox 2152 + collect.
- tests: `test_edit_win32.c`, `test_edit_matrix_win32.c`,
  `test_brd_view.c`, `test_brd_view_persist.c`.
