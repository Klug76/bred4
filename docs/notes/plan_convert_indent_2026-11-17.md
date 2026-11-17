# План: Convert indentation (Edit-меню), 17.11.2026

Реализовано в тот же день. Ниже — зафиксированные решения и карта правок.

## Решения (автор, 17.11.2026)

1. **Меню.** Edit → Convert Indentation → To Spaces / To Tabs (подменю,
   переиспользуется в контекстном меню панели). На пустом документе серый
   весь popup (как Reload As).
2. **Scope.** Stream-выделение — его строки (строка, где выделение кончается
   в col 0, не входит, как в `indent_lines`); без выделения — весь документ.
3. **BLOCK.** Конвертируются строки прямоугольника, сам прямоугольник
   остаётся: конверсия сохраняет визуальную ширину ведущего прогона, поэтому
   клеточные координаты углов и `banchor` не меняются. Соответствует правилу
   E6 «блочные операции держат блок».
4. **Whitespace-only строки.** Конвертируются наравне с текстовыми: to tabs —
   полные табы + остаток пробелами (6 пробелов при tab_size 4 → `\t  `),
   to spaces — все клетки пробелами. Пустые строки пропускаются.
5. **Trailing whitespace не трогается** — это отдельная будущая команда
   (Trim trailing whitespace), а не часть Convert indentation.

## Ядро

- `brd_doc_convert_indent` получил флаг `bool include_ws_only` (после
  `to_spaces`). Прежнее поведение — `false` (paste-конверсия не меняется).
  Условие пропуска: `run == 0 || cells == 0`; `run == line_len` пропускается
  только при `include_ws_only == false`.
- Остальная семантика примитива не менялась: ведущий прогон от col 0, ширина
  по таб-стопам `doc->tab_size`, memcmp-пропуск уже целевых байтов, одна
  запись `BRD_OP_REPLACE_SPANS`, нет отличий — нет записи.

## Платформа

- `BRED4CMD_CONVERT_SPACES` / `BRED4CMD_CONVERT_TABS` (`win_edit.h`).
- `convert_indent_lines(st, to_spaces)` в `win_edit_edit.c` рядом с
  `indent_lines`:
  - диапазон: BLOCK (`blk_r0..blk_r1`), stream (`stream_selected_rows`),
    иначе `0..line_count-1` с защитным клампом;
  - undo: `sel_snap_of` + `brd_doc_begin_group_pre` / `brd_doc_end_group`
    вокруг вызова примитива (pre-snapshot нужен, чтобы undo вернул
    выделение);
  - `!ei.is_series` → выход: записи и нотификации нет;
  - `wrap_note_edit(st, &ei)` до `finish_caret`: для series он инвалидирует
    конвертированные строки в кэше переносов (клеточные разрывы те же, но
    байтовые смещения рядов изменились); при выключенном wrap — no-op;
  - BLOCK: `block_set_active(caret_row, caret_cell)` — пересчёт байтовой
    колонки активного угла, прямоугольник не двигается;
  - stream/документ: `brd_view_apply_edit` (каретка + оба угла выделения,
    сохраняет `caret_cell/voff`) и `brd_view_apply_edit_point` для
    `st->anchor_*`; затем `set_caret_cell`/`set_caret` для goal/bracket,
    `finish_caret`;
  - `brd_doc_group_post_sel` + `win_edit_notify_doc_changed`.
- Меню: `IDM_EDIT_CONVERT_SPACES/TABS` + `IDM_EDIT_CONVERT_MENU` (id popup-а
  через `SetMenuItemInfoW(MIIM_ID)`, как у Reload As); серый popup при
  `!win_session_has_text`; `WM_COMMAND` → `active_pane_command`.
- Клавиш и записей в HACCEL нет: команда только из меню и контекстного меню.

## Тесты

- Core: `DocFixture.ConvertIndentWhitespaceOnlyRows` (флаг false не пишет
  запись; true конвертирует пробельные строки в обе стороны, undo
  байт-в-байт).
- Edit: `ConvertIndentWholeDocToSpaces`, `ConvertIndentSelectionToTabs`,
  `ConvertIndentSelectionEndingAtCol0`, `ConvertIndentNoChangeIsNoop`,
  `ConvertIndentWhitespaceOnlyRows`, `ConvertIndentBlockKeepsRectangle`,
  `ConvertIndentKeepsVirtualCaret`, `ConvertIndentUnderWrap`,
  `ConvertIndentEmptyDocIsNoop`.
- Perf: `Edit.MegaConvertIndentCost` — 200k строк `"    x"` → tabs;
  Debug ≈160 мс, нестрогий порог 400 мс (строгий только в perf-прогоне).

## Верификация

`build.bat Debug` → `test.bat fast` (51/51) → `gate.bat`. Release/ASan — по
указанию автора. Ручная UI-приёмка подменю — за автором.

## Зафиксированные кандидаты (не в этом этапе)

- Trim trailing whitespace — отдельная команда (решение автора 17.11).
- ~~Paste-конверсия не вызывает `wrap_note_edit` после своей серии.~~
  **Исправлено 17.11**: после успешной конверсии её series-нотификация проходит
  через `wrap_note_edit` до `win_edit_after_edit` — конвертированные строки
  инвалидируются, `content_version` кэша обновляется, и следующий sync не
  сбрасывает раскладку целиком. Тест `Edit.PasteConversionInvalidatesWrap`
  (байт↔клетка конвертированной длинной строки совпадает с grid-картой),
  стоимость — `Edit.MegaPasteConversionCost` (20k строк под wrap, Debug ≈65 мс).
