# План: mac — общий fit одно- и много-глифовых юнитов (ink bounds)

Дата: 2026-12-23. Статус: реализовано 23.12.

## Цель

Закрыть два остатка `CoreTextGrid.slotFit` после этапа 1:
1. **Много-глифовые юниты** (компоненты GB11 `ZWJ+эмодзи`, combining-кластеры)
   не получали fit/центрирования и рисовались suffix-раскладкой по advances:
   `positions[i] = x + boxW - Σ advances[i..]`. Для `👨‍👩‍👧‍👦` компонент
   `ZWJ+👩` (advance 26, ink `[0.156, 26.156]`) ставился у правого края слота
   `31.333`, ink right = `31.489` → перелив **~0.16 px** в следующую клетку.
   Combining-кластер вида `x◌́` (2 глифа, mark advance 0) отправлял mark в
   `x + boxW`, за слот. Natural-позиции `CTRunGetPositions` (кернинг/mark
   attachment) не использовались.
2. **Ink-only перелив одно-глифовых** (152 кодпойнта в скане
   `U+0020..U+2FFFF`): `advance <= boxW`, но ink шире слота —
   `#` (+0.11 px), `U+0104` (+0.18 px), прекомпозитные греческие (~1.1–1.2 px),
   одиночные комбинирующие знаки (например `U+20DE`: advance 0, ink right
   ~24.6 px при 1-клеточном слоте 15.667 → ~9 px перелива; максимум по скану
   11.06 px). Старое правило смотрело только на advance и не клипало
   `advance <= boxW`.

## Решение

- `UnitShape` хранит `offsets: [CGPoint]` (`CTRunGetPositions`, координаты
  линии относительно origin/baseline), `advance` (`CTLineGetTypographicBounds`),
  `inkMinX`/`inkMaxX` (`CTLineGetBoundsWithOptions(.useGlyphPathBounds)`;
  пустой ink → fallback `[0, advance]`). Custom init с дефолтами (natural
  offsets по advances, `advance = Σ`, ink `[0, advance]`) сохраняет удобство
  тестовых конструкторов.
- `slotFit(advance:inkMin:inkMax:boxW:)` — единое правило:
  - `boxW <= 0` → `(0, 1)`;
  - `0 < advance <= boxW`: центрирование `dx = (boxW - advance)/2`; если ink
    выходит за слот: при `inkW <= boxW` — минимальный сдвиг `dx` в
    `[-inkMin, boxW - inkMax]`; иначе `scale = boxW/inkW`, `xOffset = -inkMin*scale`;
  - `boxW < advance <= boxW + fitTol` (`fitTol = 0.5 px` — снап `cellW` до
    1/3 px): без изменений, если ink в пределах `±fitTol`; иначе тот же
    shift/scale по ink;
  - `advance > boxW + fitTol`: `scale = boxW / max(advance, inkW)`; при
    `inkW > advance` сдвиг `-inkMin*scale`;
  - `advance <= 0`: fit по ink (центр/масштаб), пустой ink → `(0, 1)`.
  Старый `slotFit(advance:boxW:)` делегирует в новый с ink `[0, advance]` —
  арифметика прежних тестов сохраняется.
- `drawUnit` применяет fit ко всем юнитам (без ветвления по `glyphs.count`):
  `scale == 1` → `drawX = x + xOffset`, батч/`drawShape` по natural offsets;
  `scale < 1` → `batch.flush` до `saveGState`, клип по слоту
  (`x .. x+boxW`, `baseline-descent .. +lineH`), трансформ
  `translate(x + xOffset, baseline) · scale · translate(-x, -baseline)`,
  `drawShape`, `restoreGState`.
- `GlyphBatch.append`/`drawShape` ставят глифы по `shape.offsets` (x/y) вместо
  suffix-сумм; `boxW` из их сигнатур убран.
- `drawClusters`/`PrintPainter`/page-cache не меняются (ключ `UnitShapeCache`
  тот же: font + UTF-16).

## Тесты

- `tests/test_render_mac.swift` `testUnitSlotFit`:
  - арифметика нового overload: ink-shift (`advance 10, ink [0,16], box 20` →
    `xOffset 4`), ink-scale (`[2,25]` → `scale 20/23`, `xOffset -2*scale`),
    zero-advance wide/narrow ink, wide ink > wide advance;
  - `U+0104`: fit по ink удерживает `[inkMin+xOffset, inkMax+xOffset]` в клетке;
  - `U+20DE`: `scale < 1` и ink внутри 1-клеточного слота;
  - combining `x◌́` (2 глифа): natural-позиции, ink внутри клетки;
  - GB11 `ZWJ+👩` даёт bitmap, идентичный одиночному `👩` в том же слоте, и
    batch/non-batch parity (1 draw call, 2 глифа).
- `tests/test_print_mac.swift`: `testGlyphBatchMultiRun` обновлён под
  natural offsets (`offsets` заданы явно), `testGlyphBatchParity` уже покрывает
  GB11/combining/wide fallback в матрице cache × batch.

## Проверка

- `./build.sh Debug` — чисто (Swift-предупреждений нет).
- `ctest -R "^(test_render_mac|test_print_mac|test_print_accessory_mac|test_perf_mac)$"` — 4/4.
- `ctest -L perf` — strict-perf 2/2 (бюджеты экрана не пострадали).
- Полный `ctest -LE perf --output-on-failure` — **79/79 passed** (81.87 с).

## Риски и остатки

- Вертикальный клип scaled-юнита может срезать ~0.21 px у
  вертикально-экстремального fallback (`U+1F747`) — **accepted limitation**
  (решение автора 23.12: замер `inkY [-8.39, 5.80] * scale 0.859 = -7.21`
  против полосы `[-7, 25]`; 0.21 px антиалиасинговой кромки, не чиним).
- Ink bounds берутся из CoreText текущей ОС; тесты проверяют реальные метрики
  Menlo/AppleColorEmoji на этой машине; scaled-ветка страхуется клипом.
- Монохромный Win-путь не трогали (решение автора).
