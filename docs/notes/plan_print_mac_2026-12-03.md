# План: mac-слайс печати (M8.5 mac) — NSPrintOperation + CoreText painter

Дата: 2026-12-03 (ред. 3, после M0-пробы `print_probe_mac_2026-12-03.md`
и аудита `audit_plan_print_mac_2026-12-03_2.md`).
Контекст: PLAN M8.5 (win-слайс закрыт 02–03.12), ARCHITECTURE §13,
`docs/notes/plan_print_probes_2026-12-01.md` §4/§12 (mac — Swift/AppKit,
`.mm` не вводить, `CTFramesetter` не используется), `handoff_print_2026-12-01.md`
§2/§3, `docs/notes/printing-macos-tty.md`, факты `memo/facts-macos.md`,
код mac-линии (`src/platform/mac/**`). Реализация — на mac-машине; M1
(перенос spans в core) — на Windows.

## 1. Цель и границы

Печать документа из GUI через системный `NSPrintOperation` + `NSPrintPanel`,
пагинация из общего core (`brd_print`), painter на CoreText поверх экранного
row/glyph-движка, опции как на Windows: B&W (default on), Page numbers
(default on, footer `N / M`), системные бумага/ориентация/диапазон,
«Save as PDF».

**Панель печати показывает встроенный preview** (`NSPrintPanelShowsPreview`,
`1 << 17`; современные macOS вызывают `knowsPageRange`/`rectForPage`/`draw`
при открытой панели и повторно при смене бумаги/ориентации/масштаба).
Собственного окна preview нет, но планировать надо вызовы **до и во время**
панели, в любом порядке и многократно; layout пересоздаётся по геометрии
(§3.5).

В срезе нет:

- печати выделения (`options.remove(.showsPrintSelection)`), номеров строк,
  header'а, пользовательских полей;
- ~~`Page Setup…`~~ — **добавляется**: проба CUA на Dummy_PDF_Printer
  показала, что paper/orientation/scale в print panel отсутствуют, а
  `NSPageLayout` их даёт; без Page Setup паритет с win недостижим (§3.7);
- CLI-печати (`--print` — win-only, T16);
- tty-линии (CUPS — backlog);
- фонового потока: печать идёт на главном потоке
  (`canSpawnSeparateThread = false`); win-marshal/watchdog/teardown-двери
  не нужны (§3.6).

## 2. Что уже есть и переиспользуется

- **Core** `src/core/brd_print.{h,c}`: `BrdPrintLayout` — клон документа в
  приватном `FloPool` (по `VMemOps`), полная wrap-раскладка, лексер
  навешивается внутри `create` (`brd_lex_attach_ex`, best-effort),
  `content_version` фиксируется, `page_count = ceil(rows/rpp)`,
  `brd_print_row_at` (страница 1-based, хвост последней страницы не
  клампится), `brd_print_layout_line_bytes/doc/geom`,
  `brd_print_resolve_range`, хуки `progress`/`cancelled`.
- **Glyph builder** `win_edit_glyphs_build` (`bred4_glyphs`): уже линкуется
  в mac-app/тесты; экранный `RowSource.fetch` им пользуется. Print строит
  кластеры тем же вызовом (`cell_col = row.start_cell`, `show_invis =
  false`), без grid-карты — как win-painter.
- **Экранный CoreText-путь** `render/RowPainter.swift` (`drawUnit`/`drawRow`,
  `syntaxColor`: стиль = kind+1, палитра с `style − 2`), `GridMetrics`
  (`ascent`/`descent` округляются вверх в единицах `scale`, `lineH` — их
  сумма; `cellW` снапится к 1/3 единицы).
- **Меню/настройки**: `AppController.buildMenu`/`validateMenuItem`,
  `SettingsStore` (INI `view`/`syntax`/`indent`), `font_pt`.
- **Сессия**: `MacSession.doc`, `posix_vmem_ops()` (`tests/posix_vmem.c`),
  `brd_doc_has_text`, dirty/disk-policy не затрагиваются.
- **Тесты**: `mac_harness.swift`, offscreen `CGContext`-паттерн
  `test_render_mac.swift`, `DocLoader`, `BRED4_MAC_TEST_SOURCES`.
- **Win-прецедент**: первый layout на живом doc, снапшот-версия, relayout
  из клона, LRU геометрий, `columns/rows` из метрик, footer-полоса
  резервируется всегда, light-палитра, пустой документ — печать
  недоступна.

## 3. Ключевые решения

### 3.1 Core lift: spans в core (M1, Windows)

`BrdPrintSpanStyle`, `BrdPrintSpansResult`, `win_print_page_spans` живут в
win-слое, хотя код — чистый C на core API. Перенос:

```
src/core/brd_print_spans.{h,c}
  BrdPrintSpanStyle, BrdPrintSpansResult, brd_print_page_spans()
```

- `win_d2d_print.h` включает core-заголовок, дубли struct/enum удаляются;
  `win_d2d_print.cpp`, `win_print.cpp`, `test_print_win32` — на
  `brd_print_page_spans`; `win_print_spans.{h,c}` удаляются.
- Span-кейсы переезжают/добавляются в `tests/test_brd_print.c` (core C,
  без платформы) → покрытие Asan-дерева, где Swift-таргетов нет.
- Контракт (`OK`/`NO_LEXER`/`ERROR`, `n == 0` — норма, scoping `line`) не
  меняется.
- **Хвостовая пустая строка**: core не тримит (`rows` из wrap,
  `page_count = ceil`), а `brd_doc_has_text` для документа из одних EOL
  даёт true (`line_count > 1`) — возможен `page_count == 0` после
  успешного `create`. Решение по триму пустых хвостовых страниц —
  §3.9/§9; M1 делает только перенос, если автор не подтвердит трим.

### 3.2 Painter: один глифовый источник (imageable-локальные координаты)

Из `RowPainter` выделяется `render/CoreTextGrid.swift`:

```swift
enum CoreTextGrid {
    static func drawClusters(ctx: CGContext, metrics: GridMetrics,
                             u16: [UniChar],
                             clusters: [RowDisplayData.Cluster],
                             styles: [UInt8],
                             originX: CGFloat, baselineY: CGFloat,
                             cellBase: UInt32,        // row base: wrap start
                             compCellOffset: UInt32,  // GB11 only
                             hScroll: UInt32,
                             clipEndCell: UInt32,
                             colorForStyle: (Int) -> CGColor)
}
```

- `cellBase` — обязательный row-rebase: экран передаёт `row.cellBase`,
  печать — `row.start_cell`. Внутренняя `var cellBase` GB11-ветки
  переименовывается в `compCellOffset`; оптимизация `lastStyle`
  (setFillColor только на смену стиля) сохраняется.
- Перед каждой `CTFontDrawGlyphs` сбрасывать `textMatrix` и
  `textPosition` (`ctx.textMatrix = .identity`, `ctx.textPosition = .zero`):
  проба показала, что после `CTLineDraw`/предыдущего run глифы уезжают,
  если текстовое состояние контекста не сброшено.
- `RowPainter.drawRow/drawUnit` делегируют; экранная картинка не меняется —
  регресс `test_render_mac` без правок.
- Цвет стиля — **только** через `RowPainter.syntaxColor(style:theme:)`
  (индекс `style − 2`, граница по `count`), не прямой индексацией.

`PrintPainter.swift`:

- вход — `PrintPageContext`: layout, page/total, `BrdPrintStyle`, метрики,
  геометрия (imageable-локальная), палитра;
- белый лист → `brd_print_row_at` → `brd_print_layout_line_bytes` →
  `win_edit_glyphs_build` (slice `start_byte..end_byte`, `cell_col =
  row.start_cell`) → `brd_print_page_spans` (style = kind+1) →
  `CoreTextGrid.drawClusters` с `hScroll = 0`, `originX = 0`,
  `cellBase = row.start_cell`, `clipEndCell = row.end_cell`;
- спаны line-relative: стиль кластера ищется по **абсолютному** смещению
  `row.start_byte + cluster.byteOff` (как win `apply_span_styles`); без
  этого цвет сдвигается на начало ряда;
- mono: **не вызывать** `brd_print_page_spans` вообще (как win с
  `colors.syntax = NULL`);
- footer при `page_numbers`: `"\(page) / \(total)"`, right-aligned по
  `imgW`, baseline = `footerGap + descent` в imageable-локальных
  координатах (win-паритет: зазор 6 pt под текстом, §3.3);
- никаких gutter/caret/selection/find/brackets/diagnostics/invisibles;
- координаты — y-up, origin — левый нижний угол **imageable**; строка:
  `rowBottom = imgH − (i+1)·lineH`, `baseline = rowBottom + descent`
  (совпадает с экраном; `EditView.draw` даёт painter'у y-up через flip).

### 3.3 Геометрия, единицы и числовая безопасность

`GridMetrics.make` округляет ascent/descent вверх в единицах `scale`,
поэтому при `scale = 1` lineH завышается (до ~10–12 % на 10–12 pt) и
печать будет заметно реже экрана. Решение: **метрики на масштабе
`s = 4`** (единица = 1/4 pt), imageable-размер тоже в этих единицах,
`ctx.scaleBy(1/s)` перед рисованием; точность сетки ≈ 1/12 pt, строка —
в пределах ~0.25 pt от естественной. Шрифт векторный, на PDF/принтер
это не влияет.

`PrintGeometry.swift` (чистый, тестируемый):

```swift
struct PrintPageGeometry {
    let imgW, imgH: CGFloat          // imageable size, units (s = 4)
    let cellW, lineH, ascent, descent: CGFloat  // units (s = 4)
    var columns: UInt32 { cells(imgW / cellW) }
    var rowsPerPage: UInt32 {
        cells((imgH - lineH - footerGap) / lineH)
    }
}
```

- **Геометрия imageable-локальная.** Origin — левый нижний угол
  imageable, `(0,0)`; `paperSize` не входит в пагинацию и остаётся только
  для лога/fallback. Проба: AppKit кладёт rect view в imageable по
  верхнему левому углу и клипует по нему; использование paper-полосы и
  `img.minX/minY` в координатах даёт двойное смещение и обрезку
  (18 pt по X, 59 pt по Y на A4 этой машины).
- `imageablePageBounds` из `NSPrintInfo` **пересекать с бумагой**
  (`(0,0,paperW,paperH)`): SDK разрешает imageable выходить за лист
  (borderless). После пересечения сторона `< 1 pt`/не finite — fallback
  на полный лист + WARN; иначе layout не строится.
- `footerGap = 6 * s` (win резервирует 8 DIP = 6 pt — физический паритет;
  в юнитах 24). Footer baseline = `footerGap + descent`, right edge =
  `imgW`.
- **Никаких `UInt32(floor(x))` без проверки**: `isFinite`, `<= 0`,
  верхний кламп (`1...1_000_000`), только потом каст (Swift трапает на
  NaN/inf/negative). `cellW <= 0`/не finite → layout не строится,
  alert (а не деление на 0).
- **y-up**: поля — `imgW/imgH`, формулы от нижнего края imageable
  (в win координаты y-вниз, знак не копировать).
- `columns/rows_per_page` (min 1) + `doc.tab_size` → `BrdPrintGeom`.
- Margins/centering: `printInfo.isHorizontallyCentered = false`,
  `isVerticallyCentered = false`, margins = 0, pagination `.clip` обе оси;
  `rectForPage` отдаёт ровно imageable-полосу, AppKit не сдвигает и не
  центрирует.
- **`NSPrintInfo` операции — единственный источник геометрии.** Операция
  создаётся первой (фабрика копирует info); первый layout и все relayout'ы
  строятся из `operation.printInfo`, view читает его же. Копия
  `NSPrintInfo.shared` — только вход фабрики; `NSPrintInfo.shared` не
  мутируется, обратная запись paper/orientation/printer не делается
  (win job settings тоже не персистит).
- Системные бумага/ориентация по умолчанию (mac-конвенция); A4
  принудительно не ставится. Page Setup меняет общий `NSPrintInfo` до
  создания операции.
- `scalingFactor`: Page Setup Scale применяется AppKit к CTM (`0.6667`
  при 150 %), пагинация по нашему layout не меняется — контент может
  обрезаться; задокументировано, `.showsScaling` остаётся. Print panel
  `Scale to Fit Paper Size`/`Destination Paper Size` — постобработка
  вывода (B5 PDF 499×709), page count/layout не меняет; с Page Setup
  Scale не смешивать.

### 3.4 Frontend: PrintView, stripe-модель, async sheet

`PrintView: NSView`:

- frame — `imgW × (imgH · N)` в пунктах (высота — после построения
  layout); не flipped (y-up), страница 1 — нижняя полоса; painter/тест
  работают с page-local imageable y-up;
- `knowsPageRange` → `1...N` (1-based; `length = 0` не отдавать — при
  `page_count == 0` контроллер вообще не создаёт операцию);
- `rectForPage(n)` → `n`-я полоса `(0, (n−1)·imgH, imgW, imgH)`;
  страница в `draw` вычисляется из `dirtyRect` (не из
  `NSPrintOperation.currentPage` — stripe-модель детерминирована в
  preview и N-up; `currentPage` документирован, но не нужен);
- `draw(_:)` → `ctx.scaleBy(1/s)` + `translate` к полосе →
  `PrintPainter.drawPage(page:)`; страницы вне `1...N` игнорируются.

`PrintController`:

- операция создаётся **первой**: `NSPrintOperation(view:printInfo:)` на
  копии `NSPrintInfo.shared`; дальше единственный источник —
  `operation.printInfo` (фабрика копирует info; проба: `op.printInfo ===
  info` — false). Первый layout и все relayout'ы — из него; view получает
  объект операции (или `NSPrintOperation.current?.printInfo`);
- `BrdPrintLayout*` + LRU(3) геометрий — в RAII-классе `PrintJob`;
  освобождение в `printOperationDidRun:success:contextInfo:` **и** в
  `deinit` (alert-пути/ранние выходы не текут); `PrintJob` хранит
  `snapshotVersion` с живого doc;
- `runOperationModalForWindow:delegate:didRunSelector:contextInfo:`
  (Swift `runModal(for:delegate:didRun:contextInfo:)`) — **асинхронный
  sheet**: после вызова layout НЕ освобождать; callback — единственная
  точка teardown; `printOperationDidRun` — единственный teardown;
- `canSpawnSeparateThread = false` (утверждение «main thread» держится
  на нём), `showsPrintPanel = true`, `showsProgressPanel = true`,
  `jobTitle = session.displayName` (Untitled для безымянного);
- `printPanel.options.remove(.showsPrintSelection)` — **проба CUA:
  опция не скрыла радио Selection** (оно кликабельно; на 1-страничном
  документе выбор Selection напечатал полную страницу); принять как
  ограничение панели (не рассчитывать на скрытие), решение о поддержке
  `.selectionOnly` — §9;
- диапазон: панель пишет `firstPage`/`lastPage` в
  `printInfo.dictionary()`; `NSPrintOperation.pageRange` readonly и
  остаётся полным диапазоном (проба: `{1,2}` при выбранной странице 2);
  AppKit зовёт `draw` только для выбранных страниц; footer — абсолютный
  `page`, `total` — полный `page_count`; пустое пересечение — ничего не
  печатается, без крэша (кламп — `brd_print_resolve_range`/M0);
- **Page Setup** (`NSPageLayout`) на общем `NSPrintInfo` до создания
  операции; margins 0/centering false/pagination clip сохраняются
  (проба); Paper Size/Orientation/Scaling — единственное место source
  paper/orientation/scale;
- `page_count == 0` after create (документ из одних EOL) — alert
  «Nothing to print.», операция не создаётся;
- повторный `Print…` при открытой панели — игнор (флаг active);
- жизненный цикл: `PrintController.abort()` вызывается из
  `install`/`closeSession` (win-хук `win_print_session_abort`); painter
  читает только layout-клон и не трогает `MacSession.doc`, `displayName`
  захватывается строкой — UAF при ⌘Q/Close/Reload исключён.

### 3.5 Снимок и кэш геометрий (схема win)

- **Операция создаётся до первого layout.** Первый layout строится на
  живом doc с геометрией из `operation.printInfo` (системная бумага);
  `content_version` фиксируется как версия снапшота в `PrintJob`;
  `page_count` сразу даёт проверку «Nothing to print».
- **Все relayout'ы (смена бумаги/ориентации в preview)** — из клона
  `brd_print_layout_doc(snapshot)`, а не из живого doc: preview и
  итоговая печать всегда об одном тексте. Геометрия каждого relayout'а —
  из того же `operation.printInfo`.
- **Версия:** `PrintJob.snapshotVersion` снимается с живого doc при
  первом layout и сравнивается только с живым `doc->content_version`
  (политика «документ изменился»). Версию layout-клона против живого doc
  не проверять и layout на mismatch не уничтожать: core-фикс
  `brd_print_layout_create` наследует версию источника при relayout из
  клона (`RelayoutKeepsSourceVersion`); расхождение с живым doc — INFO и
  печать снапшота (правка невозможна при модальной панели).
- Ключ LRU — квант 0.01 pt по `(imgW, imgH, orientation)`;
  `scalingFactor` в ключ не входит (пагинацию не меняет). LRU(3)
  (текущая + предыдущая + запасная), как win: переключение A4 ↔ Letter
  в preview не перестраивает всё каждый раз; каждая запись владеет своим
  пулом (память ×3 — как win; замер M0: 101 страница — layout ~36 мс).
- Lexer: `create` сам навешивает его на клон (best-effort); тест
  проверяет, что на живом doc mac-сессии lexer есть (`brd_lex_lang`),
  цвет не пропадает после relayout из клона, и логируется «без lexer».
- **Дальняя страница (Q6) — решено: прогрев.** `brd_print_page_spans`
  перед сбором замеряет последнюю строку страницы и, если lex-state клона
  ещё не дошёл, гонит `brd_lex_scan_to` чанками до неё (снапшот
  неизменен, прогрев сохраняется между страницами и draw). Стоимость —
  O(префикса) один раз на снапшот; замерить первый прыжок на дальнюю
  страницу (логировать ms в painter). Тест: страница с продолжением
  блочного комментария запрашивается **первой**; после прогрева цвет
  корректен. Win получает то же поведение через core.

### 3.6 Потоки, прогресс, отмена

- Всё на главном потоке, печать модальна; win-threading не нужен.
- Layout на большом документе может занять время; `BrdPrintHooks.progress`
  пишет в лог каждые 200k строк (как win) и фиксирует порог 300 мс.
  Пользовательская индикация на заблокированном main thread не
  отрисуется — UI-progress вне среза (кандидат: фоновая сборка из
  snapshot-блоба позже).
- `cancelled` не используется (`NULL`, как win); формулировку «отмена
  measure» из §3.7 убрать — отмены нет.
- ⌘Q/Close/Reload/внешнее изменение файла при открытой панели/во время
  job — M0 и чек-лист §7; layout живёт до callback, doc не читается
  painter'ом.

### 3.7 UI и настройки

- File-меню: после `Save As…` — separator, `Page Setup…` и `Print…`
  (⌘P), затем существующие пункты. `validateMenuItem`: enabled ⇔ `doc !=
  nil && brd_doc_has_text(doc)`; binary этим предикатом не исключается и
  печатается как текст (win-паритет, escape'ы), отдельного гейта нет.
- **Page Setup**: `NSPageLayout.runModal(with:)` на общем `NSPrintInfo`
  (margins 0/centering false/pagination clip сохраняются — проверено),
  Paper Size/Orientation/Scaling; затем Print использует тот же объект.
  `scalingFactor` AppKit применяет к CTM (`1/1.5` при 150 %), пагинация
  по нашему layout не меняется — контент может обрезаться, это осознанное
  ограничение/проверка M0.
- **Print panel Paper Handling**: `Scale to Fit Paper Size` +
  `Destination Paper Size` — это масштабирование **вывода** под
  destination (B5 PDF 499×709), а не source paper; page count/layout не
  меняются. Не смешивать с Page Setup: source paper/orientation/scale —
  только там.
- **B&W**: system `Print in Color` — драйверная ColorMode, preview/PDF
  она не перекрашивает; наш чекбокс — контентный (syntax off, pure
  black), не дубль. Метка — `Black & white text` (checked = моно, win
  parity, default on); в пробе accessory назывался «Print syntax
  colors» (checked = цвет) — эта инверсия отклонена, чтобы не путать с
  системным Color.
- Accessory: `NSViewController & NSPrintPanelAccessorizing` через
  `printPanel.addAccessoryController(_:)` (не deprecated
  `accessoryView`): два чекбокса, `localizedSummaryItems()` (обязателен),
  `keyPathsForValuesAffectingPreview` → `["monochrome","pageNumbers"]`
  для live-preview; изменение сразу обновляет стиль (пагинация не
  зависит) и персистится.
- `SettingsStore`: `printMonochrome = true`, `printPageNumbers = true`,
  секция `[print]` (`print_monochrome`, `print_page_numbers` — имена как
  win) + roundtrip-тест.
- Печать document-level: split не влияет; шрифт — общий `fontPt`
  (зависимость от зума осознанна, как win; §9.4).

### 3.8 Ошибки и логи

- `MacLog.event("print: ...")`: старт (page count, geometry, layout ms,
  lexer yes/no), relayout (ключ), завершение (ok/cancel), расхождение
  версий.
- Ошибка layout (OOM/невалидная геометрия) → `NSAlert` + ERROR-лог;
  операция не создаётся.
- Отмена панели / «Save as PDF» — штатные пути, не ERROR.
- `page_count == 0` — alert «Nothing to print.» (win-паритет), без
  операции.

### 3.9 Пустые хвостовые страницы (решение автора)

Факт кода: `page_count = ceil(rows/rpp)`, спец-случая для финального EOL
нет; `"a\n"` — 2 ряда. Документ ровно из `k·rpp` строк + финальный EOL
даёт лишнюю страницу из пустых строк и footer'а. Win ведёт себя так же
(принято в M8.5). Варианты:

**Решение автора 03.12 — тримить.** В core `brd_print_page_count`
вычитает хвостовые страницы, все ряды которых — пустые строки
(`line_len == 0`); частичная страница с контентом остаётся. Контракт
обновлён, тесты `TrailingEmpty*` в `test_brd_print`; win/mac получают
поведение автоматически.

## 4. Файлы

| Файл | Действие |
|---|---|
| `src/core/brd_print_spans.{h,c}` | новый: перенос из win (§3.1) |
| `src/platform/win32/win_print_spans.{h,c}` | удалить; call sites → core |
| `src/platform/win32/d2d_com/win_d2d_print.h` | include core-спанов, убрать дубли |
| `src/platform/win32/d2d_com/win_d2d_print.cpp` | `brd_print_page_spans` |
| `src/platform/win32/win_print.cpp`, `tests/test_print_win32.c` | обновить вызовы/кейсы |
| `tests/test_brd_print.c` | span-кейсы (core, под Asan) |
| `src/platform/mac/render/CoreTextGrid.swift` | новый: выделить из `RowPainter` |
| `src/platform/mac/render/RowPainter.swift` | делегировать в `CoreTextGrid` |
| `src/platform/mac/print/PrintGeometry.swift` | новый: единицы s=4, safe-конверсия |
| `src/platform/mac/print/PrintPainter.swift` | новый: страница/строки/footer |
| `src/platform/mac/print/PrintView.swift` | новый: stripe-модель printing |
| `src/platform/mac/print/PrintAccessoryController.swift` | новый: `NSPrintPanelAccessorizing` |
| `src/platform/mac/print/PrintController.swift` | новый: sheet, RAII `PrintJob`, LRU |
| `src/platform/mac/app/AppController.swift` | пункт меню, action, validate |
| `src/platform/mac/app/SettingsStore.swift` | `[print]` ключи |
| `src/platform/mac/bridging/bred4core.h` | `brd_print.h`, `brd_print_spans.h` |
| `src/platform/mac/mac_vmem.{h,c}` | новый: production VMemOps (из `tests/posix_vmem.c`) |
| `tests/test_print_mac.swift` | новый набор, включая e2e PDF |
| `CMakeLists.txt` | core-исходник, mac app/test sources, новый тест |
| `docs/PLAN.md`, `docs/ARCHITECTURE.md` §13 | ссылка/статус |

Долг F6 закрыт 03.12: `win_edit_glyphs.{h,c}` перенесён в
`src/core/brd_glyphs.{h,c}` (`brd_glyphs_build`), общий для win-рендера,
win-печати и mac; win-гейт — на Windows после мержа
(`plan_glyphs_core_2026-12-03.md`).

## 5. Этапы и гейты

### M0 — проба (mac, `~/bred4-probes/print-mac`, вне git) — СДЕЛАНО 03.12

План — `plan_print_probe_mac_2026-12-03.md`, результаты —
`print_probe_mac_2026-12-03.md`, handoff —
`handoff_print_probe_mac_2026-12-03.md`. Вердикт: **M0 закрыт, GO на
M2/M3 с правками**; геометрия imageable, `NSPrintInfo` операции,
preview/Page Setup/диапазоны/N-up/PDF подтверждены. Исходные вопросы
ниже — история пробы.

1. **Preview и порядок вызовов**: сколько раз и когда зовутся
   `knowsPageRange`/`rectForPage`/`draw` при открытой панели; смена
   бумаги/ориентации/масштаба; пересоздание layout и его стоимость
   (A4↔Letter на 100-страничном doc).
2. **Геометрия**: `paperSize`, `imageablePageBounds` (origin, поворот,
   scaling), margins/centering/`horizontalPagination`/`verticalPagination`,
   реальный CTM в `draw`; A4/Letter, portrait/landscape; вырожденный
   imageable; **Page Setup** (`NSPageLayout`) — paper/orientation/scale,
   сохранение margins/centering, применение scaling к CTM.
3. **Page range**: 1-based, `NSPrintFirstPage`/`NSPrintLastPage`,
   Pages 2–3, 4–99, 99 (за пределами), All; какие страницы попадают в
   `draw`; `pageRange`/`currentPage`.
4. **Жизненный цикл**: `canSpawnSeparateThread = false`; ⌘Q, Close,
   Reload, внешнее изменение файла при открытой панели и во время job;
   `printOperationDidRun` — единственный teardown.
5. **Accessory**: `addAccessoryController`, `localizedSummaryItems`,
   `keyPathsForValuesAffectingPreview` — реально ли обновляется preview.
6. **PDF**: `.save` + `NSPrintJobSavingURL` + PDFKit (страницы, текст,
   позиции, ToUnicode на CJK/комбинирующих/ZWJ/эмодзи); диапазоны.
7. **Производительность**: layout 100 страниц; `draw` первой/последней/
   случайной страницы, повторный draw; LRU(3) и память трёх пулов.
8. Пустой/однострочный doc, `"a\n"`, документ из одних EOL
   (`page_count == 0`), Cancel панели.

Выход: отчёт `docs/notes/print_probe_mac_2026-12-XX.md`, GO/NO-GO по
пунктам 1–3 (иначе fallback: панель отдельно → layout → операция без
панели).

M0 можно вести параллельно с M1 (разные машины).

### M1 — core lift (Windows) — СДЕЛАНО 03.12

Перенос spans + win call sites + core-тесты. Гейт: `build.bat Debug`,
`test_brd_print` (17/17), `test_print_win32` (15/15), `test.bat fast`
(58/58); отдельный коммит (win не ломается). Трим хвостовых страниц —
только после решения §9.1.

### M2 — painter + метрики (mac) + core warm-up — СДЕЛАНО 03.12

1. **Core (Q6):** `brd_print_page_spans` прогревает lex-state клона до
   последней строки страницы через `brd_lex_scan_to` (чанки; только если
   scan pending и не failed). Тест `test_brd_print`: дальняя страница с
   продолжением блочного комментария запрошена первой → спаны есть;
   повторный запрос — те же спаны.
2. **`CoreTextGrid`**: выделение из `RowPainter`, параметры `cellBase` +
   `compCellOffset`, сброс `textMatrix`/`textPosition` перед
   `CTFontDrawGlyphs`; `RowPainter` делегирует, экран без изменений.
3. **`PrintGeometry`**: imageable-локальные единицы s=4, safe-конверсия,
   пересечение imageable с бумагой, degenerate fallback.
4. **`PrintPainter`**: строки из layout, `win_edit_glyphs_build`, спаны по
   абсолютному `row.start_byte + byteOff`, footer 6 pt, pure black/B&W,
   `originX = 0`, `cellBase = row.start_cell`.
5. **`mac_vmem.{h,c}`** (production VMemOps из `tests/posix_vmem.c`);
   app-цель и bridging — на него, `posix_vmem` остаётся тестам.
6. **`test_print_mac` (painter-часть)**: геометрия/пагинация, пиксели
   footer/ink, mono/color, continuation-row print ≡ screen, дальняя
   страница, пустой doc.

Гейт 03.12: `./build.sh Debug`, `ctest -LE perf` 61/61,
`test_brd_print` 22/22, strict perf зелёный; `test_render_mac` без
правок. `CoreTextGrid`, `PrintGeometry`, `PrintPainter`, `mac_vmem`,
`test_print_mac` — в дереве.

### M3 — frontend и UI (mac) — СДЕЛАНО 03.12

Детальный план — `plan_print_mac_m3_2026-12-03.md`, аудит —
`audit_plan_print_mac_m3_2026-12-03.md` (правки §1–§9 применены).

`PrintJob` (base-клон + LRU(2), версия снапшота), `PrintView` (stripe,
frame `imgW × imgH·N`, draw по всем полосам dirtyRect),
`PrintController` (operation-first, `operation.printInfo`, async sheet,
teardown в didRun, `abort()`-хук), `Page Setup…` (`NSPageLayout` на
app-owned info), accessory B&W/Page numbers с KVO, меню/validate,
`SettingsStore [print]`, e2e PDF без `NSApplication` (диапазон 2–2,
PDFKit). Гейт: `./build.sh Debug`, `ctest -LE perf` 61/61, strict perf
зелёный. Живая приёмка панели/Page Setup — M6 (нужен запуск GUI).

### M4 — диапазоны и края (mac) — СДЕЛАНО 03.12

Детальный план — `plan_print_mac_m4_2026-12-03.md`, аудит —
`audit_plan_print_mac_m4_2026-12-03.md`. Пробой AppKit зафиксированы
диапазоны (2–99 клампится, 4–2 игнорируется, 99–99 → `run() == false`
+ модальный alert, 0–0 = all); e2e — 2–2 и 2–99; 99–99 исключён из
автотеста. Проверены landscape/portrait (LRU/base), relayout из
снапшота после правки, binary/control doc, destroy-идемпотентность,
большой doc (2000 строк, 38 страниц: layout 6.5 мс, last draw 8.3 мс),
`onRelayout` лог. `abort()` больше не ставит залипающий флаг;
`applicationShouldTerminate` зовёт abort до диалога. Гейт: Debug
`ctest -LE perf` зелёный, strict perf зелёный. Живые ⌘Q/Close/Reload
и реальный принтер — M6.

### M5 — гейты (mac) — СДЕЛАНО 03.12

`./build.sh Debug` + `ctest -LE perf` 61/61; strict perf зелёный;
`./build.sh DebugAsan` + `ctest -LE perf` 49/49 (Swift-таргетов в Asan
нет). Asan вскрыл `sprintf` под `-Werror` в `test_brd_print`
(`FarPageFirstSeesBlockComment`) — заменён `memcpy`. Release и
Release-тесты не запускались (только по указанию автора); `leaks
--atExit` — по желанию, не блокер.

### M6 — ручная приёмка и доки (mac) — GUI-приёмка 03.12

Приёмка на `assets/acceptance/print_wrap_pages.txt`
(`open -n build/bred4.app --args …`): File → Page Setup…/Print… на
месте; панель показывает preview 10 страниц; Page Setup A4 → Landscape
даёт preview/PDF 842×595; accessory Page numbers off убирает footer из
PDF; диапазон 2–2 из панели → PDF 1 лист, footer `2 / 10`; PDF из
панели проверен `pdfinfo`/`pdftotext`; выход из app чистый
(`flo exit: 0`). Не покрыто: реальный принтер/ColorSwitch/media (Q10),
тёмная тема, Split, ⌘Q/Close/Reload при открытой панели, Scaling 150 %
— за автором/на железе. Чек-лист §7 обновлён; `memo/log-macos.md`
записан.

## 6. Тесты `test_print_mac.swift`

Offscreen, без окон/активации, `MacTest.expect`; target `fast;core`,
TIMEOUT 120. Плюс **e2e-PDF** (единственный тест, трогающий AppKit-flow):
`showsPrintPanel = false`, `showsProgressPanel = false`,
`printInfo.jobDisposition = .save`,
`printInfo.dictionary()[NSPrintJobSavingURL] = url`, `run()`; читать
PDFKit (`PDFDocument`).

1. **Геометрия**: imageable-локальная модель (origin 0,0, не paper);
   A4/Letter/landscape → columns/rows; imageable больше бумаги пересекается;
   min-clamp; safe conversion на 0/NaN/inf; footer-полоса резервируется
   при `page_numbers = false` (page_count не меняется); вырожденный
   imageable → полный лист.
2. **Пагинация**: пустой doc = 0; одна строка = 1; `"a\n"` = 2 ряда;
   граница `k·rpp` + EOL (§3.9); wrap-строка на N рядов; мега-строка на
   много страниц.
3. **Painter, пиксели** (в рамках одной машины, smoothing зафиксирован;
   сравнение позиций/счётчиков, не побайтовое): ink в ожидаемых полосах
   (origin = верхний левый угол imageable), белый фон, footer on/off,
   right-aligned по `imgW`, baseline с зазором 6 pt; continuation-row
   печати совпадает с экранной строкой (позиции кластеров с точностью до
   `originX`).
4. **Mono/color**: JSON с lex; color — цвет **комментария** (первый слот
   палитры, `style − 2`); mono — только ink, spans не собираются; после
   relayout из клона цвет сохраняется; дальняя страница с продолжением
   блочного комментария, запрошенная первой, окрашена (Q6).
5. **Снапшот**: layout создан, doc мутирован → страница та же (baseline);
   версия mismatch логируется, печать снапшота.
6. **Смена геометрии**: A4↔Letter → разные page_count; LRU(3)
   переиспользует записи; ключ квантуется.
7. **View-контракт/e2e PDF**: `knowsPageRange` = `1...N`; `rectForPage` =
   полосы; PDF: число страниц, `pdftotext`/PDFKit-текст, footer `N / M`,
   позиции относительно margins; диапазоны через `NSPrintFirstPage`/
   `NSPrintLastPage`; A4/Letter/landscape.
8. **Стиль/настройки**: `[print]` roundtrip, default true/true; accessory
   summary items.
9. **Пустой doc**: `page_count == 0` → операция не создаётся; меню
   выключено; `knowsPageRange` не отдаёт `length = 0`.
10. **Регресс экрана**: `test_render_mac` без изменений; тест позиций
    кластеров print ≡ screen; N create/destroy без утечек.

Корпус: CJK/wide, табы, CRLF, невалидный UTF-8, ZWJ/комбинирующие,
блочный комментарий через границу страницы, узкая страница (columns
меньше ширины footer'а).

## 7. Ручная приёмка (mac)

- [x] `File → Print…` (⌘P) на тексте; пустой/Untitled — выключен (код
      validate; на приёмке текстовый файл).
- [x] Preview в панели: 10 страниц; Page Setup landscape обновляет
      preview; Page numbers off убирает footer (PDF проверен).
- [x] «Save as PDF»: векторный текст, footer `N / M`; `pdfinfo`/
      `pdftotext` видят текст и footer, PDFKit (headless) — кириллицу/
      CJK.
- [x] `File → Page Setup…`: A4 portrait/landscape; Print использует
      выбранное, page count/footer пересчитываются. Scaling 150 % не
      проверялся.
- [x] Диапазон 2–2 из панели → 1 лист, footer `2 / 10`; 2–99/4–2/99–99
      покрыты headless-пробой (§M4).
- [ ] 100+ страниц: layout не подвешивает UI надолго; Cancel панели
      возвращает редактор без изменений; повторный ⌘P работает
      (headless baseline: 2000 строк/38 страниц, layout 6.5 мс; app
      приёмка 10 страниц, повторный Print работает).
- [ ] ⌘Q, Close, Reload, внешнее изменение файла при открытой панели и
      во время job — без крэша/UAF.
- [ ] Тёмная тема: бумага белая, светлая палитра.
- [ ] Split View: печать одинакова из любой панели; Untitled → job title.
- [x] После печати `flo exit: 0` (приёмка 03.12: 0 live blocks/0 bytes).

## 8. Риски и ловушки

| Риск | Мера |
|---|---|
| Preview зовёт draw до OK | layout-кэш LRU(3) от клона; M0 трассирует вызовы |
| Paper-полоса вместо imageable | `rectForPage`/frame/columns/rows строго `imgW×imgH`; тест геометрии |
| Копия `NSPrintInfo` у view | один источник `operation.printInfo`; view получает операцию |
| Wrap-строка печати уезжает вправо | `cellBase = row.start_cell` в `CoreTextGrid`; тест print≡screen |
| Глифы после `CTLineDraw` уезжают | сброс `textMatrix`/`textPosition` перед `CTFontDrawGlyphs` |
| Дальняя страница без цвета | core-прогрев `brd_lex_scan_to` в `brd_print_page_spans`; тест far-page-first |
| Footer не на месте | imageable-локальный baseline `footerGap + descent`, right `imgW` |
| `runOperationModalForWindow` асинхронен | RAII `PrintJob`, teardown только в didRun/deinit |
| Margins/centering/scale сдвигают rect | margins=0, centering off, `.clip`; M0 CTM |
| y-up vs win y-down | `minY/maxY`, формулы выведены заново; тест геометрии |
| Swift numeric traps | isFinite/кламп до каста; degenerate fallback |
| Живой doc меняется при панели | клон-снапшот + version check (INFO) |
| Стиль-индекс | `RowPainter.syntaxColor` (style−2) |
| Preview не обновляется accessory | `NSPrintPanelAccessorizing` + KVO key paths |
| CoreText-дрейф | общий `CoreTextGrid`, тест позиций, `test_render_mac` |
| Asan не видит Swift | spans/пагинация в core C-тестах; e2e PDF + leaks |
| Перенос spans ломает win | отдельный коммит M1 + win fast-гейт |
| Память LRU(3) на больших doc | замер M0; при необходимости LRU(2) |
| PDF-текст из кластеров | PDFKit-извлечение на корпусе, не только pdftotext |
| Sandbox | приложение не sandboxed; при включении — `com.apple.security.print` |

## 9. Открытые вопросы (рекомендации)

1. **Трим хвостовых пустых страниц** — решено и сделано 03.12 (§3.9).
2. **Page Setup…** — **добавить** (`NSPageLayout`): в print panel
   paper/orientation/scale отсутствуют (проба Dummy_PDF_Printer),
   без Page Setup эти контролы недоступны; win-паритет требует их.
3. **`Print Selection`** — `options.remove(.showsPrintSelection)` не
   скрывает радио (проба); принимаем как ограничение панели, печать
   выделения не поддерживаем (`.selectionOnly` игнорируется, печатается
   весь документ).
4. **Шрифт печати** — Menlo + `fontPt` (зависит от зума, как win);
   отдельная настройка «print font» — позже.
5. **B&W**: ink и footer — чистый чёрный (`CGColor(gray: 0)`), синтаксис
   отключён; цветные эмодзи остаются цветными в обоих режимах
   (ограничение CoreText/Apple Color Emoji) — принять или решать
   моно-фолбэком позже. Метка «Black & white text», default on.
6. **Scaling панели** — оставить; Page Setup Scale меняет preview CTM,
   на пагинацию не влияет; **в PDF на Dummy-пути не попадает** (Q4,
   03.12: 100 % и 150 % дали одинаковые координаты/текст, отличается
   только CreationDate). Принять как ограничение или отдельной задачей
   применять scale самим; Destination Paper Size — только вывод.
7. **Q6 far-page lex** — решено: прогрев `brd_lex_scan_to` в core
   (см. §3.5); win получает поведение автоматически.
8. **CLI-печать** — вне среза.

## 10. Ответ на аудит 2026-12-03

| Пункт аудита | Решение |
|---|---|
| 1. Preview в панели есть | **Принято** (проверено: `NSPrintPanelShowsPreview = 1<<17`); §1/§3.5 переписаны, M0 трассирует вызовы |
| 2. `runModal(for:)` асинхронен | **Принято** (заголовок: `runOperationModalForWindow` → void + callback); RAII, didRun, `canSpawnSeparateThread=false` |
| 3. Margins/centering/rect/scale | **Принято**; margins=0, centering off, `.clip`, scaling документирован; M0 |
| 4. `imgT/imgB` знак, Swift traps | **Принято**; `minY/maxY`, isFinite/кламп до каста |
| 5. Снимок как в win | **Принято**; первый layout до панели, relayout из клона, version check |
| 6. style−2 | **Принято**; только `RowPainter.syntaxColor` |
| 7. currentPage хрупок | **Уточнено**: свойство документировано; stripe-модель взята как более детерминированная |
| 8. progress-хук | **Уточнено**: лог/порог 300 мс как win; UI-индикация на заблокированном main thread не отрисуется, вынесена |
| 9. LRU(3)+версия | **Принято**; версия постоянна из клона, сверяется отдельно |
| 10. e2e PDF-тест | **Принято**; `.save` + `NSPrintJobSavingURL` + PDFKit, диапазоны через `NSPrintFirstPage/LastPage` |
| 11. Trailing row / `page_count==0` | **Принято**; alert для 0; трим — §9.1 (решение автора) |
| 12. Accessory + preview | **Принято**; `NSPrintPanelAccessorizing` + KVO |
| 13. B&W DeviceGray / spans off | **Принято** (кроме эмодзи — ограничение, §9.5) |
| 14. Стоимость draw | **Принято**; M0 меряет last/random/repeat, strict perf в M2 |
| GridMetrics при scale 1 | **Принято**; метрики s=4, `ctx.scaleBy(1/s)`, footer 6 pt |
| clipEndCell | **Принято**; `row.end_cell` |
| shadow `cellBase` | **Принято**; `compCellOffset`, `lastStyle` сохранить |
| PDF ToUnicode | **Принято**; PDFKit-корпус |
| production VMemOps | **Принято**; `mac_vmem.{h,c}` в M2 |
| degenerate imageable | **Принято**; fallback на полный лист |
| `win_edit_glyphs` location | **Принято как долг** (вне среза) |
| `paperW/pageH` опечатка | **Исправлено** |
| хрупкий pixel-тест | **Принято**; в пределах машины, позиции/счётчики |
| ASan для Swift | **Уточнено**: e2e PDF + leaks; `-sanitize=address` — опционально, не блокер |

## 11. Ответ на M0-пробу (2026-12-03)

| Находка M0 | Решение |
|---|---|
| CTM ставит view (0,0) в imageable, полоса с бумагу клипует | **Принято**: §3.2–§3.4 переписаны на imageable-локальные единицы |
| `op.printInfo !== info`; view должен читать операцию | **Принято**: operation-first, `operation.printInfo` — единственный источник |
| Page Setup даёт paper/orientation/scale, панель — нет | **Принято**: `File → Page Setup…` (`NSPageLayout`) в срезе |
| Page range: `pageRange` readonly, выбор в `printInfo.dictionary()` | **Принято**: §3.4/тесты на PDF-страницы и footer |
| N-up draw страниц 1–5 без нового `knowsPageRange` | **Принято**: stripe-модель сохраняется |
| Scale to Fit = destination-масштаб, page count не меняет | **Принято**: §3.3/§9.6 |
| Дальняя страница первой — 0 comment-спанов | **Принято**: core-прогрев `brd_lex_scan_to` (§3.5), тест far-page-first |
| `cellBase` в сигнатуре отсутствует | **Принято**: `cellBase` + `compCellOffset` раздельно |
| textMatrix после `CTLineDraw` не сброшен | **Принято**: сброс перед `CTFontDrawGlyphs` |
| Scaling Page Setup применяется к CTM, пагинация не меняется | **Принято**: документировано, контент может клипаться |
| B&W/Page numbers accessory live-preview работает | **Принято**: `NSPrintPanelAccessorizing` + KVO |
| Q6 win-паритет | **Уточнено**: чинится в core, win получает автоматически |

## 12. Q4/Q5 — матрица и PDF-текст (03.12)

Отчёт — `q4_q5_mac_2026-12-03.md`, план/аудит —
`plan_print_mac_m8_q4_q5_2026-12-03.md`,
`audit_plan_print_mac_m8_q4_q5_2026-12-03.md`.

- **N-up 2**: All → 5 листов, footer 1/10…10/10 (PDFKit видит оба
  footer'а на листе); range 2–3 → 1 лист, 2/10 и 3/10.
- **Page Setup 150 %**: preview CTM меняется, PDF — нет: 100 % и 150 %
  дали одинаковые координаты слов, отличается только CreationDate;
  N-up + 150 % совпал с N-up 100 %. Принято как ограничение Dummy/
  AppKit (см. §9.6).
- **Q5 закрыт**: Scale to Fit → B5 (499×709) — `pdftotext` и PDFKit
  извлекают тело и footer; потеря тела из M0 не воспроизвелась, F4 для
  текста не нужен.
- Остаток: реальный принтер (Q10), lifecycle ⌘Q/Close при панели.

## 13. F4 — стоимость полного PDF (03.12)

`testFullPDFBaseline` (2000 строк, Debug): 37 страниц PDF за **643 мс**
(17.4 мс/страница), layout 6.2 мс, PDFKit видит первую и последнюю
строки; тест non-blocking, TIMEOUT 120. Порог «нужна оптимизация» был
>100 мс/страница — F4-группировка run не требуется, painter оставлен.
План/аудит — `plan_print_mac_m9_f4_2026-12-03.md`,
`audit_plan_print_mac_m9_f4_2026-12-03.md`.

## 14. Q9 — lifecycle панели (03.12)

Отчёт — `q9_mac_2026-12-03.md`, план/аудит —
`plan_print_mac_m10_q9_2026-12-03.md`,
`audit_plan_print_mac_m10_q9_2026-12-03.md`.

- При открытой sheet: File New/Open/Reload/Save/Save As/Page Setup/
  Print disabled (guard в `validateMenuItem`; до фикса Open/Reload/
  Save As были enabled), Open Recent/Reload As дети disabled.
- app-menu Quit enabled, но клик игнорируется sheet (app жив, abort/done
  лога нет); red close button также игнорируется; крэша/UAF нет.
- Cancel → `print: done success=false`, повторный Print работает; Quit
  после Cancel — `flo exit: 0`.
- Остаток: реальный принтер (Q10); аварийный выход с активной sheet
  не освобождает job до процесса (принято).
