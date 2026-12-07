# План C2b: конструкторы `BrdEditInfo` и `BrdEditKind`

Источник: `handoff_core_fixes_2026-12-07.md` §5 п.3, `plan_core_fixes_2026-12-07.md` §C2
(шаги 1–2; шаг 3 — снятие bool-зеркал — не входит). Валидатор
`brd_edit_info_valid` уже есть (C2a). Код этим документом не меняется.

## 0. Решения

- **`BrdEditKind`** — enum в `brd_doc.h` рядом с `BrdEditInfo`:
  `BRD_EI_LEGACY = 0`, `BRD_EI_SINGLE`, `BRD_EI_RANGE`, `BRD_EI_PREFIX`,
  `BRD_EI_SERIES`, `BRD_EI_BLOCK`. Поле `BrdEditKind kind` добавляется
  последним полем структуры; `0` = старое поведение, существующие
  designated-инициализаторы и `{0}` продолжают компилироваться без правок.
- **Конструкторы** объявляются в `brd_doc.h`, реализуются в `brd_view.c`
  рядом с валидатором. Они заполняют и bool-зеркала, и `kind`; потребители
  в C2b продолжают читать bool-поля (перевод на `switch (kind)` — C2c).
- **Одиночные правки `brd_doc.c`** (insert/backspace/delete/enter/overwrite
  и т. п.) остаются `LEGACY`: это default-семейство, для него
  `kind == BRD_EI_LEGACY` + отсутствие флагов. Их миграция — вместе со
  снятием `LEGACY`, отдельным этапом.
- **Undo-payload'ы не меняются.** `BrdEditInfo` — эфемерное уведомление;
  сериализованные группы (`BrdOpSelSnap`, series/block payload) не трогаются.
- **Валидатор** расширяется, но `LEGACY` остаётся валидным: обратная
  совместимость для немигрированных производителей и тестов.

## 1. Конструкторы

| Функция | Поля |
|---|---|
| `brd_ei_single(row, col, delta_rows, delta_cols, split_col)` | kind SINGLE, все bool-флаги false |
| `brd_ei_single_len(row, col, delta_rows, delta_cols, split_col, old_len, new_len)` | SINGLE + `range_len_known` |
| `brd_ei_range(r0, c0, r1, c1, is_insert)` | RANGE; `delta_rows = ±(r1-r0)`, `delta_cols = ±1`, `split_col = c1` |
| `brd_ei_range_len(...old_len, new_len)` | RANGE + `range_len_known` |
| `brd_ei_prefix(row, span, delta_cols, line_deltas)` | PREFIX; `delta_rows = span`, `line_deltas` может быть NULL |
| `brd_ei_series(row, col, count, series, undo)` | SERIES; `series_undo = undo` |
| `brd_ei_block(row, col, delta_rows, count, runs, undo)` | BLOCK; `block_undo = undo`, `delta_rows` — net-сдвиг строк |

`brd_ei_range` повторяет канонические `±1` в `delta_cols`: потребитель
для range читает только знак (нулевая строка), а точные длины идут в
`range_*`.

## 2. Валидатор

Для каждого EI в цепочке (≤64 шагов):

1. Семья флагов = число истинных `is_range`/`is_line_prefix`/`is_series`/`is_block`.
2. `kind == BRD_EI_LEGACY`: семья ≤1 (текущее правило).
3. Иначе `kind` обязан совпасть с семьёй: SINGLE — семья 0; RANGE —
   только `is_range`; PREFIX — только `is_line_prefix`; SERIES — только
   `is_series`; BLOCK — только `is_block`; неизвестное значение — false.
4. `range_len_known` допустим только без prefix/series/block.
5. `line_deltas != NULL` только при `is_line_prefix`.
6. `series_count < 0` или `series_count > 0 && !series` — false; то же
   для `block_run_count`/`block_runs`.

## 3. Миграция производителей

| Файл | Что | Куда |
|---|---|---|
| `brd_edit_core.c` | `es_range_ei`, `es_range_ei_len` | тела → `brd_ei_range[_len]` (обёртки сохраняются) |
| `brd_edit_core.c` | `es_applied_group_ei` | `brd_ei_range` |
| `brd_edit_core.c` | `es_wrap_rows_ei` | `brd_ei_prefix(r0, span>0?span:0, 0, NULL)` |
| `brd_edit_core.c` | inline single-len в txn-finish (строка ~1741) | `brd_ei_single_len` |
| `brd_edit_clip.c` | вызовы `es_range_ei*` | остаются (обёртки) |
| `brd_doc_undo.c` | ENTER/MERGE, INSERT/DELETE | `brd_ei_single` |
| `brd_doc_undo.c` | DELETE_RANGE/INSERT_RANGE | `brd_ei_range` |
| `brd_doc_undo.c` | PREFIX_RANGE | `brd_ei_prefix` |
| `brd_doc_undo.c` | REPLACE_SERIES/SPANS | `brd_ei_series` |
| `brd_doc_undo.c` | REPLACE_BLOCK | `brd_ei_block` |
| `brd_doc_series.c` | два producer'а series | `brd_ei_series` |
| `brd_doc_block.c` | producer block | `brd_ei_block` |
| `brd_doc.c` | `indent_range` (prefix) | `brd_ei_prefix` |
| `win_edit_edit.c` | `range_ei`, `range_ei_len` | тела → `brd_ei_range[_len]` (обёртки) |
| `win_edit_edit.c` | `nei` (single+len), `rnet` (range+len) | `brd_ei_single_len`, `brd_ei_range_len` |

Для `DELETE_RANGE`/`INSERT_RANGE` в undo сохраняется семантика: `r1`
вычисляется из `rows`/`n`, `c1` — из `end_col`/`last_len`; `delta_cols`
становится `±1`, потребитель читает только знак. Нулевая длина удаления
(вырожденный no-op) раньше давала `delta_cols == 0`; конструктор даст `-1`.
Проверить тестами undo/redo, поведение не должно измениться.

## 4. Тесты

- `test_brd_view` (`EditInfoValidator`):
  - каждый конструктор даёт `true`, ожидаемые `kind` и bool-зеркала;
  - `kind` не совпадает с флагами (SINGLE+`is_range`, RANGE без
    `is_range`, неизвестный kind) → `false`;
  - `range_len_known` с prefix/series/block → `false`;
  - `line_deltas` без prefix → `false`;
  - `LEGACY` с одной семьёй флагов по-прежнему `true`.
- `test_brd_doc` (IndentRange): после `brd_doc_indent_range`
  `ei.kind == BRD_EI_PREFIX`; после undo — тоже PREFIX, `delta_cols`
  инвертирован.
- `test_brd_search` (ReplaceAll/Block): `ei.kind == BRD_EI_SERIES/BLOCK`;
  undo того же семейства, `series_undo`/`block_undo` выставлены.
- `test_brd_doc` (undo простой вставки): `kind == BRD_EI_SINGLE`.
- Полный Debug `ctest -LE perf` и DebugAsan.

## 5. Риски и границы

- **Win32 не компилируется на mac.** Правки `win_edit_edit.c` проверяются
  только компиляцией и Windows-гейтом `build.bat Debug` на Windows-машине.
- **`kind` в ABI.** `BrdEditInfo` импортируется Swift через bridging;
  `build.sh` сбрасывает Swift-объекты при изменении core-заголовков,
  layout-mismatch исключён штатным хуком.
- **Строгий валидатор** может поймать producer, который копирует EI и
  обнуляет флаги: перед включением проверить все копирования `*ei = *other`
  и `wrap_ei = ei` (флаги копируются вместе с payload-указателями).
- **Шаг 3** (удаление `LEGACY` и bool-зеркал, перевод потребителей на
  `switch (kind)`) — отдельный план после C3; в C2b не входит.

## 6. Оценка

S–M: ~2–3 часа механической миграции + тесты. Основной риск — win-файл,
который здесь не собирается.

## 7. Статус (2026-12-07)

C2b выполнен (шаги 1–2 плана C2, без снятия bool-зеркал). Сделано:

- `BrdEditKind` (`LEGACY/SINGLE/RANGE/PREFIX/SERIES/BLOCK`) и поле
  `kind` в `BrdEditInfo`; конструкторы `brd_ei_single[_len]`,
  `brd_ei_range[_len]`, `brd_ei_prefix`, `brd_ei_series`,
  `brd_ei_block` в `brd_view.c`.
- Валидатор проверяет совпадение `kind` с bool-семьёй, допустимость
  `range_len_known` (только single/range) и `line_deltas` (только
  prefix); `LEGACY` с одной семьёй и без флагов остаётся валидным.
- Мигрированы `brd_edit_core.c` (`es_range_ei*` — тонкие обёртки,
  `es_applied_group_ei`, `es_wrap_rows_ei`, inline single-len),
  `brd_doc_undo.c` (все 12 производителей), `brd_doc_series.c`,
  `brd_doc_block.c`, `brd_doc.c` (indent_range), `win_edit_edit.c`
  (`range_ei*` — обёртки, `nei`, `rnet`). Одиночные правки `brd_doc.c`
  остались `LEGACY` — это default-семейство.
- **Найдено реализацией:** undo-range несёт наблюдаемый точный
  `delta_cols` (тест `RangeUndoRedoReportsByteDelta`), поэтому после
  `brd_ei_range` producer сохраняет прежнюю формулу длины; для
  multi-row остаётся 0.
- Тесты: `BrdView.EditInfoKinds` (конструкторы, негативные комбинации),
  kind-ассерты в `IndentRange`, `RangeUndoRedoReportsByteDelta`,
  `UndoRevertsSingleInsert`, series/block replace и их undo/redo.
- Гейты: Debug `ctest -LE perf` 62/62, DebugAsan 50/50.
  Windows-сборка не запускалась; win-правки проверены только чтением.

Дальше — C2c (перевод потребителей на `switch (kind)`, удаление
`LEGACY` и bool-зеркал) или C3 по порядку handoff.
