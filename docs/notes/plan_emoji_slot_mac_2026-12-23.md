# План: mac — широкие/эмодзи-глифы вписываются в слот (CoreTextGrid)

Дата: 2026-12-23. Статус: ред. 2 — после аудита
(`docs/notes/audit_plan_emoji_slot_mac_2026-12-23.md`), реализовано 23.12.

## Симптом и замеры

mac-рендер (`CoreTextGrid`) строит `UnitShape` и рисует одно-глифовый юнит в
`(x, baseline)` натуральным размером: `boxW` для одного глифа не используется,
клипа по слоту нет. Слот кластера — `cells * metrics.cellW`; если натуральный
advance глифа шире слота, глиф залезает на соседнюю клетку.

Замеры (одноразовые пробники в `/tmp/bred4_emoji_probe`, в repo не входят;
Menlo 13 pt @2x = 26 px):

- `cellW = 15.667` (снап 1/3 px), 2-клеточный слот `31.333`.
- Стандартные эмодзи (`😂`, `🚀`, `❤️`, `👍🏽`, ZWJ-семейства): AppleColorEmoji
  advance `26.0`, ink `x=[0.156, 26.156]` — **влезают** в 2-клеточный слот;
  исходный backlog-тезис «эмодзи перекрывают соседа» на Menlo/AppleColorEmoji
  не воспроизводится, тем не менее правило fit покрывает и их.
- Скан `U+0020..U+2FFFF` (`brd_width_cells` против CoreText advances/ink
  bounds): **2864** кодпойнта с `advance > boxW` (из них **1902** с `cells=2`:
  `U+0604` 69.03 при слоте 31.33, `U+1F747` 36.49, `U+0531` 21.61 при 15.67);
  **152** ink-only (`advance <= boxW`, но `inkRight > boxW`; максимум 11.06 px —
  одиночные комбинирующие знаки вроде `U+20DE`, прекомпозитные греческие
  ~1.1–1.2 px, `#` 0.11 px).
- Из-за снапа `cellW` до 1/3 px натуральный advance обычного ASCII может быть
  больше `boxW` на ≤1/6 px на клетку: 13 pt @1x `7.8267` vs `7.6667`;
  13 pt @3x `23.48` vs `23.333`; 12 pt @2x `14.449` vs `14.333`;
  печать 10 pt @units=4 `24.082` vs `24.0`.

## Решения

1. **`CoreTextGrid.slotFit(advance:boxW:)`** — внутренняя чистая функция
   (`internal static`, доступна тестам того же модуля), возвращает
   `(xOffset: CGFloat, scale: CGFloat)`; `fitTol: CGFloat = 0.5` (физические px
   в единицах `metrics`):
   - `boxW <= 0` или `advance <= 0` → `(0, 1)`;
   - `advance <= boxW` → `((boxW - advance)/2, 1)` — центрирование;
   - `boxW < advance <= boxW + fitTol` → `(0, 1)` — сеточный допуск снапа, без
     масштаба/центрирования/клипа (иначе ASCII 1x/3x/зум масштабировался бы на
     ~0.98 и ломал батчинг печати);
   - `advance > boxW + fitTol` → `(0, boxW/advance)` — масштаб к слоту.
   `fitTol` — не 0.5-px допуск клипа из Win-аудита, а компенсация снапа
   `cellW`; масштабируются только реальные advance-overflow (сотни пикселей
   запаса не трогаем).
2. **Центрирование** применяется к любому одно-глифовому юниту с
   `advance <= boxW`, включая узкие глифы, которым ядро назначило 2 клетки
   (например `∀` U+2200: advance 15.65 в слоте 31.33 → сдвиг ~7.84 px). Это
   осознанное правило «слот принадлежит глифу», как центрирование цветного
   прогона в Win-плане; фиксируется тестом.
3. **Масштаб + клип** (`scale < 1`):
   ```
   batch?.flush(ctx:)                 // ДО save/clip — иначе чужие глифы под клипом
   ctx.saveGState()
   ctx.clip(to: CGRect(x: x, y: baselineY - metrics.descent,
                       width: boxW, height: metrics.lineH))
   ctx.translateBy(x: x, y: baselineY)
   ctx.scaleBy(x: scale, y: scale)
   ctx.translateBy(x: -x, y: -baselineY)
   drawShape(ctx: ctx, shape: shape, x: x, boxW: boxW, baselineY: baselineY)
   ctx.restoreGState()                // один выход, без ранних return внутри
   ```
   `clip(to:)` до трансформации: CG фиксирует clip в device space, масштаб
   его не двигает. Вертикальная полоса совпадает с рядом (`baselineY -
   descent .. + lineH`) в экране и печати; у вертикально-экстремального
   fallback (`U+1F747`) возможно срезание ~0.21 px снизу — известный предел.
4. **Batch-путь**: обычные и центрированные юниты идут через
   `batch.append`/`drawShape` с `x + xOffset` (для них `GlyphBatch` не
   меняется); scaled-юнит после `flush` рисуется напрямую через `drawShape`,
   батч продолжает работу; `currentFont` после flush безопасен
   (пустой буфер/повторный `use`). Batch/non-batch обязаны оставаться
   побайтово равными, включая глифы до и после scaled-юнита.
5. **Семантика по компонентам**: fit вычисляется в `drawUnit`, т.е. для
   каждого компонента GB11-цепочки отдельно. Первый компонент (`U+1F469`) в
   `drawClusters` — один глиф, fit/центрирование применяются; последующие
   компоненты вида `ZWJ+эмодзи` шейпятся в 2 глифа (нулевой advance у ZWJ) и
   идут старой suffix-раскладкой — масштаб/центрирование к много-глифовым
   юнитам не применяются; их остаточный ink-перелив ~0.16 px фиксируется как
   известное ограничение и покрывается GB11-регрессом (ink семейства внутри
   его 8-клеточного диапазона).
6. **Ink-only перелив** (152 кодпойнта: одиночные комбинирующие знаки,
   прекомпозитные диакритики) в объём не входит: правило по advance, как в
   Win `color_run_fit`; зафиксировано в рисках/backlog. `U+0104` больше не
   приводится как пример исправляемого случая.
7. **Инвариант печати**: `PrintPainter` строит `GridMetrics` из того же
   Menlo/`fontPt`/`units`, что и `PrintPageGeometry` (`g.descent`/`lineH`);
   в боевых путях и тестах они совпадают — зафиксировать комментарием у
   клипа/в тесте.
8. Логирование не добавляется.

## Изменения по файлам

- `src/platform/mac/render/CoreTextGrid.swift`:
  - `slotFit(advance:boxW:)` (внутренняя, с `fitTol`);
  - `drawUnit`: для `shape.glyphs.count == 1` вычислить fit; при `scale < 1` —
    flush, save/clip/transform/drawShape/restore; иначе передать
    `x + xOffset` в `batch.append`/`drawShape`;
  - шапка-комментарий `CoreTextGrid`: правило fit и допуск сеточного снапа.
- `tests/test_render_mac.swift` — новый `testUnitSlotFit` (сырые байты
  bitmap, без `NSBitmapImageRep`):
  - арифметика `slotFit`: `advance < box`, `==`, `box + 0.25` (допуск — без
    масштаба/центрирования), `box + 0.6` (масштаб), `box = 0`, `advance = 0`;
  - реальные метрики: Menlo 13@1x/2x/3x, 12/15@2x, 10/12/13@4x — ASCII
    `slotFit` даёт `scale == 1`; для 1x-пиксельного теста: `"M"` в `cellW`,
    `drawUnit` не масштабирует/не клипает, батч получает глиф
    (`drawCalls == 1`, `glyphCount == 1` после flush);
  - узкий бокс: `"M"`, `boxW = cellW/2` → `scale < 1`, ink не пустой и целиком
    внутри `[x, x+boxW)`, батч пуст после `drawUnit` (`drawCalls == 0`);
  - центрирование: `"M"` в `2*cellW` — поля ink слева/справа равны ±1 px;
  - узкий глиф в 2-клеточном слоте: `"∀"` (U+2200) в `2*cellW` — центрирован
    (поля ±1 px), `scale == 1`;
  - эмодзи-страховка: `"😂"` в `2*cellW` — ink внутри слота (guard);
  - цветной scaled: `"😂"` в `cellW` → `slotFit.scale < 1`, ink не пустой и
    внутри `[x, x+cellW)`;
  - fallback scaled: `"U+0604"` (или `U+1F747`) в `2*cellW` → `scale < 1`,
    ink внутри слота;
  - batch-parity: `A` + узкий `M` + `B` через `drawUnit` с `GlyphBatch` и без
    него — одинаковые байты bitmap (с финальным `flush`);
  - GB11-регресс: `"👨‍👩‍👧‍👦"` в строке `RowPainter` — есть ink, весь внутри
    своих 8 клеток (после последней клетки пусто).
- `tests/test_print_mac.swift` — в `testGlyphBatchParity` добавить кейс
  `"A \u{0604} B\n"` (scaled fallback в печати, byte-parity batch/non-batch);
  проверить, что `PrintPainter` использует тот же Menlo/метрики (существующие
  тесты). PDF-extraction для scaled-глифа — по желанию, отдельно.
- Документация/журнал после реализации:
  - `docs/PLAN.md`: backlog-пункт 1060-1066, P3.2-абзац 1583-1591, строка
    риска 1719 (убрать mac из остатка, оставить монохромный Win);
  - `docs/ARCHITECTURE.md` — mac `CoreTextGrid` (fit/клип/центрирование);
  - `memo/facts-macos.md`;
  - перед записью в `memo/log-macos.md` (45 715 Б > ~40 КБ) перенести его в
    `archive/memo-log-macos-2026-12-23.md` и начать новый лог; запись — в
    новый файл.

## Проверка

1. `./build.sh Debug` — без ошибок/предупреждений Swift.
2. `ctest --test-dir build -R "^(test_render_mac|test_print_mac|test_view_mac)$"
   --output-on-failure` — зелёные; новый `testUnitSlotFit` до фикса падает на
   узком боксе/центрировании/scaled-эмодзи.
3. Полный `ctest --test-dir build -LE perf --output-on-failure` — 79/79.
4. `BRED4_MAC_PNG=/tmp/.../emu.png BRED4_MAC_PNG_FILE=... build/test_render_mac`
   — визуальный кадр с широким символом (по желанию).
5. Живой GUI-прогон `bred4.app` — только с разрешения автора (опционально).

## Риски

- Центрирование видимо сдвигает широкие/узкие-в-2-клетках символы (CJK/эмодзи
  +2.67 px, `∀` +7.84 px); если визуально не подходит — отдельным решением
  ограничить центрирование, оставив scale/clip.
- Ink-only перелив (`advance <= boxW`, но ink шире) не исправляется: 152
  кодпойнта, в основном одиночные комбинирующие/прекомпозитные; отдельный
  пункт backlog.
- Много-глифовые юниты (второй+ компонент GB11, combining) не масштабируются;
  остаточный ~0.16 px ink-перелив — известный предел, GB11-регресс страхует
  общий диапазон кластера.
- Вертикальный клип scaled-юнита может срезать ~0.21 px у экстремального
  fallback (`U+1F747`).
- `AppleColorEmoji` advance может отличаться на другой версии macOS; тест
  эмодзи проверяет попадание в слот, а не точные пиксели; scaled-тест
  проверяет ветку через `slotFit`.
