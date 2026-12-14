# План: E24-1 — кэш шейпинга кластеров в печати mac (2026-12-14, ред. 2 после аудита)

Вход: `docs/notes/audit_2026-12-11.md` (E24-1), H6M-результат
(`docs/notes/plan_p3_h5m_h6m_mac_2026-12-14.md`: буферы переиспользованы,
per-cluster `CTLine` остался долгом), независимый аудит плана
`docs/notes/audit_plan_e24_1_print_shape_cache_2026-12-14.md`.
Ритм: план → аудит → правки → коммит «план+аудит» → реализация → гейт → memo.

**Измеренная база (аудит, эта машина).** Bitmap `PrintPage` Debug:
13.56–14.01 мс median (один прогон под `sample` — 17.99), Release 7.72;
production PDF `testFullPDFBaseline` — 15.7 мс/страница Debug, 11.0 Release.
A4 12 pt Menlo: ~54 ряда × ~77 колонок ≈ 4.1 тыс. кластеров на страницу;
`sample_lang.json` — 42 уникальных UTF-16-юнита (41 без `\n`), проза 2000
строк — 39 символов, т.е. ~99 % попаданий. Профиль: в bitmap-странице
non-draw путь `drawUnit` (шейпинг + attributed + runs) ~80 %, в PDF
`CTFontDrawGlyphs` ~53 %, шейпинг ~47 %. Отсюда: 2× реалистично в bitmap,
в PDF ожидается ~1.8×.

**Факт.** `PrintPainter.drawPage` переиспользует массивы строк, но на
каждый кластер вызывает `CoreTextGrid.drawUnit`
(`src/platform/mac/render/CoreTextGrid.swift:63-114`): CFString →
attributed string → `CTLineCreateWithAttributedString` → `CTLineGetGlyphRuns`
→ копирование глифов/advance'ов → `CTFontDrawGlyphs`. Форма кластера —
чистая функция `(font, UTF-16)`; уникальных кластеров на странице на два
порядка меньше. `PrintJob`/`PrintView` — main-thread only, шрифт создаётся
на страницу, поэтому кэш page-local без синхронизации.

## E24-1. Кэш формы кластера

| # | Место | Сейчас | Правка |
|---|---|---|---|
| 1 | `CoreTextGrid.swift:63-114` | форма кластера считается в `drawUnit` на каждый вызов | `struct UnitShape` (`[CGGlyph]`, `[CGSize]`, `[(CTFont, start, count)]`) + `makeShape(u16, font) -> UnitShape?`; `drawUnit` рисует по форме. **Семантика отказов:** пустой `u16` → `nil` до кэша; `CFAttributedStringCreate == nil` → `nil`; ноль runs/глифов → `nil`; `nil` не кэшировать; порядок runs и `CTRunGetAttributes`-`as! CTFont` сохранить; на попадании по-прежнему выставлять `ctx.textMatrix = .identity`, `ctx.textPosition = .zero` и fill color в `drawClusters` — в кэш идут только глифы/advances/runs, позиции считаются от `x/boxW/baseline` |
| 2 | `CoreTextGrid.swift` | — | `struct ShapeKey: Hashable { let font: ObjectIdentifier; let u16: [UniChar] }` (**не кортеж** — Swift-кортежи не `Hashable`). Ключ — только **владеющий** `[UniChar]` (существующий `Array(u16[...])`; вставка делает retain буфера, второй копии нет; lookup-массив аллоцируется и сегодня). Запрещены `ArraySlice`/`String`/указатели: слайс увидит перезапись `out16` следующей строкой, `String` схлопнет unpaired surrogates. `final class UnitShapeCache` (`internal`): `capacity` 8192 (~2 страницы по 4.1 тыс.), при переполнении прекращает вставки, не вытесняет и не растёт; `count` для тестов; `shape(for:font:make:)` вызывает `make` на промахе/переполнении — это же счётчик для unit-теста |
| 3 | `CoreTextGrid.drawClusters`/`drawUnit` (`:11-56`, `:63`) | без кэша | параметр `cache: UnitShapeCache? = nil`; `nil` — тонкий прежний путь без лишних копий (экранный `RowPainter` не меняется); `PrintPainter` передаёт page-local кэш. Все labeled-вызовы компилируются, экранная семантика прежняя |
| 4 | `PrintPainter.swift:25-103,100` | `drawClusters` без кэша | два входа: production `drawPage(ctx:context:)` создаёт свежий кэш и зовёт `drawPage(ctx:context:cache:)`; внутренний overload с `cache: UnitShapeCache?` (`nil` — выключить) нужен для A/B и pixel-parity, production-вызов `PrintView.draw` не меняется |
| 5 | `tests/test_print_mac.swift` | пиксельные тесты проверяют ink, не точные байты | `main()` получает `testShapeCacheHitsAndCap`, `testShapeCacheIntegration`, `testPainterCacheParity`. Parity: одна и та же страница в два одинаковых `CGContext` — `cache: nil` против свежего кэша, побайтовый `memcmp` буферов; фикстура — ASCII + кириллица + CJK + combining/GB11 + control + один глиф в двух стилях (syntax colors on/off). Integration: `drawClusters`/`drawPage` с инжектированным кэшем → `count > 0` (без проводки 0). Cap: `make`-вызовы считаются, второй запрос не вызывает `make`, `count ≤ capacity`, после переполнения вставки нет |

## Профиль и критерии

- **Профильный гейт:** `sample <pid> 2 1` на bitmap `TestPerfMac.testPrintPage`
  и отдельно на PDF `TestPrintMac.testFullPDFBaseline`, 3–5 прогонов, фильтр
  `PrintPainter.drawPage`/`CoreTextGrid.drawUnit`/`drawClusters`; мерить
  **инклюзивно всё, кроме ветки `CTFontDrawGlyphs`** (`makeShape`), порог
  ≥30 % от `drawClusters` в обоих контекстах. Порог по одной
  `CTLineCreate` (13–16 %) ложен — не использовать.
- **Критерий:** в одной сессии cache-off/cache-on на `sample_lang` и
  `PrintPageProse` — **≥2×** (bitmap), production-PDF — **≥1.5×** (профиль
  даёт ~1.8×); абсолютный потолок только как катастрофический (≤60 мс).
  Debug обязателен; Release-замер — только по явному указанию, в критерий
  не входит.
- **CJK/all-unique:** отдельный замер смешанной/CJK-страницы; ожидаемо
  нейтрально или небольшой регресс. Если регресс >5 %, добавить hit-rate
  guard (первые N промахов → отключить вставки) и записать; cap 8192
  обоснован ~2×4.1 тыс. юнитов страницы.

## Тесты и гейты

- `test_print_mac`: новые кейсы в `main()`; существующие пиксельные тесты
  проходят через production-кэш.
- `test_perf_mac`: `PrintPage` (sample_lang) и новый `PrintPageProse` —
  `DocFixture(text:)`/`init(data:)` по образцу path-версии (`malloc` +
  `brd_file_from_mem` + `flo_pool_create(64, posix_vmem_ops())` +
  `brd_doc_from_file`), 2000 **разных** строк прозы, та же A4-геометрия;
  добавить в `main()`. CMake не меняется (исходники уже в
  `BRED4_MAC_TEST_SOURCES`); ctest-счётчик 78 не меняется, но runtime
  `test_perf_mac` (и strict-варианта) удваивается — записать.
- Strict-бюджет: после калибровки ~10–12 мс **или** проверка
  `cached ≤ 0.75 × uncached` в одном прогоне (лучше); 60 мс — только
  катастрофический потолок, назвать явно. Debug-прогон обязателен.
- Экран: `nil`-путь тонкий; перемерить `render_hscroll`/`render_vscroll`
  (текущие бюджеты 100 мс слишком свободные) и записать числа в memo.
- Гейт: `./build.sh Debug`, `ctest --test-dir build -LE perf`, strict perf
  `ctest -L perf --repeat until-pass:3`. Release — по указанию.

## Риски

- Хэширование `[UniChar]` на каждый кластер; при алфавитном тексте
  окупается (~99 % попаданий), на CJK — замер; при регрессе — hit-rate
  guard.
- Кэш держит `CTFont` fallback-runs и глифы; cap 8192 page-local ограничивает
  память; переполнение — деградация к старому пути, не ошибка.
- `ObjectIdentifier(CTFont)` безопасен только при page-local lifetime: он
  исключает address reuse и держит fallback-шрифты; кросс-страничный кэш
  (если когда-нибудь) — ключ `(fontName, size, u16)`/`CFEqual`.
- Пиксели: parity-тест побайтовый; ASCII fast path в этот этап не входит.
  Если после кэша останется draw-доминанта (PDF ~53 %), следующий шаг —
  батчинг `CTFontDrawGlyphs` по кластерам одного шрифта/цвета, а не
  `CTFontGetGlyphsForCharacters` (он всё равно рисует по кластеру).
- Экранный `RowPainter` получает `nil`; рефакторинг `drawUnit` меняет общий
  код — экранные perf-числа сверяются.
- Кросс-сессионные числа (17.00/16.3) внутри шума; база — same-session
  cache-off, условия (Debug, загрузка) в memo.

## Не входит

- Экранный кэш `RowPainter`/`RowCache`, кросс-страничный кэш на
  `PrintJob`/`PrintView`, батчинг draw-вызовов, ASCII fast path.
- Windows-печать, D2D/GDI, Release-гейт (по указанию).

## Результат реализации (2026-12-14)

- **Код:** `CoreTextGrid.UnitShape`/`makeShape`/`drawShape`/`ShapeKey`/
  `UnitShapeCache` (internal, `capacity` 8192, закрывается при переполнении);
  `drawClusters`/`drawUnit` получили `cache: UnitShapeCache? = nil`;
  `PrintPainter.drawPage(ctx:context:)` создаёт page-local кэш, внутренний
  overload принимает `cache: nil` для parity/A-B. Экранный `RowPainter`
  остаётся на `nil`-пути.
- **Fallback-кластеры не кэшируются:** `CTRun`-шрифт не равен базовому
  (`CFEqual` false) — удержание тысяч per-line fallback `CTFont` дороже
  повторного шейпинга; такие кластеры идут прежним путём.
- **Замеры (Debug, эта машина):** `print_page` 5.14–5.20 мс против
  13.56–13.79 без кэша — **2.6×**; `print_page_prose` 7.9 против 21.3–21.6
  — **2.7×**; production PDF `testFullPDFBaseline` — 9.1 мс/страница
  против 15.7 в базе аудита (~1.7×); CJK/all-unique — 10.5 против 10.2
  (**0.97×**, нейтрально; без per-page warm-up первый рисунок страницы
  платит разрешение fallback-шрифтов, 86 мс — это артефакт теста, не кэша).
  Экран: `render_hscroll` 10.1–10.8 мс (база 10.45), `render_vscroll`
  22.8–23.5 (база 22.4) — шум, `nil`-путь не сломан.
- **Тесты:** `ShapeCacheHitsAndCap` (make-вызовы, cap, закрытие),
  `ShapeCacheFallbackBypass` (CJK не кэшируется), `ShapeCacheIntegration`
  (`drawPage` реально смотрит в кэш, `count == 1`), `PainterCacheParity`
  (побайтовое совпадение unicode и styled страниц с `nil`-кэшем);
  `test_perf_mac` — ratio-проверки `cached ≤ 0.75 × uncached` в strict,
  бюджеты 12/30/100 мс, CJK — только baseline (ratio не проверяется).
- **Гейт:** `./build.sh Debug`; `ctest -LE perf` **76/76**; strict perf
  `ctest -L perf --repeat until-pass:3` — 2/2.
- **Не проверено:** Release-замер (по указанию), реальная печать на
  принтере, Windows/D2D/GDI; кросс-страничный кэш не делался.
