# Аудит плана E24-2 (батчинг отрисовки глифов в mac-печати) (2026-12-14)

**Вход:** `docs/notes/plan_e24_2_print_draw_batch_2026-12-14.md` (ред. 1).
**Метод:** независимый read-only аудит: сверены
`src/platform/mac/render/CoreTextGrid.swift`, `src/platform/mac/print/PrintPainter.swift`,
`src/platform/mac/print/PrintView.swift`, `src/platform/mac/print/PrintJob.swift`,
`src/platform/mac/render/RowPainter.swift`, `tests/test_print_mac.swift`,
`tests/test_perf_mac.swift`, `tests/mac_perf.swift`, `CMakeLists.txt`,
`docs/notes/plan_e24_1_print_shape_cache_2026-12-14.md` и аудит E24-1,
`memo/facts-macos.md`, `src/core/brd_cluster.{c,h}`; проверена компиляция
Swift-паттернов текущим `swiftc` (6.4.2, проект в Swift 5 language mode);
прогнаны `./build/test_perf_mac`, `./build/test_print_mac`, `sample` на
живых процессах, `ctest -N`. Рабочие файлы не менялись.

**Вердикт: approve-with-changes** — дизайн `GlyphBatch` корректен и
вписывается в текущий код/владение/main-thread-контракт; Swift/API
компилируется (defaulted-параметр перед обязательным допустим, `internal`
виден тестам в том же модуле, `ObjectIdentifier(CTFont)`/`CFEqual` уже
используются). Но контракт perf A/B имеет blocker по времени жизни кэша,
тесты частично недискриминирующие и не покрывают multi-run/GB11, а
bitmap-порог 15 % не обоснован профилем; PDF должен стать основным
критерием.

## Blocker

1. **Время жизни кэша в perf A/B неоднозначно и может сделать метрику
   недействительной.** План `:49` пишет `legacy = drawPage(... cache:
   freshCache, batch: nil)` против `batched = drawPage(... cache:
   freshCache, batch: GlyphBatch())` с «свежий кэш на итерацию». Если один
   и тот же `freshCache` передаётся в оба вызова итерации, `legacy`
   заполняет кэш, а `batched` получает прогретые хиты и не платит шейпинг —
   отношение измеряет переиспользование кэша E24-1, а не батчинг, и может
   пройти `0.85` тривиально (~2.6× разница уже есть в
   `test_perf_mac.swift:386-404`). **Правка:** свой
   `UnitShapeCache()` создаётся **внутри каждого** измеряемого замыкания
   (legacy и batched), как production `drawPage(ctx:context:)` в
   `PrintPainter.swift:25-28`; per-page fallback-warm-up
   (`test_perf_mac.swift:393-395`) до обоих; чередовать порядок измерений по
   итерациям или мерить оба порядка; печатать paired per-iteration ratios и
   медиану, а не отношение медиан по разным страницам. Явно указать, что
   3-аргументный `drawPage(ctx:context:cache:)` по строке 3 плана создаёт
   `GlyphBatch`, поэтому существующий `uncached`-базлайн (`cache: nil`)
   становится батченным; сохраняемую проверку `cached ≤ 0.75 × uncached`
   (`test_perf_mac.swift:415-416`) переоценить с учётом этого.

## Major

1. **`batched ≤ 0.85 × legacy` на bitmap не обоснован и близок к потолку
   профиля.** По самому плану `:23-29` `CTFontDrawGlyphs` — ~31–33 %
   cached bitmap-страницы, но этот inclusive-bucket включает саму
   растеризацию глифов и per-call setup; батчинг убирает только setup
   вызовов и аллокацию `[CGPoint]` в `CoreTextGrid.swift:161` (и, возможно,
   slice/ARC-оверхед), но не растеризацию. 15 % общего выигрыша требуют
   убрать примерно половину всего `CTFontDrawGlyphs`; если per-call overhead
   в меньшинстве, strict-гейт провалится, а план предлагает лишь «разобрать
   профилем». Выборки 42/61 сэмпла малы (±8–9 %). **Правка:** либо сделать
   одноразовый прототип/микробенчмарк до фиксации порога, либо сделать
   bitmap-ratio измеряемым/калибруемым (возможно, ниже или
   informative-only), а основным критерием — production PDF
   (`testFullPDFBaseline`, ~68 % `drawPage`): явная цель по per-page ms и/или
   доле `CTFontDrawGlyphs` после 3–5 прогонов `sample`. Не отменять весь
   дизайн из-за несработавшего bitmap-порога.

2. **Предложенные тесты не покрывают самые рискованные пути, один assert
   недискриминирующий.**
   - В `testGlyphBatchSplits` «вызовов не меньше числа смен стиля» — только
     нижняя граница: `drawCalls == clusterCount` (без внутристрочного
     батчинга) тоже её проходит. Нужны верхние/точные границы: для
     однострочной монохромной фикстуры короче 77 колонок —
     `drawCalls == 1` и `glyphCount == N`; для styled однострочной —
     `drawCalls == число смежных сегментов стиля` (+ смены шрифта), и
     `< clusterCount`, если сегментов меньше; фикстура без wrap либо с
     учётом per-row flush.
   - «`glyphCount` равен числу нарисованных глифов» не имеет независимого
     ожидаемого значения; задать его из фикстуры (включая пробелы) или
     суммой независимо отшейпленных глифов; добавить multi-glyph/GB11
     кластер, где `glyphCount > clusterCount` наблюдаемо.
   - Unicode-фикстура из `testPainterCacheParity` (`test_print_mac.swift:432-433`:
     `"A а 中 e\u{301} 👍🏽 \u{7} A\n"`) **не содержит настоящей GB11
     ZWJ-цепочки**: по `src/core/brd_cluster.c:74-96` `comp_count > 1`
     требует U+200D между pictograph'ами; `👍🏽` — base + modifier в одном
     компоненте. Добавить явную ZWJ-последовательность (например
     `👨‍👩‍👧`) и желательно кластер с `UnitShape.runs.count > 1`; проверить
     `comp_count > 1`/`runs.count > 1`.
   - Добавить многострочную/пустую фикстуру (per-row `lastStyle = -1`,
     пропуск пустых строк `PrintPainter.swift:59-61`, смена baseline) и
     styled-страницу с `pageNumbers: true`, где последняя строка кончается
     цветным токеном (ловит flush после footer/цвета). Проверить, что пустой
     `flush` — no-op и не инкрементит `drawCalls`.
   - Существующий `testPainterCacheParity` вызывает `rawPage` без `batch`;
     после дефолта `GlyphBatch()` он сравнит cache-off-batched против
     cache-on-batched. Нужна полная матрица batch on/off × cache on/off
     (или как минимум batch-parity с обоими cache-режимами), чтобы покрыть
     взаимодействие E24-1 и E24-2.

3. **`drawPage`-overload'ы молча меняют семантику существующих вызовов;
   план должен определить её явно.** Строка 3 (`:47`) заставляет и
   2-аргументный, и существующий 3-аргументный `drawPage(ctx:context:cache:)`
   создавать `GlyphBatch`. Это меняет (а) `rawPage(..., cache: nil)` в
   `testShapeCacheIntegration`/`testPainterCacheParity`; (б) `uncached`-ветку
   `measurePrintPage`; (в) любой вызывающий, использовавший `cache: nil`
   как legacy-baseline. Допустимо оставить батчинг в cache-only overload,
   но план обязан это явно сказать и поправить тесты/подписи perf; иначе
   сделать 3-аргументный с `batch: nil` и вести батч-вызовы через
   4-аргументный. У 4-аргументного не должно быть defaulted `batch`
   (неоднозначность); `GlyphBatch`, `init()`, `drawCalls`, `glyphCount` и
   4-аргументный `drawPage` — `internal` (тесты в том же модуле,
   `CMakeLists.txt:547`). Исправить опечатку в плане `:46`
   (`batch.append(shape:ctx:)` против `append(shape:x:boxW:baselineY:ctx:)`
   в `:45`).

4. **Семантика позиций для multi-run `UnitShape` требует явного
   инварианта.** Строка 1 даёт верную общую формулу (`Σ_{j=i}^{total-1}` по
   всему `UnitShape`, как `CoreTextGrid.swift:160-169`), но сокращение в
   строке 2 и «многорунный `UnitShape` идёт по runs» провоцирует неверный
   подсчёт суффиксов по run/срезу. Явно: позиции считаются для всех
   `shape.glyphs.count` глифов целиком, затем на каждый run копируются срез
   глифов и срез позиций с **теми же индексами**; в `flush` — инварианты
   `glyphs.count == positions.count`, `currentFont != nil`; счётчики растут
   только в непустой ветке. Синтетический `UnitShape` из двух runs —
   дешёвый unit-тест без зависимости от страничной фикстуры.

5. **Критерий CJK «не ухудшает >5 %» не обеспечен тестом.** В плане `:49,62-63`
   ratio для `print_page_cjk` отключён, но одновременно заявлен критерий
   «не ухудшает >5 %». Сейчас cached CJK уже ~0.96× uncached на этом
   бинарнике (`10.61` против `10.16`; план записал `11.16`/`10.35`, 0.93×),
   а батчинг fallback-кластеров может давать flush на каждой смене шрифта
   или overhead `CFEqual`. **Правка:** определить базу сравнения явно
   (batched vs legacy, same-session, свежий кэш), либо добавить мягкий
   strict-assert (например `batched ≤ 1.05 × legacy`, если шум позволяет,
   с repeat-политикой), либо записать как наблюдательный baseline с числом
   прогонов; не подавать как критерий, пока не измерено.

6. **Фактические дрейфы и слабость методики профиля/бюджетов.**
   - Перезапуск `./build/test_perf_mac` аудитом: `print_page` cached 5.17 /
     uncached 13.65 (2.64×); prose 7.96 / 21.60 (2.71×); CJK 10.61 / 10.16
     (0.96×); экран 10.40 / 22.96. `./build/test_print_mac`: full PDF
     334.9 мс, 9.1 мс/страница, 37 стр., runtime 3.39 с. База плана
     (`5.50/14.22`, `8.41/21.84`, `11.16/10.35`, `9.4 мс/стр`) в пределах
     дрейфа сессии, но не воспроизводится точно; не привязывать абсолютные
     выводы к ней; same-session A/B — правильно.
   - План `:49` пишет «uncached 30/100 мс — как в E24-1»; в коде 30 — это
     uncached median, а 100 — **cached worst** (`test_perf_mac.swift:411-414`);
     проверки uncached worst нет. Исправить текст. 12 мс cached median
     рыхлый для prose (сейчас 7.96 мс), поэтому «подтянуть, когда медиана
     <5 мс» для prose никогда не сработает; либо отдельная калибровка
     prose, либо явно назвать 12 мс катастрофическим потолком.
   - Записать команду/число прогонов и фильтр профиля (`sample <pid> 2 1`,
     3–5 прогонов, отдельные накопления для bitmap cached-пути и PDF
     `testFullPDFBaseline`); bitmap-выборка 42/61 сэмпла несёт ±8–9 %
     неопределённости — больше порога 15 %. Определить численно «измеримое
     снижение доли `CTFontDrawGlyphs`».
   - Ссылки на строки: `test_perf_mac.swift:353-418` и `:397` точны;
     `PrintPainter.swift:25-122` точен; `CoreTextGrid` `:56-123` покрывает
     `drawClusters` (`:56-102`) и `drawUnit` (`:107-123`), но `drawUnit`
     начинается с 107, не с 56. `rawPage` — `test_print_mac.swift:133-169`.
     Утверждение, что `shape.glyphs[slice]`/`positions[slice]` — «копии
     массивов» (`:34`), скорее преувеличено: срезы `Array` — COW-вью;
     определённая аллокация — новый `positions` в `CoreTextGrid.swift:161`.
     Выводы о бюджетах не должны опираться на «копии срезов».

7. **PDF-content/extraction-проверка тонка относительно PDF-риска.**
   Батчинг меняет группировку PDF content stream (план признаёт `:96-99`);
   `testFullPDFBaseline` проверяет только `compact.contains("row0tail")`/
   `"row1999tail"` после удаления всех пробелов
   (`test_print_mac.swift:1241-1244`) и не заметит изменение пробелов/
   межсловных интервалов; `testE2EPDF` проверяет лишь `"Hello"`, `"мир"`,
   compact `"你好"` и footer. Добавить хотя бы один assert на извлечение
   multi-word текста с пробелами (или явно зафиксировать, что PDFKit
   извлекает до/после, и принять), PDFKit-тесты оставить в гейте.

## Minor

- **GB11/компоненты:** `brd_cluster.c:74-96` делит компоненты только для
  ZWJ-цепочек; убедиться, что фикстура реально даёт `comp_count > 1`
  (`c.compCells`/`compU16`); см. `src/core/brd_cluster.h:40-46`.
- **Пустые/краевые случаи в спецификации:** `flush` безопасен при
  `currentFont == nil` (без force unwrap); финальный `batch?.flush(ctx:)` —
  вне `if context.style.page_numbers` и до `drawFooter`; фон/цвет/обводка
  `drawPage` не меняются. Порядок в плане (`:47,:87-90`) верен, но
  безусловное размещение финального flush надо записать явно.
- **Scope/дешёвый follow-up:** отказ от кросс-страничного кэша разумен
  (page-local кэш уже убирает почти весь шейпинг; `PrintPainter.swift:45-47`
  пересоздаёт `GridMetrics`/шрифт на страницу; `PrintView.metrics`
  (`PrintView.swift:17`) painter'ом не используется). Оставшаяся аллокация
  `Array(u16[...])` + lookup `ShapeKey` (`CoreTextGrid.swift:85,95,40`) —
  ~3–5 из 42 bitmap-сэмплов, явный кандидат-запасной ход, если 0.85 на
  bitmap не выйдет; одиночный fast-path в `drawShape` помог бы экрану
  (`RowPainter.swift:363`), но ускорит и legacy-базлайн — не смешивать с
  этапом; упомянуть как контингенцию.
- **CJK:** сохранять per-page warm-up (`test_perf_mac.swift:393-395`) до
  обоих замеров A/B; без него первое разрешение fallback-шрифтов исказит
  CJK.
- **Гейт/правила:** Release-сборка/тесты планом не требуются (`:59`,
  соответствие AGENTS.md); счётчики 78 total = 76 blocking + 2 perf верны
  (`ctest -N`; perf — `test_perf_mac_strict` и `test_brd_doc_perf`), runtime
  `test_perf_mac` (~3.4 с) оставляет место под 120/300 с даже с лишним
  проходом. CMake действительно менять не нужно (`CMakeLists.txt:503-559`,
  `bred4_add_test_mac` компилирует тест и общие исходники в один модуль).
  Комментарии в коде — только по-английски (AGENTS.md).

## Верно без правок

- Вызовы `drawClusters`/`drawUnit` в `RowPainter.swift:283-284,363-368`
  остаются на `nil`-пути с labeled-аргументами; добавление
  `batch: GlyphBatch? = nil` после `cache` сохраняет поведение экрана.
- Порядок fill color (`flush` до `setFillColor` в
  `CoreTextGrid.swift:71-74`), flush при смене шрифта, page-end flush до
  `drawFooter` (`PrintPainter.swift:119-121`), ранний break по
  `clipEndCell`, пропуск пустых строк и page-local main-thread lifetime
  соответствуют существующему control flow.
- Во время аудита рабочее дерево не менялось.
