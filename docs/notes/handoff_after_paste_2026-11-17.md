# Handoff: состояние после E6 и paste-конверсии отступов, 17.11.2026

E6 (BLOCK) и paste-конверсия отступов закрыты, гейт пройден. Следующий
кандидат — Convert indentation (Edit → To Spaces / To Tabs); Т14 остаётся
отдельным этапом. Ниже — что менять нельзя без причины, где лежат новые
примитивы и какие решения нужно зафиксировать до кода Convert indentation.

## 0. Что готово и проверено

- **E6 закрыт.** BLOCK-операции в cell-first модели: copy/cut/delete, ввод и
  Tab/Shift+Tab поверх прямоугольника; copy разворачивает табы в пробелы и
  добивает короткие строки/виртуальные клетки; краевой таб при правке режется
  на пробелы, частично выбранный wide-глиф исключается целиком; cut = copy +
  delete; undo возвращает сам блок. Все правки идут одной series-записью
  (`brd_doc_replace_spans`, `BRD_OP_REPLACE_SPANS`) — одна undo-группа и одна
  series-нотификация. Под wrap BLOCK недоступен; sibling-панель снимает BLOCK
  на чужой правке. Код — `win_edit_block.c`, `brd_doc_series.c`,
  `win_edit_clipboard.c`; детали — `archive/memo-full-2026-11-17c.md`.
- **Paste-конверсия закрыта.** После вставки ведущий пробельно-табовый прогон
  вставленных строк приводится к стилю документа. Целевой стиль фиксируется
  **до** вставки (`brd_doc_indent_style`: explicit mode, иначе Auto по строке-
  приёмнику; Auto без непустых образцов — не конвертировать). Первая строка —
  только при вставке в col 0; последующие всегда. Исходные табы считаются по
  `doc->tab_size`, внутристрочное выравнивание и whitespace-only строки не
  трогаются. Вставка — первая undo-запись, конвертация — вторая (нет отличий —
  записи нет). Общий примитив `brd_doc_convert_indent` (поверх
  `brd_doc_replace_spans`) предназначен и для будущего Convert indentation.
  Детали — запись «Paste: конверсия отступов» в `memo.md`.
- **Sibling intra-клетка при правке той же строки — принятое ограничение.**
  Решение автора 17.11: оставить как есть; при F6 каретка оказывается на конце
  таба, но остаётся внутри него. Не «чинить» без нового решения.
- **Верификация на 17.11:** `build.bat Debug`; `test.bat fast` 50/50 (~20 с);
  `gate.bat` 51/51 + perf 3/3 (stress ~13,8 с); edit-набор 248/248.
  Release/ASan не запускались, ручная приёмка — за автором.

## 1. Инварианты

- `caret_cell` — точная визуальная клетка (внутри таба/CJK/emoji и за EOL);
  `caret_col` — ближайшая байтовая граница кластера; `caret_voff` — смещение
  за EOL. Без vspace или под wrap клетка клампится к `line_len`.
- BLOCK — только клеточный прямоугольник `blk_r0/c0/r1/c1`; байтовые спаны
  выводятся на месте. Краевой таб режется, wide-глиф не разрезается (частично
  выбранный исключается целиком). Правка снимает BLOCK, кроме indent-сдвига.
- Все правки — через `brd_doc_*` с одной undo-группой и `BrdEditInfo`-цепочкой
  для sibling-панелей; для wrap помнить про `EditTxn.wrap_note`.
- На мега-строках не вызывать `brd_grid_line_cells`/`brd_grid_cell_of_col` без
  bounded-пути; `caret_voff` — предпочтительный источник паддинга.
- Paste: целевой стиль — до вставки; вставка и конвертация — две записи;
  первая строка конвертируется только при вставке в col 0; исходные табы — по
  `doc->tab_size`.

## 2. Точки в дереве

- **Ядро:** `brd_doc_replace_spans` (`brd_doc_series.c:359`) и
  `BRD_OP_REPLACE_SPANS` (`brd_history.h:115`) — per-row спаны с разными
  `new_len`/байтами, один history-op; undo/redo — `brd_doc_undo.c`.
  `brd_doc_indent_style` (`brd_doc.c:423`), `brd_doc_convert_indent`
  (`brd_doc_series.c:464`) — общий примитив конвертации ведущих прогонов;
  `brd_doc_indent_spaces` — обёртка над style.
- **Платформа:** `win_edit_block.c` — copy text (`:419`), delete (`:484`),
  replace (`:497`), Tab/Shift+Tab (`:640`). Clipboard BLOCK — `copy_selection`/
  `win_edit_cmd_copy`; paste-конверсия — `win_edit_cmd_paste`
  (`win_edit_clipboard.c:507`), захват стиля (`:564`), конвертация после
  `edit_txn_finish` (`:648`).
- **Тесты:** `Edit.Block*` (15), `Edit.Paste*` (12: 8 конверсионных + 4 общих),
  `Edit.MegaBlockCopyDeleteCost`, `Edit.PasteIndentConversionMapsSiblingCaret`;
  core `DocFixture.ReplaceSpansPerRowBytesAndUndo`,
  `ConvertIndentRowsToSpacesAndTabs`, `ConvertIndentNoChangeIsNotAnUndoRecord`,
  `IndentStyleReportsAutoSamples`.
- **Доки:** ARCHITECTURE §10, keys.md (Alt+Shift, Tab/Shift+Tab, Ctrl+V),
  PLAN.md (E6 и paste закрыты), plan_vspace_tabs, REQUIREMENTS Т12/Т13.

## 3. Convert indentation: решения до кода

1. **Место в меню.** Рекомендуется Edit → Convert Indentation → To Spaces /
   To Tabs (два пункта или подменю); альтернатива — Tools или один пункт с
   диалогом. Зафиксировать до реализации.
2. **Scope.** Выделенные строки; без выделения — весь документ. Строка, где
   выделение кончается в col 0, не входит (как в `indent_lines`). Если
   выделение покрывает часть строки — конвертировать строку целиком.
3. **Что конвертировать.** Только ведущий пробельно-табовый прогон; пустые и
   whitespace-only строки пропускать (текущее поведение
   `brd_doc_convert_indent`).
4. **Целевой tab size.** `doc->tab_size` (эффективное per-type значение),
   не глобальная настройка. Ширина смешанного прогона считается по
   `doc->tab_size`; to tabs = полные стопы + остаток пробелами — уже
   реализовано в `brd_doc_convert_indent`.
5. **Каретка и выделение.** Сохранять, не сбрасывать: мапить оба угла и
   каретку через series EI (`brd_view_apply_edit_point`) либо снимать/ставить
   snapshot. Одна undo-запись на команду; нет отличий — нет записи.
6. **Wrap/vspace.** Series-нотификация инвалидирует строки для wrap; vspace на
   ведущий прогон не влияет. Добавить тест с wrap и кареткой за EOL.
7. **Меню-шов и тесты.** Нужен тестовый шов вызова команды (как
   `win_edit_debug_tab`), проверка To Spaces/To Tabs на смешанных прогонах,
   selection/doc scope, undo/redo байт-в-байт, caret/selection, мега-строка.

## 4. Тесты, которые стоит добавить в следующий этап

- Matrix/core: Convert To Spaces/To Tabs на смешанных прогонах (`"  \t"`,
  `" \t  "`), whitespace-only строки, пустой документ, tab size 2/8.
- Edit-suite: selection scope (включая конец в col 0), весь документ, no-op,
  одна undo-запись, undo/redo байт-в-байт, caret/selection сохраняются,
  wrap/vspace, sibling-панель.
- Perf: Convert на мега-строке/большом документе без лишних полных проходов
  (ведущий прогон читается до первого непустого байта).

## 5. Верификация и доки

`build.bat Debug` → `test.bat fast` → `gate.bat`; в конце этапа — `test.bat
full`; Release/ASan — только по явному указанию. Доки по завершении:
ARCHITECTURE §10 (или отдельный раздел про indentation), PLAN.md (пункт
Convert indentation), keys.md (если появляются клавиши/меню), memo.md +
ротация. Ручная приёмка — за автором.

## 6. Открытые хвосты (не блокируют Convert indentation)

- Колоночная вставка/block paste из клипборда — Т14.
- Overwrite-каретка в CJK/emoji: альтернатива «блок + внутренний бар» —
  backlog PLAN.md, решение автора.
- Sibling intra-клетка при правке той же строки — принятое ограничение.
- Legacy wildcard override нельзя сбросить из диалога — осознанный
  компромисс.
- Ручная приёмка E6/paste и Release/ASan — за автором.
