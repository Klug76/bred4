# План: mac PrintPainter на core-хелперы строк — 2026-12-07

**Контекст.** Win-линия в S0 (04.12) вынесла сборку кластеров печатного
ряда и применение lex-стилей в core: `brd_print_row_clusters` +
`brd_print_apply_span_styles` (`src/core/brd_print_row.{h,c}`); D2D- и
GDI-painter'ы зовут их. mac `PrintPainter.swift` остался на собственной
копии конвейера: сам берёт `brd_print_layout_line_bytes`, зовёт
`brd_glyphs_build` и применяет спаны (`applyStyles`). Это последний
дубликат печатной семантики; расхождение возможно в границах спанов и
line-scoping. Backlog зафиксирован в `memo/facts-windows.md` (S0).

**Цель.** Перевести mac-painter на те же core-функции, удалить
`applyStyles` и прямой `brd_glyphs_build`. Публичные API и core не
меняются.

**Изменения.**

1. `src/platform/mac/bridging/bred4core.h` — добавить
   `#include "core/brd_print_row.h"` (Swift-видимость).
2. `src/platform/mac/print/PrintPainter.swift`:
   - ряд по-прежнему берётся `brd_print_row_at` — нужны `start_cell` и
     `end_cell` для `cellBase`/`clipEndCell`; пустой срез пропускается до
     аллокаций (как в GDI-painter'е);
   - кластеры и стили — `brd_print_row_clusters(layout, page, index,
     spans, spanCount, out16, out16_cap, raw, raw_cap)`; `styles`
     заполняется из `BrdDisplayCluster.style`;
   - удаляются `brd_print_layout_line_bytes`, `brd_glyphs_build` и
     `applyStyles`;
   - монохромный путь не меняется: `brd_print_page_spans` не зовётся,
     `spans = nil/0`, core сам обнуляет стили.
3. `tests/test_print_mac.swift` — кейс `testWrappedRowSpans`: узкая
   сетка (20 колонок), блок-комментарий CS через три печатных ряда;
   continuation-row в цвете залит цветом комментария, в монохроме —
   нейтральный. Закрепляет wrapped-row + lex-спаны на mac-пути.

**Поведенческая эквивалентность.** `brd_print_apply_span_styles`
повторяет прежний `applyStyles`: побеждает последний спан, покрывающий
первый байт кластера; `line >= 0` — только своя строка; спан,
начавшийся до среза, применяется с первого кластера; спан, кончившийся
до среза, не применяется. Контракт буферов (`brd_glyphs_build`) и
размеры (`sliceLen*2+8`, `sliceLen+8`) не меняются, поэтому отказ на
переполнении остаётся прежним — ряд пропускается.

**Тесты и гейты.** `test_brd_print` (core `RowClusters*`) страхует core.
mac-гейт: `./build.sh Debug` + `ctest -LE perf`, strict perf;
`./build.sh DebugAsan` + `ctest --test-dir build/DebugAsan -LE perf`.
Release — только по указанию автора.

**Приёмка.** Headless: пиксельные кейсы `testPainterPixels`,
`testContinuationRow`, `testMonoAndColor` + новый. Живьём (с разрешения
автора): `build/bred4.app` → File → Print… на
`assets/acceptance/print_wrap_pages.txt` — preview, цвет/ч-б, footer,
PDF из системной панели. Реальный принтер — за автором.

**Риски и откат.** Риск один: Swift-сигнатура const-указателя и порядок
include в umbrella; лечится компиляцией. Откат — revert двух файлов и
теста; persisted-форматы не затронуты.
