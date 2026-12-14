# Аудит плана E24-1 (кэш шейпинга кластеров печати) (2026-12-14)

**Вход:** `docs/notes/plan_e24_1_print_shape_cache_2026-12-14.md`.
**Метод:** независимый read-only аудит: сверены `src/platform/mac/render/CoreTextGrid.swift`,
`src/platform/mac/print/PrintPainter.swift`, `src/platform/mac/render/RowPainter.swift`,
`src/platform/mac/render/GridMetrics.swift`, `src/platform/mac/print/PrintView.swift`,
`src/platform/mac/print/PrintJob.swift`, `tests/test_print_mac.swift`,
`tests/test_perf_mac.swift`, `tests/mac_perf.swift`, `CMakeLists.txt`, `build.sh`;
прогнаны `test_perf_mac` Debug/Release, `test_print_mac`, `sample` и `xcrun xctrace`
на текущих бинарниках; проверены Swift-свойства ключа; `ctest -N` в `build`.
Рабочие файлы не менялись.

**Вердикт: approve-with-changes** — форма кластера действительно является чистой
функцией `(font, UTF-16)`, `UnitShape` faithfully повторяет текущий результат
`drawUnit`, page-local кэш с ключом по identity шрифта корректен, а 2× на
`sample_lang` в bitmap-кейсе `PrintPage` реалистичен (уникальных кластеров ~1 %,
шейпинг в bitmap-профиле ~60–80 %). Но диагностический порог в плане считает не
ту долю, абсолютные 8/60 мс не воспроизводятся между сессиями и не
дискриминируют кэш, нет pixel-parity и интеграционного теста, `PrintPageProse`
не вписывается в существующий `DocFixture`, а ключ-кортеж в Swift не компилируется.

## Blocker

Не найдено: дизайн `UnitShape`/`UnitShapeCache` реализуем, API-проводка
компилируется, page-local lifetime обоснован.

## Major

1. **Порог «CTLineCreate/CTLineGetGlyphRuns ≥30 %» считает не ту долю и
   остановит работу ложно.** `plan:36-38` предлагает остановиться, если эти
   два вызова дают <30 % страницы. На `sample` (1 мс) bitmap-кейса
   `TestPerfMac.testPrintPage` (`tests/test_perf_mac.swift:282-328`) в
   `CoreTextGrid.drawClusters` 98 сэмплов, из них ветка `CTFontDrawGlyphs`
   (`CoreTextGrid.swift:107-109`) — 20, `CTLineCreateWithAttributedString`
   (`:72`) — 16, `CFAttributedStringCreate` (`:71`) — 8; то есть названная пара
   даёт ~16 %, хотя весь не-draw путь `drawUnit` — ~78 сэмплов (~80 %). В
   PDF-профиле `test_print_mac` (full PDF) из 352 сэмплов
   `drawClusters` `CTFontDrawGlyphs` — 185 (~53 %), `CTLineCreate` — 47
   (~13 %), `CFAttributedStringCreate` — 16; шейпинг + attributed string +
   извлечение runs — ~47 %. Порог по одной `CTLineCreate` пройдёт только
   случайно и велит «пересмотреть план» ровно там, где кэш и нужен.
   **Правка:** мерить инклюзивно «всё в `drawUnit`, кроме ветки
   `CTFontDrawGlyphs`» (или время `makeShape`), отдельно на bitmap
   `testPrintPage` и на PDF `testFullPDFBaseline`, порог — ≥30 % от
   `drawClusters` в обоих контекстах; иначе убрать порог и решать по A/B.

2. **Абсолютный критерий ≤8 мс Debug привязан к протухшей базе; 8 мс — это
   ~1,7×, а не 2× от текущего замера.** `plan:39-41` считает 2× от
   16,3–17,3 мс. На этой машине текущие `test_perf_mac` Debug-прогоны дают
   median 13,56 / 13,61 / 13,67 / 13,68 / 13,72 / 13,86 / 13,93 / 14,01 мс
   (один прогон под `sample` — 17,99 мс), Release — 7,72 мс; production-путь
   `test_print_mac` full PDF — 15,7 мс/страница Debug и 11,0 мс Release.
   `16,3/8 = 2,04`, но `13,6/8 = 1,7`. При этом 2× как таковой реалистичен:
   в `assets/perf/sample_lang.json` 42 уникальных UTF-16-юнита (41 без
   перевода строки), на странице ~4 тыс. кластеров (фактически ~54 ряда ×
   ~77 колонок), то есть ~99 % попаданий; при шейпинге ~60–80 % bitmap-страницы
   кэш должен дать ~3–4×. В PDF-контексте draw-ветка ~53 %, и ожидаемый
   выигрыш там ближе к ~1,8×, а критерий его не измеряет.
   **Правка:** критерий — отношение cache-on/cache-off в одной сессии на
   `sample_lang` и `PrintPageProse` (≥2×), плюс свободный абсолютный потолок;
   измерять и production-PDF (`testFullPDFBaseline`/`NSPrintOperation`), иначе
   «2×» относится только к bitmap-тесту, но не к тому, что видит пользователь.

3. **Strict-бюджет 60 мс не дискриминирует кэш.** `plan:55-57` предлагает
   ориентир 60 мс. `MacPerf.check` (`tests/mac_perf.swift:28-38`) печатает
   всегда, а падает только при `BRED4_STRICT_TIMING=1`; текущие 13,6–18 мс
   Debug, после кэша ожидается <8 мс, поэтому регрессия до 50 мс (в 3–4 раза
   хуже) пройдёт гейт. `--repeat until-pass:3` вдобавок маскирует флейк.
   **Правка:** strict-бюджет ~10–12 мс после калибровки или (лучше) проверка
   `cached ≤ 0,75 × uncached` в одном прогоне; 60 мс оставить только как
   катастрофический потолок и явно назвать его таковым.

4. **Нет pixel-parity cache-on/cache-off; утверждение «пиксели неизменны»
   ничем не проверено.** `plan:49-50,72-74`. Существующие тесты
   (`tests/test_print_mac.swift:95-127`) проверяют только наличие/цвет ink
   (`inkA.count > 4`, зелёный слот комментария и т.п.), а не точные байты; они
   пройдут и при мёртвом кэше, и при перепутанных позициях/шрифтах fallback.
   **Правка:** дать `PrintPainter.drawPage` внутренний параметр
   `cache: UnitShapeCache?` (значение по умолчанию — новый кэш; `nil` —
   выключено) или overload; отрисовать одну и ту же страницу в два одинаковых
   `CGContext` (nil и cache) и сравнить `ctx.data` побайтно; фикстура — ASCII +
   кириллица + CJK + combining/GB11 + control, тот же глиф в двух стилях
   (syntax colors on/off). Это же проверит, что позиции/`boxW` не попали в кэш.

5. **`ShapeCacheHitsAndCap` проверяет класс кэша, но не проводку; тест пройдёт,
   если `drawClusters`/`PrintPainter` вообще не смотрят в кэш.** `plan:52-54`.
   Кроме того, «счётчик попаданий 1» не имеет API: в плане есть только `count`
   (число записей), а не `hits`. **Правка:** (а) в unit-тесте считать вызовы
   `make`, а не хиты, и задавать `capacity` (например, 2); (б) добавить
   интеграционный тест: вызвать `CoreTextGrid.drawClusters` с кэшем на
   синтетическом ряду с повторяющимися кластерами и проверить `count ==
   числу уникальных` (без проводки — 0); или отрисовать страницу через
   `drawPage` с инжектированным кэшем и проверить `count > 0`; (в) добавить
   вызов в `TestPrintMac.main()` (`tests/test_print_mac.swift:13-40`). Иначе
   60-мс перф-гейт dead code не поймает.

6. **`PrintPageProse` нереализуем с сегодняшним `DocFixture`: он принимает
   только путь.** `tests/test_perf_mac.swift:52-87` читает файл через
   `FileManager.contents(atPath:)`. **Правка:** добавить
   `DocFixture(text:)`/`init(data:)` (тот же `malloc` + `brd_file_from_mem` +
   `flo_pool_create(64, posix_vmem_ops())` + `brd_doc_from_file`), генерировать
   2000 **разных** строк прозы в памяти (не 2000 одинаковых — иначе кейс
   нерепрезентативен), добавить `testPrintPageProse()` в `main()`
   (`tests/test_perf_mac.swift:13-26`) и мерить `PrintPainter.drawPage` на той
   же A4-геометрии. CMake менять не нужно: `BRED4_MAC_TEST_SOURCES` уже
   компилирует `PrintPainter.swift`/`CoreTextGrid.swift`
   (`CMakeLists.txt:503-539`).

7. **Release-замер одновременно обязателен и «только по указанию».** `plan:40-41`
   требует Debug и Release, `plan:58-60,87` говорит «Release … по указанию
   автора», а AGENTS запрещает Release без явного указания. **Правка:** сделать
   обязательным Debug A/B; Release-замер вынести в «после явного указания» и не
   включать в критерий завершения; если указание будет — записать оба числа в memo.

8. **Ключ `(ObjectIdentifier(font), [UniChar])` — кортеж, а кортежи в Swift не
   conform to `Hashable`; как ключ `Dictionary` он не компилируется.**
   `plan:26`. Проверено `swiftc`: `type '(ObjectIdentifier, [UInt16])' does not
   conform to protocol 'Hashable'`. **Правка:** явно объявить
   `struct ShapeKey: Hashable { let font: ObjectIdentifier; let u16: [UniChar] }`
   (или `UInt64` id шрифта + u16) и использовать его; в плане записать
   структуру, а не кортеж.

9. **«Кэш сохраняет `[UniChar]` без второй копии» верно только для владеющего
   массива; `ArraySlice`/указатель на переиспользуемый `out16` — это порча
   ключа.** `plan:26`; `PrintPainter.swift:43-63` переиспользует `out16` на
   каждой строке, `CoreTextGrid.swift:40,50` сейчас материализует
   `Array(u16[...])`. Слайс удержал бы буфер строки, которую следующая строка
   перезапишет: хэш/равенство сохранённого ключа поедут; `String`-ключ схлопнул
   бы unpaired surrogates. **Правка:** ключ — только собственный `[UniChar]`,
   полученный существующим `Array(...)`; запретить `ArraySlice`,
   `UnsafeBufferPointer` и `String`; `nil`/zero-glyph не вставлять; пустой
   `u16` проверять до кэша; явно записать, что вставка делает retain буфера
   (COW), а lookup-массив всё равно аллоцируется вызывающим, как и сегодня.

10. **Нет способа выключить кэш для parity/A-B без production-флага, а
    `drawPage` по плану всегда создаёт кэш.** `plan:27-28,49-57`. **Правка:**
    внутренний overload `drawPage(ctx:context:cache:)` (двухаргументная версия
    зовёт его со свежим кэшем) либо `cache: UnitShapeCache? = UnitShapeCache()`;
    production-вызовы не меняются, тесты передают `nil` для cache-off. Это
    закрывает и #2, и #4.

## Minor

11. **Access control и CMake: типы должны остаться `internal`, а не `private`.**
    `CMakeLists.txt:503-559` компилирует `CoreTextGrid.swift`/`PrintPainter.swift`
    в каждый mac-тест; тест видит `internal` в том же модуле, `private` — нет.
    `UnitShape`, `UnitShapeCache`, `shape(for:font:make:)`, `capacity`, `count`
    должны быть `internal`. Если реализация вынесет типы в новый Swift-файл,
    его надо добавить и в `bred4_mac` (`CMakeLists.txt:457/460`), и в
    `BRED4_MAC_TEST_SOURCES` (`:536/539`) — иначе тесты не соберутся (грабли
    прошлого аудита).

12. **«Производительность экранного RowPainter не трогается» не доказано:**
    общий `drawUnit` рефакторится и для `nil`-пути. `plan:75-77`;
    `RowPainter.swift:283` (`drawMarks` → `drawUnit`) и `:363`
    (`drawRow` → `drawClusters`). Семантика та же, но извлечение формы
    выполняется в новой функции; текущие бюджеты `render_hscroll` 10,45/100 и
    `render_vscroll` 22,4/100 слишком свободные, чтобы заметить регрессию.
    **Правка:** сохранить `nil`-путь тонкой обёрткой без лишних копий и
    перемерить экранные кейсы `test_perf_mac`, числа — в memo.

13. **Не разобран случай all-unique (CJK): кэш может стать медленнее.**
    `plan:65-69` говорит только о хэшировании. Для `sample_lang`/прозы
    попадания ~99 %, но CJK-страница почти вся уникальна; кэш платит lookup +
    вставки, упирается в cap 4096 (это ~одна максимальная страница:
    77×54 ≈ 4,1 тыс. юнитов) и после него деградирует. **Правка:** измерить
    CJK/смешанную страницу, записать «выигрыш только для алфавитного текста»
    или принять небольшой регресс/добавить эвристику; cap 4096 обосновать
    числом юнитов страницы, а не «примерно».

14. **Оценка страницы и «на порядки меньше» не посчитаны.** `plan:14-16`
    говорит «~60 рядов × ~80 кластеров»; для A4 12 pt Menlo фактически
    ~54×77 (~4,1 тыс.). `sample_lang.json` — 42 уникальных UTF-16-юнита
    (41 без `\n`), сгенерированная проза 2000 строк — 39 уникальных символов,
    то есть ~99 % попаданий, а не абстрактный «алфавит». **Правка:** внести
    эти числа в план/memo и в `PrintPageProse` генерировать разные строки;
    иначе 2×-аргумент держится на неизмеренной предпосылке.

15. **ASCII fast path выбран неверным запасным ходом и недоспецифицирован.**
    `plan:42-45`. После кэша попадания уже убирают шейпинг; путь
    `CTFontGetGlyphsForCharacters + CTFontDrawGlyphs` всё равно вызывает
    `CTFontDrawGlyphs` на каждый кластер и не трогает оставшуюся draw/positions
    стоимость (в PDF-профиле `CTFontDrawGlyphs` — ~53 % `drawClusters`). Если
    fast path заменяет кэш, он проигрывает на попаданиях; если обслуживает
    промахи — помогает только low-hit страницам. **Правка:** определить его как
    обработчик промахов либо вместо него рассмотреть батчинг
    `CTFontDrawGlyphs` по кластерам одного шрифта/цвета (пиксели те же, вызовов
    меньше); для любого варианта — pixel parity и явная обработка fallback
    (`CTFontGetGlyphsForCharacters == false`), combining и unpaired surrogates.

16. **Семантика `makeShape` при отказах/пустых кластерах не записана.**
    `CoreTextGrid.swift:66,71,92`; `plan:25,65-69`. **Правка:** пустой `u16` →
    `nil` до кэша; `CFAttributedStringCreate == nil` → `nil`; ноль runs/глифов →
    `nil`; `nil` не кэшировать; порядок runs и `CTRunGetAttributes`-
    `as! CTFont` сохранить; на попадании не пропускать
    `ctx.textMatrix = .identity`/`ctx.textPosition = .zero` (`:105-106`) и
    выставление fill color в `drawClusters` (`:25-28`).

17. **`ObjectIdentifier`-ключ безопасен только при page-local lifetime.**
    `plan:17-19,70-71,83-84`. Проверено: два `CTFontCreateWithName` с одним
    именем/размером дают разные объекты (`CFEqual == true`), поэтому
    кросс-страничный кэш по identity промахивался бы; если бы такой кэш
    пережил шрифт, возможен ложный хит на переиспользованном адресе.
    **Правка:** записать, что page-local lifetime заодно исключает address
    reuse и держит fallback-`CTFont` живыми; если когда-нибудь понадобится
    кросс-страничный кэш — ключ `(fontName, size, u16)`/`CFEqual`, не
    `ObjectIdentifier`.

18. **Профильный гейт практичен, но команда/контекст не заданы; тест короткий
    и шумный.** `plan:36-38`. `sample <pid> 2 1` на `test_perf_mac` дал ~113
    сэмплов на bitmap-печать; `xcrun xctrace` Time Profiler отработал, но дал
    899 сэмплов на 1,7 с и лишь 13 под `PrintPainter`. `test_print_mac` — это
    в основном PDF-путь, а критерий плана — bitmap `PrintPage`. **Правка:**
    записать точную команду (`sample <pid> 2 1`, фильтр
    `PrintPainter.drawPage`/`CoreTextGrid.drawUnit`, 3–5 прогонов) и профилировать
    отдельно bitmap `testPrintPage` и PDF `testFullPDFBaseline`; не делать
    вывод по одному прогону.

19. **Счётчик ctest не меняется — верно (78 = 73 core + 3 slow + 2 perf), но
    новый кейс удваивает runtime `test_perf_mac`.** `plan:61`;
    `CMakeLists.txt:563,571,575-577`. `ShapeCacheHitsAndCap` и
    `PrintPageProse` — внутренние кейсы, новых ctest нет; `PrintPageProse`
    исполняется и в `test_perf_mac` (`fast;core`), и в
    `test_perf_mac_strict` (`perf`). **Правка:** указать это явно; CMake для
    новых кейсов не нужен.

20. **«Старый painter 17,00 против 16,32–17,34» — внутри шума, а текущие
    прогоны быстрее.** `plan:5-6`; `memo/log-macos.md:19,23`. **Правка:** не
    использовать кросс-сессионные числа как базу для 8 мс; в memo писать
    same-session cache-off/cache-on и условия (Debug/Release, загрузка).

## Без находок

- **Путь подтверждён.** `drawClusters` на каждый кластер (и на каждый компонент
  GB11) вызывает `drawUnit`: CFString → attributed string → `CTLineCreate` →
  `CTLineGetGlyphRuns` → `CTRunGetGlyphs/Advances` → `CTFontDrawGlyphs`
  (`CoreTextGrid.swift:11-114`); `PrintPainter` копит кластеры строки и зовёт его
  из `drawPage` (`PrintPainter.swift:100-109`).
- **`UnitShape` — точный memo.** Глифы, advances и runs `(CTFont, start, count)`
  — ровно выход шейпингового цикла (`:74-90`); позиции считаются после и зависят
  от `x/boxW/baseline` (`:94-102`), поэтому их кэшировать нельзя — план этого и
  не делает. Advances — часть формы, не позиция. `CTFont` в runs — это font
  конкретного run'а (fallback), его сильное удержание в page-local кэше
  безопасно.
- **Ключ (identity шрифта, UTF-16) достаточен** для текущего шейпинга: attributed
  string содержит только `kCTFontAttributeName`, направление/fallback берутся из
  текста и font cascade, контекст рисования на форму не влияет; `ObjectIdentifier(CTFont)`
  компилируется, `Array<UniChar>` — `Hashable`. Ключ по `GridMetrics` не нужен:
  форма зависит только от шрифта и текста.
- **Page-local lifetime — правильный.** `PrintPainter.drawPage` создаёт
  `GridMetrics`/`CTFont` на страницу (`PrintPainter.swift:39-41`,
  `GridMetrics.swift:22-33`), поэтому ключ по identity между страницами не
  хитил бы; `PrintJob`/`PrintView` — main-thread only
  (`PrintJob.swift:61,135`, `PrintView.swift:30`), синхронизация не нужна.
  Кросс-страничный кэш обоснованно вне E24-1 (и по памяти, и по ключу).
- **Все вызовы компилируются.** `RowPainter.drawRow` (`RowPainter.swift:363`) и
  `drawMarks` (`:283`) остаются с `nil`; `PrintPainter` (`:100`) получает кэш
  страницы; добавление параметра в конец с дефолтом не ломает существующие
  labeled-вызовы; экранная семантика не меняется.
- **Swift-семантика ключа/значения.** `Array<UniChar>` — value type с COW:
  вставка делает retain буфера, второй копии нет; lookup-массив аллоцируется
  вызывающим и так. Кортеж как ключ не годится (см. Major 8), структура —
  годится. `CTFont` — CF-класс, ARC-удержание корректно; циклов нет.
- **ctest.** В `build` 78 тестов: 73 core, 3 slow, 2 perf; `test_print_mac` и
  `test_perf_mac` — по одному ctest (`CMakeLists.txt:563,571`), внутренние
  кейсы счётчик не меняют; strict-вариант — `test_perf_mac_strict`
  (`:575-577`).
- **`MacPerf`.** `check` печатает baseline всегда и падает только при
  `BRED4_STRICT_TIMING=1` (`tests/mac_perf.swift:28-38`); `test_perf_mac` —
  non-strict, strict — отдельный ctest; `--repeat until-pass:3` — текущая
  политика. Это соответствует плану; замечание только к бюджету (Major 3).
- **Сборка/гейт.** `./build.sh Debug` + `ctest --test-dir build -LE perf` —
  правильный mac-гейт; strict-perf `ctest -L perf` существует; Release-дерево
  `build/Release` собрано и запускается, но Release-замер должен следовать
  правилу явного указания (Major 7).
