## 2026-11-17 — Paste: конверсия отступов

**Семантика (решения автора).** После успешной вставки ведущий пробельно-табовый прогон вставленных строк приводится к стилю документа автоматически, без диалога, двумя undo-шагами. Целевой стиль фиксируется **до** вставки: explicit `indent_mode`, иначе Auto по строке-приёмнику; если непустых образцов нет — не конвертировать (иначе «ничьи → табы»). Первая вставленная строка конвертируется только при вставке в col 0; последующие строки всегда начинаются с col 0. Внутристрочное выравнивание не трогается, исходные табы считаются по `doc->tab_size`, пустые/whitespace-only строки пропускаются. Вставка остаётся первой undo-записью; конвертация — отдельная вторая, только при реальных отличиях. Отказ конвертации после вставки — multi-step-конвенция: вставка остаётся, лог/тост.

**Ядро.** `brd_doc_indent_style` — explicit mode или Auto по [row-1, row+1], false = образцов нет; `brd_doc_indent_spaces` теперь обёртка над ним (поведение сохранено). `brd_doc_convert_indent` строит per-row спаны ведущего прогона (в пробелы — по клеткам; в табы — полные стопы + остаток) и применяет их одной series-записью через `brd_doc_replace_spans`; whitespace-only строки и неизменные прогоны пропускаются, `ei->is_series` false при отсутствии отличий. Это же примитив для будущего Convert indentation.

**Платформа.** `win_edit_cmd_paste` берёт стиль после удаления выделения и до tab-split/вставки, затем после `edit_txn_finish` конвертирует строки `[row, row+nseg-1]` (первая — только при `ins_col == 0`). Конвертация идёт отдельной группой с pre/post snapshots, каретка мапится через series, sibling получает series-нотификацию; при OOM — тост, вставка остаётся.

**Тесты.** `Edit.PasteSpacesIntoAutoTabsConvertsInsertedLines`, `PasteTabsIntoAutoSpacesConvertsInsertedLines`, `PasteMidLineKeepsFirstLineIndent`, `PasteAutoWithoutSamplesDoesNotConvert`, `PasteOverSelectionConvertsInsertedLines`, `PasteAtVirtualCellConvertsFollowingLines`, `PasteIndentConversionUnderWrap`, `PasteIndentConversionMapsSiblingCaret`; core `DocFixture.ConvertIndentRowsToSpacesAndTabs`, `ConvertIndentNoChangeIsNotAnUndoRecord`, `IndentStyleReportsAutoSamples`.

**Верификация.** `build.bat Debug`; `test.bat fast` 50/50 (~20 с); `gate.bat` 51/51 + perf 3/3 (stress 13,8 с); edit-набор 248/248. Release/ASan не запускались. Доки: PLAN.md (paste закрыт), plan_vspace_tabs (этап закрыт), ARCHITECTURE §10, keys.md (Ctrl+V), REQUIREMENTS Т13 (статус).

## 2026-11-17 — Handoff после E6/paste

`docs/notes/handoff_after_paste_2026-11-17.md`: состояние после E6 и paste-конверсии, инварианты, точки в дереве (новые `brd_doc_replace_spans`, `brd_doc_indent_style`, `brd_doc_convert_indent`, `win_edit_block.c`, paste-конверсия), решения для Convert indentation (меню, scope, tab size, каретка/выделение, wrap/vspace), тест-план и открытые хвосты. Ссылка добавлена в PLAN.md (пункт Convert indentation).
