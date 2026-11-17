# Аудит bred4 — 2026-11-17: E6 (BLOCK) + paste-конверсия отступов

Область: этап, закрытый `docs/notes/handoff_after_paste_2026-11-17.md` —
E6 (BLOCK-операции в cell-first модели) и paste-конверсия отступов.
Проверялись: ядро серии (`brd_doc_series.c`, undo-путь, маппинг каретки),
примитивы отступов (`brd_doc_indent_style` / `brd_doc_convert_indent`),
платформа (`win_edit_block.c`, `win_edit_clipboard.c` — paste), состав
тестов, документация; полный Debug-гейт. Старые слои (рендер, lex, find,
recovery) повторно не разбирались — для них вывод предыдущих аудитов и
текущий гейт.

Метод: статический разбор кода + сверка каждой заявленной в handoff точки
(файл:строка), grep-подсчёт тестов, `gate.bat` (Debug build + блокирующий
ctest + non-blocking perf). Пробник против собранных библиотек не
писался: единственная находка уровня P2 выводится прямо из кода и
семантики `brd_doc_insert_block`, воспроизведение — тривиальный тестовый
кейс (см. A1).

## Краткий вывод

- **P0 и P1 нет.** Правки транзакционны, undo/redo байт-в-байт, данные не
  теряются; OOM-пути не ломают документ.
- **Один P2 (A1)** — paste-конверсия при клипе с хвостовым EOL
  конвертирует ведущий прогон строки-хвоста приёмника: строки, в которую
  не вставлено ни одного байта. Кейс не покрыт тестами (все paste-тесты
  используют клипы без завершающего перевода строки). Позже новый
  block-monkey вскрыл второй P2 — A5 (кламп BLOCK-строки, см. реестр).
- **Три P3** — незадокументированное тай-правило Auto, дрейф числа тестов
  в handoff, недокументированный OOM-хвост paste.
- Все точки дерева из handoff §2 существуют и точны (расхождение ≤1
  строки); все названные тесты есть; доки этапа обновлены; гейт зелёный
  `51/51 + perf 3/3`, stress 13,72 с (handoff: ~13,8), edit-набор 248
  кейсов, сборка свежая (`ninja: no work to do`, бинарники новее
  исходников).
- Release/ASan и ручная GUI-приёмка не запускались (по правилам проекта —
  только по явному указанию) — за автором.

## Реестр находок

| ID | Приоритет | Где | Суть | Статус |
|---|---|---|---|---|
| A1 | P2 | `win_edit_clipboard.c:650-652` | Диапазон конверсии `[row .. row+nseg-1]` включает строку-хвост приёмника, когда клип кончается EOL (последний сегмент пуст): нормализуется ведущий прогон строки, в которую ничего не вставлялось | статический разбор |
| A2 | P3 | `brd_doc.c:444-449` | Тай в Auto (`spaces == tabs`) молча решается в пользу табов; поведение покрыто тестом, но не зафиксировано в ARCHITECTURE §10 / memo — а для Convert indentation handoff требует «решения до кода» | статический разбор |
| A3 | P3 | handoff §2, memo «Paste: конверсия отступов» | «Edit.Paste* (10, включая конверсию)»: фактически 12 тестов с префиксом `Paste` — 8 конверсионных + `PasteMultiLineIsOneUndoStep`, `PasteSplitsLinesAndUndoesAsOne`, `PasteEmpty×2`. Все названные тесты существуют, число — дрейф | проверено grep |
| A4 | P3 | `win_edit_clipboard.c:605-610` | При отказе `brd_doc_insert_block` (OOM) уже применённые шаги (удаление выделения, split краевого таба) остаются без вставки — осознанный компромисс (комментарий в коде), но в memo/handoff описана multi-step-конвенция только для отказа конверсии | статический разбор |
| A5 | P2 | `win_edit_move.c:423-424` | `exec_block_move` клампит строку только снизу: `Alt+Shift+↓` на последней строке строит BLOCK с `blk_r1 >= line_count` (прямоугольник за концом документа) | найдено block-monkey на сиде 0x12345678 |

## A1 подробно: хвостовая строка приёмника попадает в конверсию

`win_edit_cmd_paste` считает диапазон конверсии как `conv_r1 = row +
nseg - 1` (`win_edit_clipboard.c:650`), где `nseg` — число сегментов
клипа, включая последний после завершающего EOL. `paste_segments`
для клипа `"hi\r\n"` даёт 2 сегмента: `"hi"` и `""` — последний сегмент
пуст, и `brd_doc_insert_block` оставляет его на строке, где продолжает
жить хвост приёмника (`PasteMultiLineIsOneUndoStep`: клип
`"aa\r\n\r\nbb"` → хвост `"mega"` склеивается с последним сегментом
`"bb"`). Строка `row+nseg-1` — это исходная строка-приёмник, сдвинутая
вниз; вставленного текста в ней нет.

`brd_doc_convert_indent` конвертирует любую строку диапазона с
непустым ведущим прогоном, поэтому прогон исходной строки нормализуется
к целевому стилю. Воспроизведение (все параметры явные):

- документ `Indent: Tabs`, `tab_size 4`, строка 0 = `"        x"`
  (8 пробелов), каретка в col 0, клип `"hi\r\n"`;
- после вставки: строка 0 = `"hi"`, строка 1 = `"        x"` (хвост);
- конвертация диапазона `[0..1]`: строка 1 → `"\t\tx"` — байты строки,
  которую пользователь не редактировал, изменились; в истории появилась
  вторая undo-запись на один Ctrl+V.

В Auto режиме зависимость усиливает тай-правило (A2): приёмник с
пробельным отступом + таб-сосед дают тай → цель «табы», и отступ
строки-хвоста меняется с пробелов на табы, хотя пробельный образец в
выборке был. Спека этапа говорит «прогон **вставленных** строк»
(ARCHITECTURE §10, memo) — хвостовая строка вставленной не является,
реализация шире.

Не воспроизводится, когда: последний сегмент непуст (клип без
хвостового EOL — тогда ведущий прогон хвостовой строки действительно
начинается вставленными байтами), либо прогон хвоста уже в целевом
стиле/ширино-эквивалентен (memcmp-пропуск в `brd_doc_convert_indent`).

Исправление (на решение автора): не включать последнюю строку диапазона,
когда `seg[nseg-1].len == 0` (случаи с `pad_last` — вкладка-split —
рассмотреть отдельно: вставленные пробелы паддинга тоже становятся
частью прогона), либо зафиксировать текущее поведение как решение в
ARCHITECTURE §10 и memo. Регрессионный тест:
`PasteTrailingEolKeepsTailLineIndent` — явный `Indent: Tabs`,
пробельная строка-приёмник, клип с хвостовым `\r\n`, проверка байтов
хвостовой строки и числа undo-записей.

## P3 и техдолг

- **A2.** `brd_doc_indent_style` в Auto считает образцы по строкам
  `[row-1, row+1]` (мега-строки как образцы исключены — правильно);
  равенство `spaces == tabs` отдаёт табы. Тест `IndentStyleReportsAutoSamples`
  это закрепляет (`ASSERT_FALSE(spaces)` на тай-наборе), но ни
  ARCHITECTURE §10, ни запись memo это правило не называют. Для
  Convert indentation (handoff §3 «решения до кода») стоит либо
  зафиксировать «тай → табы» в доке, либо взвешивать байтами прогонов.
- **A3.** Числа тестов: `Edit.Block*` — ровно 15 ✓ (handoff верен);
  `Edit.Paste*` — 12, а не 10. Названные в handoff/memo тесты существуют
  все, включая `Edit.MegaBlockCopyDeleteCost` (`test_edit_win32.c:5481`)
  и `Edit.PasteIndentConversionMapsSiblingCaret` (`:8345`). Дрейф только
  в счётчике — при следующей правке handoff/memo уточнить.
- **A4.** OOM между шагами paste: `edit_txn_delete` и split-таб уже
  применены, `brd_doc_insert_block` вернул false — тост, документ
  остаётся в промежуточном состоянии (выделение удалено, таб разрезан).
  Комментарий в коде объявляет multi-step rollback вне скоупа; memo
  фиксирует конвенцию только для отказа конверсии («вставка остаётся»).
  Стоит перенести формулировку и на этот путь.

## Что проверено и сошлось

- **Точки дерева (handoff §2)** — все подтверождены: `brd_doc_replace_spans`
  (`brd_doc_series.c:358-461`), `BRD_OP_REPLACE_SPANS`
  (`brd_history.h:115`), `brd_doc_indent_style` (`brd_doc.c:422`),
  `brd_doc_convert_indent` (`brd_doc_series.c:463`), `brd_doc_indent_spaces`
  — обёртка над style (`brd_doc.c:453`); `win_edit_block.c`:
  copy `:419`, delete `:484`, replace `:497`, Tab/Shift+Tab `:640`;
  `win_edit_clipboard.c`: paste `:507`, захват стиля `:564`, конвертация
  после `edit_txn_finish` `:648`.
- **Серия правок.** Валидация спанов (порядок, непересечение, границы
  строки, `old_len` в пределах) до выделения памяти; payload ≤ UINT32_MAX;
  `brd_history_reserve` до применения; транзакционность
  `apply_series_common` (новые гапы создаются до подмены, при сбое
  уничтожаются, строки не трогаются); escape-счётчики симметричны
  (forward/undo); `CELLS_STALE|DERIV_STALE`, `cells=UNKNOWN`,
  `brd_deriv_forget_cell`, `cells_bump`, `touch_content_range` —
  производные инвалидируются. Undo-путь (`brd_doc_undo.c:295-315`)
  повторно валидирует payload по текущему состоянию
  (`series_validate`, underflow-safe) — повреждённая запись не роняет
  редактор. Маппинг каретки: `apply_edit_point` для серии корректно
  обрабатывает спаны слева (дельта), попадание внутрь (кламп в замену) и
  `series_undo` (обмен old/new, col/col_after).
- **BLOCK-инварианты E4/E6.** Прямоугольник только в клетках; спаны
  выводятся на месте; краевой таб режется на пробелы с сохранением
  непокрытых частей; частично выбранный wide-глиф исключается целиком
  (в copy — пробелы, в delete/replace — сохранён); copy разворачивает
  табы и добивает короткие строки/виртуальные клетки до ширины;
  `paste_eol` между строками. Все правки — одна серия (`brd_doc_replace_spans`)
  с pre/post selection-snapshot → одна undo-группа, undo возвращает
  блок (`BlockCutCopiesDeletesAndRestoresBlockOnUndo`). Правка снимает
  BLOCK (`block_finish`), indent-сдвиг сохраняет и сдвигает прямоугольник
  (`block_indent_zone`); под wrap блок недоступен (`win_block_tab`,
  `WrapDisablesBlockSelection`); sibling снимает BLOCK на чужой правке
  (`SplitSiblingBlockDropsOnEdit`).
- **Мега-строки.** `row_cells` — только `brd_grid_line_cells_bounded`;
  карта запрашивается окном `[c0, span)` (`row_clusters_open`);
  `MegaBlockCopyDeleteCost` сторожит отсутствие full-line walks на
  sample_minified (2,35 МБ). `brd_doc_leading_ws` читает прогон до первого
  непустого байта — перф-инвариант для будущего Convert indentation
  соблюдён.
- **Paste-семантика.** Стиль фиксируется до вставки (после удаления
  выделения, до split-таба); Auto без образцов не конвертирует; первая
  строка — только при `ins_col == 0`; whitespace-only и внутристрочное
  выравнивание не трогаются; вставка — первая undo-запись, конвертация —
  вторая, no-op не пишет запись (`ConvertIndentNoChangeIsNotAnUndoRecord`,
  `PasteAutoWithoutSamplesDoesNotConvert`); каретка/selection
  восстанавливаются undo (`PasteOverSelectionConvertsInsertedLines`
  проверяет выделение после двух undo); sibling-каретка мапится через
  series (`PasteIndentConversionMapsSiblingCaret`); wrap инвалидируется
  серией (`PasteIndentConversionUnderWrap`); vspace-паддинг — первой
  записью (`PasteAtVirtualCellConvertsFollowingLines`).
- **Core-тесты серии/конверсии** — `ReplaceSpansPerRowBytesAndUndo`
  (per-row байты, undo/redo байт-в-байт, отказ на невалидном спане без
  смены `content_version`), `ConvertIndentRowsToSpacesAndTabs`
  (смешанные прогоны `"  \t d"` в обе стороны: клетки→пробелы,
  полные стопы+остаток), `IndentStyleReportsAutoSamples`.

## Проверка

| Проверка | Результат |
|---|---|
| `gate.bat` (Debug build + блокирующий ctest + perf) | зелёный: `51/51 + perf 3/3`; `ninja: no work to do`, `test_edit_win32.exe` (13:21) новее правок исходников (13:14–13:19) |
| stress (`test_brd_doc_stress`, метка slow) | 13,72 с (handoff: ~13,8 с) |
| `test_edit_win32` | 248 UTEST-кейсов (совпадает с handoff «248/248») |
| Числа ARCHITECTURE §11 (54/51/50 от 2026-11-14) | актуальны: 51 блокирующая + 3 perf = 54, fast 50 |
| `ctest`-состав vs handoff | `Edit.Block*` 15 ✓, `Edit.Paste*` 12 (handoff: 10 — A3), core-четвёрка на месте |
| Release / DebugAsan | не запускались (правила проекта: только по явному указанию) |
| Ручная GUI-приёмка | не запускалась — за автором |

## Доки

ARCHITECTURE §10 (BLOCK v1 + paste-конверсия), keys.md (Alt+Shift-стрелки,
Tab/Shift+Tab на блоке, Ctrl+V с примечанием про второй undo-шаг),
PLAN.md (E6 и paste закрыты, Convert indentation следующим пунктом со
ссылкой на handoff), REQUIREMENTS (Т12 закрыто 2026-11-17, Т13 — нота о
paste-конверсии), `docs/notes/plan_vspace_tabs_2026-11-16.md` — всё на
место уложено и соответствует коду. Открытых противоречий между кодом и
доками, кроме A1/A2, не найдено.

## Осознанные ограничения (не дефекты)

- Sibling intra-клетка при правке той же строки — решение автора от
  17.11, не «чинить» без нового решения.
- Колоночная вставка/block paste из клипборда — Т14, paste поверх BLOCK
  сбрасывает блок и вставляет в активный угол.
- Overwrite-каретка в CJK/emoji — backlog PLAN.md.
- OOM между шагами paste (A4) и отказа конверсии — multi-step-конвенция:
  применённое остаётся, лог/тост.
- Мега-строка в серии правок перестраивается O(строки) — как
  replace-all, задокументировано в §10.

## Рекомендации к следующему этапу (Convert indentation)

1. Закрыть A1 до реализации: правило «хвостовой EOL клипа не включает
   строку-хвост» или явное решение сохранить поведение — иначе Convert
   indentation унаследует сюрприз через общий `brd_doc_convert_indent`
   (сам примитив тут ни при чём — диапазон задаёт вызывающий).
2. Зафиксировать тай-правило Auto (A2) в ARCHITECTURE §10/memo до кода.
3. Решения handoff §3 (меню Edit → Convert Indentation → To Spaces/To
   Tabs; scope по выделенным строкам с исключением «конец в col 0»;
   `doc->tab_size`; сохранение каретки/выделения через series EI;
   тестовый шов команды) — проверены против текущего кода, препятствий
   нет: `brd_doc_convert_indent` уже принимает диапазон и режим, no-op
   не пишет запись.

## Статус исправлений (2026-11-17, после аудита)

| ID | Статус | Что сделано / проверка |
|---|---|---|
| A1 | исправлено | `win_edit_cmd_paste`: при клипе с завершающим EOL (пустой последний сегмент, `pad_last == 0`) строка-хвост приёмника исключается из диапазона конверсии; флаг снимается до `free(seg)` (без чтения после `free`). Тесты `Edit.PasteTrailingEolKeepsTailLineIndent`, `Edit.PasteTrailingEolKeepsLineRemainder` |
| A2 | закрыто | правило тая Auto (spaces == tabs → табы) и исключение мега-строк из образцов зафиксированы в ARCHITECTURE §10 |
| A3 | исправлено | handoff §2: `Edit.Paste*` — 12 (8 конверсионных + 4 общих) |
| A4 | закрыто | multi-step OOM-конвенция paste описана в ARCHITECTURE §10 |
| A5 | исправлено | новая находка (вскрыта monkey-тестом): `exec_block_move` клампил строку только снизу — `Alt+Shift+↓` на последней строке строил BLOCK с `blk_r1 >= line_count`; добавлен верхний кламп в `win_edit_move.c` и тест `Edit.BlockMoveClampsAtLastLine` |

## Файлы, просмотренные в этом аудите

- `src/core/brd_doc_series.c` (полностью), `src/core/brd_doc_undo.c`
  (серия/undo-пути), `src/core/brd_history.{c,h}` (push/REPLACE_SPANS),
  `src/core/brd_doc.c` (`brd_doc_indent_style`, `brd_doc_indent_spaces`,
  `brd_doc_leading_ws`, `brd_doc_insert_block`), `src/core/brd_view.c`
  (`apply_edit_point`, `brd_view_apply_edit_point`).
- `src/platform/win32/win_edit_block.c` (полностью),
  `win_edit_clipboard.c` (полностью), `win_edit_edit.c` (ввод поверх
  блока, Tab-диспетчер).
- `tests/test_edit_win32.c` (Block/Paste-набор, sibling-, wrap-,
  мега-строчные кейсы), `tests/test_brd_doc.c` (серия/конверсия).
- `docs/ARCHITECTURE.md` §10–11, `docs/PLAN.md`, `docs/REQUIREMENTS.md`
  (Т12/Т13), `docs/keys.md`, `docs/notes/handoff_after_paste_2026-11-17.md`,
  `memo.md` (записи этапа).
