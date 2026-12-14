# План: E24-2 — батчинг отрисовки глифов в mac-печати (2026-12-14, ред. 2 после аудита)

Вход: `handoff/handoff-2026-12-14-192115.md` (E24-1 закрыт, остаток —
батчинг `CTFontDrawGlyphs`), `docs/notes/plan_e24_1_print_shape_cache_2026-12-14.md`
и аудит E24-1, `docs/notes/audit_2026-12-11.md` (E24-1), `memo/facts-macos.md`
(печать/гейты), `memo/log-macos.md` (E24-1), независимый аудит плана
`docs/notes/audit_plan_e24_2_print_draw_batch_2026-12-14.md`. Ритм: план →
аудит → правки плана → коммит «план+аудит» → реализация → гейт → memo.

**Измеренная база (эта машина, Debug, 2026-12-14; числа плавают между
сессиями, выводы — только same-session).**
`./build/test_perf_mac`: `print_page` cached 5.50 / uncached 14.22 мс
(2.59×); `print_page_prose` cached 8.41 / uncached 21.84 мс (2.60×);
`print_page_cjk` cached 11.16 / uncached 10.35 мс (0.93×). Экран:
`render_hscroll` 10.86, `render_vscroll` 23.80 мс. Контрольный перезапуск
аудита: 5.17/13.65, 7.96/21.60, 10.61/10.16, экран 10.40/22.96 — дрейф
сессии; абсолютные пороги на эти числа не опираются. Production PDF
`./build/test_print_mac` `testFullPDFBaseline`: 9.4 мс/страница
(346.9 мс / 37 стр.); под `sample` — 12.4 (457.8 мс / 37); перезапуск
аудита — 9.1 (334.9 мс / 37).

**Профиль `sample` (1 мс; процесс запущен фоном, `sample <pid> 2 1 -file …`;
3–5 прогонов на контекст, фильтр `PrintPainter.drawPage`/`CoreTextGrid.*`/
`CTFontDrawGlyphs`).**
- PDF `test_print_mac`: 657 сэмплов процесса, `testFullPDFBaseline` 318,
  `drawPage` 311, `drawClusters` 261, `drawUnit` 245, `drawShape` 222,
  `CTFontDrawGlyphs` **213** (~68 % `drawPage`; из них `pdf_DrawGlyphs` 173,
  `PDFContentStreamDrawGlyphs`/`PDFWriterPrintf` ~54, `DrawGlyphsAtPositions`
  209). `PrintPainter` цикл строк/конвертация кластеров — ~29 сэмплов.
- Bitmap cached-ветки `test_perf_mac`: `sample_lang` (`test_perf_mac.swift:397`)
  42 сэмпла: `drawPage` 35, `drawClusters` 27, `drawUnit` 21, `drawShape` 17,
  `CTFontDrawGlyphs` ~14 (~33 %); `Array(u16[slice])`/ключ кэша и прочие
  накладные — ~3–5 сэмплов; `prose` (61 сэмпл): `CTFontDrawGlyphs` ~19 (~31 %).
  У bitmap-выборки 42/61 сэмпла погрешность ±8–9 % — больше целевых 15 %,
  поэтому bitmap-числа — ориентир, а PDF-путь — основная цель. CJK cached:
  `CTFontDrawGlyphs` — большая часть (fallback-формы не кэшируются).

**Факт.** После E24-1 page-local кэш убирает повторный шейпинг, но на каждый
кластер (и на каждый GB11-компонент) по-прежнему вызывает `drawShape`:
`positions = [CGPoint](repeating: …)` на каждый вызов (`CoreTextGrid.swift:161`
— определённая аллокация), срезы `shape.glyphs[slice]`/`positions[slice]`
(COW-вью, но retain/closure/bounds-оверхед), `ctx.textMatrix`/`textPosition`
на каждый run и **один `CTFontDrawGlyphs` на кластер** (~4.1 тыс. кластеров
на страницу). В PDF-профиле `CTFontDrawGlyphs` — ~68 % `drawPage`; батчинг
вызовов по (цвет/стиль, шрифт) — следующий рычаг. Кросс-страничный кэш
шейпинга в этот этап не входит: page-local кэш уже покрывает ~99 % попаданий,
fallback осознанно не кэшируется, `PrintPainter` создаёт новый `GridMetrics`/
`CTFont` на страницу (`PrintPainter.swift:45-47`), а его выигрыш ограничен
единичными уникальными кластерами страницы.

## E24-2. Батчинг `CTFontDrawGlyphs` в печати

| # | Место | Сейчас | Правка |
|---|---|---|---|
| 1 | `src/platform/mac/render/CoreTextGrid.swift` (новый тип `GlyphBatch`) | `drawShape` рисует каждый run отдельным `CTFontDrawGlyphs(count=1..N)` и аллоцирует `positions`/срезы на каждый кластер | `final class GlyphBatch` (`internal`, page-local, main-thread): переиспользуемые `[CGGlyph]`/`[CGPoint]` (`removeAll(keepingCapacity:)`), текущий `CTFont?`, `append(shape:x:boxW:baselineY:ctx:)`, `flush(ctx:)`; счётчики `drawCalls`/`glyphCount` (`internal private(set)`). **Позиции — ровно формула `drawShape` по всему `UnitShape`**: `[0] = (x, baselineY)`, для `i>0` — `x + boxW - Σ_{j=i}^{total-1} advances[j].width`; для `total == 1` fast path без scratch-массива. Многорунный `UnitShape`: позиции считаются для **всех** `shape.glyphs.count` глифов целиком, затем на каждый run копируются срез глифов и **срез позиций с теми же индексами**; runs идут в исходном порядке. При смене шрифта (`ObjectIdentifier` fast path, иначе `CFEqual`) — `flush(ctx:)` и новый run; `currentFont == nil` — безопасно, без force unwrap. `flush`: пустой буфер — no-op (счётчики не растут); инварианты `glyphs.count == positions.count`, `currentFont != nil`; `ctx.textMatrix = .identity`, `ctx.textPosition = .zero`, `CTFontDrawGlyphs(currentFont, glyphs, positions, count, ctx)`, затем очистка буферов; `drawCalls += 1`, `glyphCount += count` только в непустой ветке |
| 2 | `CoreTextGrid.drawClusters`/`drawUnit` (`:56-123`) | общий путь с `drawShape` | параметр `batch: GlyphBatch? = nil` в `drawClusters` и `drawUnit` (после `cache`, labeled-вызовы экрана не меняются). В `drawClusters` при смене `style` — `batch?.flush(ctx: ctx)` **до** `ctx.setFillColor(colorForStyle(style))`. В `drawUnit` после получения `shape` (кэш-логика E24-1 без изменений): `batch != nil` → `batch.append(shape:x:boxW:baselineY:ctx:)`, иначе прежний `drawShape` (тонкий nil-путь экрана не трогается). Пустой `u16`/`nil`-shape — как сейчас |
| 3 | `src/platform/mac/print/PrintPainter.swift:25-122` | `drawPage(ctx:context:)` создаёт только кэш; `drawPage(ctx:context:cache:)` — overload для A/B | 4-аргументный внутренний overload `drawPage(ctx:context:cache:batch:)` (`batch: GlyphBatch?`, **без default**, `nil` — выключить батчинг). `drawPage(ctx:context:)` создаёт свежий `UnitShapeCache` + `GlyphBatch` и зовёт 4-аргументный. 3-аргументный `drawPage(ctx:context:cache:)` (cache-toggle overload) тоже создаёт свежий `GlyphBatch`: существующие `cache: nil`/cache-вызовы остаются сравнением «кэш вкл/выкл» при включённом батчинге, legacy-путь доступен только через 4-аргументный с `batch: nil` (это явно фиксируется в комментарии/доке и тестах). В цикле строк `drawClusters(..., cache: cache, batch: batch)`. После цикла строк — безусловный `batch?.flush(ctx: ctx)` **до** блока `if context.style.page_numbers`/`drawFooter` (footer/фон/цвета не меняются; ранних return после создания batch нет). `PrintView`/`PrintJob` не трогаются |
| 4 | `tests/test_print_mac.swift` (`rawPage` `:133-169`, `main()` `:13-43`) | есть pixel-parity cache-on/off; батчинга нет | `rawPage` получает `batch: CoreTextGrid.GlyphBatch? = CoreTextGrid.GlyphBatch()` (дефолт — батчинг; явный `nil` — legacy-путь) и передаёт его в 4-аргументный `drawPage`. `testGlyphBatchParity`: полная матрица cache nil/fresh × batch nil/fresh — байтовое равенство пикселей для unicode-фикстуры (ASCII + кириллица + CJK + combining + **настоящая GB11 ZWJ-цепочка** `👨‍👩‍👧` + control; проверить, что `brd_print_row_clusters` даёт `comp_count > 1`), styled-фикстуры (`BRD_LANG_CS`, syntax colors), многострочной фикстуры с пустой строкой и `pageNumbers: true` при последней строке в конце цветного токена (flush до footer/цвета). `testGlyphBatchSplits`: точные границы — однострочная монохромная строка короче колонок → `drawCalls == 1`, `glyphCount` равен ожидаемому (из числа кластеров строки, с пробелами); многострочная монохромная → `drawCalls == числу непустых строк`; styled однострочная → `drawCalls == числу смежных сегментов стиля` (и `< числа кластеров`, если сегментов меньше); фикстура с GB11/многоглифовым кластером → `glyphCount > clusterCount`; пустой `flush` не меняет `drawCalls`; синтетический `UnitShape` из двух runs проверяет, что позиции второго run взяты с теми же индексами (сравнение пикселей batch-пути с прямыми per-run `CTFontDrawGlyphs`). Существующие `testShapeCacheIntegration`/`testPainterCacheParity` переводятся на явный выбор batch в матрице; все кейсы — в `main()`. PDF-проверка: отрисовать одну страницу в `CGPDFContext` legacy vs batched, извлечь текст через PDFKit и сверить сохранение пробелов/слов (не только compact) |
| 5 | `tests/test_perf_mac.swift:353-418`, `:13-28` | `measurePrintPage` меряет cached/uncached | A/B батчинга (same-session, честная изоляция): перед замерами per-page warm-up (как сейчас, `cache: nil`); в **каждом** измеряемом замыкании создаётся свой свежий `UnitShapeCache()` (как production), `legacy` = 4-арг `cache: fresh, batch: nil`, `batched` = 4-арг `cache: fresh, batch: GlyphBatch()`; порядок внутри итерации чередуется (чётные — legacy→batched, нечётные — batched→legacy); печать paired-ratio и медиан. Плюс PDF-кейс: `testPrintPagePDF` — та же A4-геометрия/проза, `CGPDFContext` (страницы `beginPDFPage`/`endPDFPage`, scale/state вне замера), warm-up обеих веток, `MacPerf.measure` вокруг одного `PrintPainter.drawPage`, 5–10 итераций, тот же paired A/B. Существующие `cached` (2-арг production: кэш+батч) и `uncached` (3-арг `cache: nil`: без кэша, но **с батчингом**) сохраняются; `cached ≤ 0.75 × uncached` и бюджеты 12 (cached median) / 30 (uncached median) / 100 (cached worst) остаются; CJK — baseline + печать batched/legacy (без strict ratio) |

## Профиль и критерии

- **Обязательные (strict) критерии:**
  1. **Пиксели:** побайтовое совпадение полной матрицы cache × batch (тест
     `testGlyphBatchParity`), все существующие тесты и гейты зелёные.
  2. **PDF (основной perf-критерий):** same-session A/B `testPrintPagePDF`
     (честный свежий кэш в каждом замере, warm-up, 5–10 итераций, paired
     ratios) — цель `batched ≤ 0.85 × legacy`; порог в strict-ассерте
     калибруется по факту 3–5 сессий (не ослаблять молча; фактические числа
     и порог — в «Результат реализации»/memo). В `sample` production PDF
     (`testFullPDFBaseline`, 3–5 прогонов) доля `CTFontDrawGlyphs` в
     `drawPage` должна измеримо упасть относительно ~68 % (до/после, те же
     условия).
  3. **Bitmap:** A/B на `print_page`/`print_page_prose` (протокол выше) —
     цель `batched ≤ 0.90 × legacy`; strict-порог ставится по калибровке:
     если устойчивый выигрыш ≥10 % — `batched ≤ 0.90 × legacy` в strict;
     если выигрыш меньше/в шуме — strict-ratio не добавляется, печатается
     baseline (решение фиксируется в результате, не маскируется).
  4. Экранные кейсы `render_hscroll`/`render_vscroll` — база/после в пределах
     шума (ориентир 10–11 / 22–24 мс Debug); `nil`-путь `RowPainter` не
     изменён.
- **CJK:** strict ratio не ставится; печатается `batched/legacy` и
  `cached/uncached` на 3 сессиях, проверяется отсутствие регресса >5 %
  вручную/по baseline (при регрессе — разбор fallback-шрифтов).
- **Методика:** Debug; `sample` — 3–5 прогонов на контекст (PDF и bitmap
  отдельно), фиксировать число сэмплов и долю; Release-замер — только по
  явному указанию, в критерий не входит.

## Тесты и гейты

- `test_print_mac`: существующие кейсы + `testGlyphBatchParity`,
  `testGlyphBatchSplits` (+ PDF-extraction parity); `test_perf_mac`:
  `measurePrintPage` с paired A/B и новый `testPrintPagePDF`, регистрация в
  `main()` (`test_perf_mac.swift:13-28`); новых ctest-записей нет, счётчик
  78 = 76 blocking + 2 perf не меняется; runtime `test_perf_mac`/strict
  растёт (legacy-проход + PDF-кейс) — измерить и записать.
- Гейт: `./build.sh Debug`; `ctest --test-dir build -LE perf` **76/76**;
  strict perf `ctest --test-dir build -L perf --repeat until-pass:3` **2/2**;
  `test_print_mac` отдельно; профиль `sample` на `test_print_mac`/PDF и
  `test_perf_mac`/bitmap до/после — числа в memo.
- CMake не меняется: новые типы/кейсы в уже компилируемых файлах;
  `GlyphBatch`, `init()`, `drawCalls`, `glyphCount`, 4-аргументный `drawPage`
  — `internal` (тесты компилируются в том же модуле, `CMakeLists.txt:503-559`).
- Комментарии в коде — только английские (AGENTS.md); Release не собирается.

## Риски

- **Пиксели:** батч-вызов CoreGraphics может отличаться от per-cluster
  растеризацией/порядком; `testGlyphBatchParity` — побайтовое сравнение
  буферов. При любом расхождении батчинг не принимать: разбирать, какие
  кластеры/шрифты/стили дают различие, и откатывать к per-unit пути, пока
  parity не станет побайтовой. Позиции/формула/состояние контекста
  (`textMatrix=.identity`, `textPosition=.zero`, fill color до flush) —
  зеркально `drawShape`; инварианты `glyphs.count == positions.count` и
  `currentFont != nil` в `flush`.
- **Цвет/порядок:** flush при смене style обязан идти до `setFillColor`;
  финальный flush — безусловно после строк и до `if page_numbers`/footer;
  между строками батч сбрасывается сменой `lastStyle = -1` на входе
  `drawClusters` (один flush на строку — допустимо, вызовов всё равно на
  два порядка меньше); пустая строка не создаёт flush.
- **Шрифты fallback/CJK:** сравнение по `ObjectIdentifier` + `CFEqual`;
  равные дескрипторы не должны склеиваться ошибочно (CFEqual — семантика
  шрифта); пер-кластерный fallback (много объектов) остаётся корректным,
  просто чаще flush; `CFEqual` на каждом кластере CJK — учесть в baseline.
- **PDF-контекст:** `CTFontDrawGlyphs` с массивом может изменить структуру
  PDF-content stream; `testFullPDFBaseline` проверяет число страниц и
  извлечение `row0tail`/`row1999tail`, плюс новый PDF-extraction parity
  проверяет пробелы/слова; побайтовое равенство PDF не требуется.
- **Экран/`nil`-путь:** `RowPainter` не передаёт batch; `drawShape` не
  меняется; перемерить экранные кейсы. Одиночный fast-path в самом
  `drawShape` (ускорение экрана) — вне этапа, чтобы не менять legacy-baseline.
- **Runtime тестов:** A/B + PDF-кейс увеличивают `test_perf_mac`/strict;
  следить за TIMEOUT 120/300 с; `print_page_cjk` — без новых strict-порогов.
- **Порог bitmap:** 0.85/0.90 может не подтвердиться профилем (33 % bucket
  включает растеризацию); поэтому PDF — основной критерий, bitmap-порог
  калибруется и при слабом эффекте остаётся baseline (см. критерии).

## Не входит

- Кросс-страничный кэш шейпинга/общие `GridMetrics`/`CTFont` на job
  (`PrintView.metrics` уже есть, но `PrintPainter` создаёт шрифт на страницу;
  выигрыш после page-local кэша мал — отдельный этап при необходимости).
- Экранный батчинг `RowPainter`, inline-ключ `ShapeKey`/отказ от аллокации
  `[UniChar]` в `drawClusters`, ASCII fast path.
- Release-гейт и замер, физический принтер, Windows/D2D/GDI.

## Результат реализации (2026-12-14)

- **Код:** `CoreTextGrid.GlyphBatch` (`internal final class`, page-local):
  переиспользуемые `[CGGlyph]`/`[CGPoint]`/scratch, fast path для
  single-glyph, позиции по формуле `drawShape` для всех глифов `UnitShape`
  и срезы позиций по тем же индексам на каждый run, `ObjectIdentifier` +
  `CFEqual` для шрифтов, пустой `flush` — no-op, счётчики `drawCalls`/
  `glyphCount`. `drawClusters`/`drawUnit` получили `batch: GlyphBatch? =
  nil`; при смене style — `batch?.flush` до `setFillColor`; `nil`-путь
  экрана (`RowPainter`) не изменён. `PrintPainter`: 2-арг и 3-арг
  (`cache:`) overload'ы создают свежий `GlyphBatch`; 4-арг
  `drawPage(ctx:context:cache:batch:)` с `nil` — legacy для A/B; финальный
  `batch?.flush` после строк и до `drawFooter`.
- **Тесты:** `testGlyphBatchParity` (матрица cache × batch, unicode + ZWJ
  GB11 `👨‍👩‍👧` + styled + rows-footer с `pageNumbers`), `testGlyphBatchSplits`
  (mono: 1 вызов / 10 глифов; многострочная с пустой: 2 / 8; styled: 16
  глифов, вызовов >1 и <16; GB11 `glyphCount > 1`; синтетические сегменты
  стиля: 1 затем 2 вызова; пустой flush), `testGlyphBatchMultiRun`
  (двух-рунный `UnitShape`: пиксели совпадают с прямыми per-run вызовами),
  `testGlyphBatchPDFExtraction` (PDFKit-строка legacy == batched, слова и
  пробелы `int a = 42` сохранены). `test_perf_mac`: paired A/B со свежим
  кэшем внутри каждого замера и чередованием порядка (10 итераций) +
  `testPrintPagePDF` (страница 1 в `CGPDFContext`, 6 итераций, `endPDFPage`
  внутри замера).
- **Числа (Debug, эта машина, strict-прогон):** bitmap `print_page`
  batched 3.52 / legacy 5.38 мс (**1.53×**, paired 0.66), cached/uncached
  3.46 / 11.62 (**3.36×**); `print_page_prose` batched 5.23 / 8.28
  (**1.58×**, paired 0.65), cached/uncached 5.33 / 18.03 (**3.38×**);
  `print_page_cjk` batched 9.19 / 10.82 (**1.18×**, paired 0.84),
  cached/uncached 0.99× (нейтрально); `print_page_pdf` batched 5.70 /
  legacy 19.61 мс (**3.44×**, paired 0.29); production
  `testFullPDFBaseline` — **3.9 мс/страница** (146.0 мс / 37 стр.) против
  9.4–12.4 до. `sample` production PDF: `CTFontDrawGlyphs` 12 из 71 сэмпла
  ветки `drawPage` (~17 %) против 213 из 311 (~68 %) до. Экран:
  `render_hscroll` 10.48, `render_vscroll` 23.58 — шум относительно базы.
- **Пороги strict:** bitmap `paired ≤ 0.90`, PDF `paired ≤ 0.85`,
  PDF batched median ≤ 30 мс; существующие cache ratio 0.75 и бюджеты
  12/30/100 сохранены.
- **Гейт:** `./build.sh Debug`; `ctest --test-dir build -LE perf` **76/76**;
  strict perf `ctest --test-dir build -L perf --repeat until-pass:3`
  **2/2** (3.45 с). Новых ctest-записей нет; CMake не менялся.
- **Не проверено:** Release-замер (по указанию), физический принтер,
  Windows/D2D/GDI; кросс-страничный кэш и inline-ключ — вне этапа.
