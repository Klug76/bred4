# План: mac-слайс печати (M8.5 mac) — NSPrintOperation + CoreText painter

Дата: 2026-12-03. Контекст: PLAN M8.5 (win-слайс закрыт 02–03.12),
ARCHITECTURE §13, `docs/notes/plan_print_probes_2026-12-01.md` §4/§12
(решение: mac — Swift/AppKit, `.mm` не вводить, `CTFramesetter` не
используется), `handoff_print_2026-12-01.md` §2/§3, `docs/notes/printing-macos-tty.md`
(рекогносцировка API), факты `memo/facts-macos.md` (сборка/тесты/ASan/CUA),
код mac-линии (`src/platform/mac/**`). Реализация — на mac-машине; этот
документ — вход для неё, win-часть шага M1 делается на Windows.

## 1. Цель и границы

Печать документа из GUI на macOS через системный `NSPrintOperation` +
`NSPrintPanel`, с пагинацией из общего core (`brd_print`), painter'ом на
CoreText поверх экранного row/glyph-движка и теми же пользовательскими
опциями, что на Windows: B&W (default on), Page numbers (default on,
footer `N / M`), системный выбор бумаги/ориентации/диапазона, системный
«Save as PDF».

В срезе нет:

- печати выделения, номеров строк, header'а, пользовательских полей;
- `Page Setup…` (бумага/ориентация живут в `NSPrintPanel`);
- собственного окна preview (на macOS системный preview в панели печати
  отсутствует; PDF-путь проверяется приёмкой);
- CLI-печати (`--print` — win-специфичный headless batch, T16);
- tty-линии (CUPS — backlog, `printing-macos-tty.md`);
- фонового потока печати: `NSPrintOperation` модален и рисует на главном
  потоке, отдельный marshal/threading-контракт не нужен (см. §3.5).

## 2. Что уже есть и переиспользуется

- **Core** `src/core/brd_print.{h,c}`: `BrdPrintLayout` — клон документа в
  приватном `FloPool` (по `VMemOps` вызывающего), полная wrap-раскладка,
  `brd_print_page_count`, `brd_print_row_at`, `brd_print_layout_line_bytes`,
  `brd_print_layout_doc`, `brd_print_content_version`,
  `brd_print_resolve_range`. Ничего не менять, кроме M1 (§3.1).
- **Glyph builder** `src/platform/win32/render/win_edit_glyphs.c`
  (`win_edit_glyphs_build`, библиотека `bred4_glyphs`): уже линкуется в
  mac-app и mac-тесты, экранный `RowSource.fetch` им пользуется. Print
  painter строит кластеры тем же вызовом с `cell_col = row.start_cell` и
  `show_invis = false` — как win-painter (`win_d2d_print.cpp:444–468`).
- **Экранный CoreText-путь** `render/RowPainter.swift` (`drawUnit`/`drawRow`,
  естественные advances + подгонка первого глифа под клетку, GB11
  по компонентам) и `render/GridMetrics.swift` (`cellW`/`lineH`/`ascent`/
  `descent` из `CTFont`). Print painter берёт те же правила; см. §3.2.
- **Меню/настройки**: `AppController.buildMenu` (File: New/Open/Recent/
  Reload/Reload As/Save/Save As/Copy Full Path/Close), `validateMenuItem`,
  `SettingsStore` (INI `view`/`syntax`/`indent`, `font_pt`, `theme`).
- **Сессия**: `MacSession.doc` — `BrdDoc*`, `posix_vmem_ops()` — VMemOps
  (`tests/posix_vmem.c`, production mac_vmem ещё не выделен), `brd_doc_has_text`,
  dirty/disk-policy не затрагиваются.
- **Тесты**: `tests/mac_harness.swift` (exit-code contract), offscreen
  `CGContext`-паттерн `test_render_mac.swift`, `DocLoader` для in-memory
  документов, `BRED4_MAC_TEST_SOURCES` в CMake (все app-исходники, кроме
  `AppController`/`main`).
- **Win-прецедент** (что копируем по смыслу, не по коду): геометрия
  `columns = floor(img_w/cell_w)`, `rows_per_page = floor((img_h − line_h − 8)/line_h)`
  (min 1), footer-полоса `line_h + 8` резервируется всегда, footer
  `N / M` справа, light-палитра независимо от темы, клон-снапшот на время
  job, пустой документ — печать недоступна.

## 3. Ключевые решения

### 3.1 Core lift: spans переезжают из win в core (архитектурное улучшение)

Сейчас `BrdPrintSpanStyle` и `win_print_page_spans` живут в win-слое
(`win_print_spans.{h,c}` + `win_d2d_print.h`), хотя код чистый C на core
API (`brd_lex_line_view`, `brd_print_row_at`, `brd_doc_line_len`). Mac
нужен тот же сбор спанов — дублировать его в Swift нельзя.

Решение: перенести в core:

```
src/core/brd_print_spans.h    BrdPrintSpanStyle, BrdPrintSpansResult,
                              brd_print_page_spans()
src/core/brd_print_spans.c    (переименованный win_print_spans.c)
```

- `win_d2d_print.h` включает core-заголовок и удаляет свои копии
  struct/enum; `win_d2d_print.cpp`, `win_print.cpp`, `test_print_win32` —
  обновить вызовы на `brd_print_page_spans`.
- `win_print_spans.{h,c}` удалить (win-код свежий, обратная совместимость
  не нужна); CMake: файл уходит из `bred4_print_objs` в core-список.
- Тесты: span-кейсы переносятся/добавляются в `tests/test_brd_print.c`
  (core C, без платформы) → покрытие Asan-дерева, где Swift-таргетов нет.
- Контракт (`OK`/`NO_LEXER`/`ERROR`, `n == 0` — норма, scoping `line`)
  не меняется — это перенос, а не редизайн.

Побочный эффект: core теперь знает про lex-спаны печати — это данные
пагинации, платформенных заголовков нет, PORTING RULE соблюдён.

### 3.2 Painter: один глифовый источник с экраном

Из `RowPainter` выделяется общий CoreText-хелпер (новый
`src/platform/mac/render/CoreTextGrid.swift`):

```swift
enum CoreTextGrid {
    static func drawClusters(ctx: CGContext, metrics: GridMetrics,
                             u16: [UniChar],
                             clusters: [RowDisplayData.Cluster],
                             styles: [UInt8],
                             originX: CGFloat, baselineY: CGFloat,
                             cellBase: UInt32, hScroll: UInt32,
                             clipEndCell: UInt32,
                             colorForStyle: (Int) -> CGColor)
}
```

`RowPainter.drawRow`/`drawUnit` делегируют в него (поведение экрана не
меняется — регресс-гейт: `test_render_mac` без правок). Print painter
переиспользует ту же функцию с `hScroll = 0`, `cellBase = row.start_cell`,
`originX = img_l`.

`PrintPainter` (новый `src/platform/mac/print/PrintPainter.swift`):

- вход — `PrintPageContext`: `BrdPrintLayout*`, page (1-based), total,
  `BrdPrintStyle`, метрики (`cellW/lineH/ascent/descent`), геометрия
  (`pageW/pageH/img`), палитра (light);
- белый лист → строки `brd_print_row_at` → `brd_print_layout_line_bytes` →
  `win_edit_glyphs_build` (slice `start_byte..end_byte`, `cell_col =
  row.start_cell`) → спаны `brd_print_page_spans` (style = kind+1,
  scoping по `row.line`) → `CoreTextGrid.drawClusters`;
- `monochrome` → `colorForStyle` всегда ink, спаны не применяются (или
  применяются, но цвет ink — как win: `colors.syntax = NULL`);
- footer при `page_numbers`: `"\(page) / \(total)"`, right-aligned по
  `img.maxX`, baseline = `img.minY + descent` (полоса `line_h` внизу
  imageable; `+8` — только резерв разрыва, как в win);
- никаких gutter/caret/selection/find/brackets/diagnostics/invisibles;
- палитра — `RowPainter.Theme()` (light) независимо от `theme`; ink =
  `fg`, footer = `gutterText`, syntax = `theme.syntax`;
- координаты — y-up в пунктах листа (`img` из `NSPrintInfo`, origin
  страницы — левый нижний угол); тот же расчёт `rowBottom = img.maxY −
  (index+1)·lineH`, `baseline = rowBottom + descent`, что у экранного
  painter'а с `viewPxH → img.maxY` (в `EditView` painter получает y-up
  координаты — см. flip-цепочку `EditView.draw`, 207–222).

### 3.3 Геометрия печати

Новый `PrintGeometry.swift` (чистый, тестируемый без AppKit-окна):

```swift
struct PrintPageGeometry {
    let pageW, pageH: CGFloat            // paperSize, points
    let imgL, imgT, imgR, imgB: CGFloat  // imageablePageBounds в y-up
    let cellW, lineH, ascent, descent: CGFloat
    var columns: UInt32 { max(1, floor((imgR-imgL)/cellW)) }
    var rowsPerPage: UInt32 {
        max(1, floor((imgB-imgT - lineH - 8) / lineH))
    }
}
```

- Метрики: `GridMetrics.make(fontName: "Menlo", size: CGFloat(settings.fontPt),
  scale: 1)` — 1 пункт = 1 unit; `padLeftPx/padTopPx` не используются.
- `pageW/pageH` — `printInfo.paperSize`; `img*` —
  `printInfo.imageablePageBounds`, приведённые к page-local y-up.
  Ориентация учитывается системой в `printInfo` (paper/imageable уже
  повёрнуты) — P0 подтверждает.
- `rows_per_page`/`columns` идут в `BrdPrintGeom` вместе с
  `doc.tab_size`; footer-полоса резервируется всегда (номера лишь
  рисуются/не рисуются).
- Дегенерированная геометрия (imageable < line_h + 8, columns < 1) —
  кламп к 1 и WARN-лог; пустой документ — до создания layout.

### 3.4 Frontend: PrintView + PrintController

`PrintView: NSView` (новый `print/PrintView.swift`):

- `frame = pageW × pageH`, не flipped (AppKit print-context y-up; если
  P0 покажет flipped — та же flip-цепочка, что в `EditView.draw`);
- `knowsPageRange(_:)` → берёт/строит layout на первом вызове, отдаёт
  `1...page_count` (1-based `NSRange`); `rectForPage(_:)` → `bounds`
  (одна страница на вызов, номер берётся из `NSPrintOperation.currentPage`);
- `draw(_:)` → `PrintPainter.drawPage(page: currentPage, ...)`;
- layout-кэш на время операции: ключ `(paperW, pageH, img rect, orientation)`
  (квант 0.01 pt, как `quant_key` win); смена бумаги/ориентации в панели
  до пагинации пересоздаёт layout; после старта печати геометрия
  неизменна.

`PrintController.swift`:

- вход: `MacSession` (doc), `settings`, `window`;
- собирает `PrintPageGeometry` из `NSPrintInfo` (по умолчанию
  `NSPrintInfo.shared`), `BrdPrintStyle` из `SettingsStore`;
- `NSPrintOperation(view: PrintView, printInfo:)`, `showsPrintPanel = true`,
  `showsProgressPanel = true`, `jobTitle = session.displayName`
  (Untitled для безымянного), `printPanel.options.remove(.showsPrintSelection)`
  (печать выделения не поддерживаем);
- диапазон: панель пишет `NSPrintOperation.pageRange`; AppKit зовёт
  `draw` только для выбранных страниц; footer печатает абсолютный
  `currentPage` и полный `total`; пустое пересечение — операция ничего
  не печатает (кламп к документу делает AppKit, наш painter игнорирует
  страницы вне `1...N`); P0 подтверждает 1-based семантику;
- `runModal(for: window, ...)`; после завершения — destroy layout,
  persist стиля; Cancel панели — просто выход, без ошибок;
- layout failure — `NSAlert` («Print layout failed.») + лог, без операции;
  пустой документ — `NSAlert`/beep не нужен, пункт меню выключен.

### 3.5 Потоки и жизненный цикл

mac-печать модальна: панель и `draw` идут на главном потоке, документ на
это время недоступен для правки. Поэтому:

- не нужны win-механизмы: `PrintJobContext`, marshal-очередь, watchdog'и,
  idle-timeout, cancel-токен, teardown по трём дверям;
- layout строится один раз на операцию (после финальной геометрии панели)
  и умирает после `runModal`; клон в приватном пуле делает его безопасным
  даже при позднем освобождении;
- правка до/во время показа панели: layout ещё не построен — берётся
  актуальный doc; правка невозможна после старта операции (модальность);
- если в будущем появится асинхронный путь (PDF без панели), контракт
  `brd_print` уже потокобезопасен по созданию/уничтожению, но это вне
  среза.

Замечание: измерение всего документа на главном потоке может занять
время на больших файлах (win строит layout на UI и ждёт до 30 с).
В срезе: синхронно, с логом длительности; при >500 мс — кандидат на
прогресс-панель/фон в следующем срезе (не блокер приёмки).

### 3.6 UI и настройки

- File-меню: после `Save As…` — separator, `Print…` (⌘P), затем
  существующий `Copy Full Path`/separator/`Close`. `target = self`,
  action `#selector(printDocument(_:))`.
- `validateMenuItem`: `Print…` enabled ⇔ `session?.doc != nil &&
  brd_doc_has_text(doc)` (как win `win_session_has_text`; binary/пустой —
  выключен).
- Accessory view панели (`PrintAccessoryView.swift`, `NSStackView`):
  чекбоксы «Black and white» и «Page numbers», начальные значения из
  `SettingsStore`; изменение сразу обновляет `BrdPrintStyle` в
  `PrintController` (пагинация не зависит от стиля — пересчёт не нужен)
  и персистится в `[print]` (`print_monochrome`, `print_page_numbers` —
  имена как win). Если P0 покажет, что accessory не перерисовывает
  preview — стиль всё равно применяется на `draw` после закрытия панели.
- `SettingsStore`: новые поля `printMonochrome = true`,
  `printPageNumbers = true`; секция `[print]` в `load`/`save`
  (roundtrip-тест).
- Печать document-level, не pane-level: split не влияет; берётся
  `session.doc`, шрифт — общий `settings.fontPt`.

### 3.7 Ошибки и логи

- `MacLog.event("print: ...")` на старт (page count, geometry, layout ms),
  завершение (ok/cancel), ошибки layout — `MacLog`/`NSAlert`.
- Ошибка layout (OOM/отмена measure) → `NSAlert` + лог; печать не
  начинается.
- Панель Cancel / «Save as PDF» — штатные пути, ошибок не логируем как
  сбой.
- Диагностика: те же строки, что win (`print:` префикс) — облегчает
  сравнение платформ.

## 4. Файлы

| Файл | Действие |
|---|---|
| `src/core/brd_print_spans.{h,c}` | новый: перенос из win (§3.1) |
| `src/platform/win32/win_print_spans.{h,c}` | удалить; call sites → core |
| `src/platform/win32/d2d_com/win_d2d_print.h` | include core-спанов, убрать дубли struct/enum |
| `src/platform/win32/d2d_com/win_d2d_print.cpp` | `brd_print_page_spans` |
| `src/platform/win32/win_print.cpp`, `tests/test_print_win32.c` | обновить вызовы/кейсы |
| `src/platform/mac/render/CoreTextGrid.swift` | новый: выделить из `RowPainter` |
| `src/platform/mac/render/RowPainter.swift` | делегировать в `CoreTextGrid` |
| `src/platform/mac/print/PrintGeometry.swift` | новый: геометрия/columns/rows |
| `src/platform/mac/print/PrintPainter.swift` | новый: страница, строки, footer |
| `src/platform/mac/print/PrintView.swift` | новый: `NSView` printing |
| `src/platform/mac/print/PrintAccessoryView.swift` | новый: B&W/Page numbers |
| `src/platform/mac/print/PrintController.swift` | новый: операция, layout, стиль |
| `src/platform/mac/app/AppController.swift` | пункт меню, action, validate |
| `src/platform/mac/app/SettingsStore.swift` | `[print]` ключи |
| `src/platform/mac/bridging/bred4core.h` | `brd_print.h`, `brd_print_spans.h` |
| `tests/test_print_mac.swift` | новый набор |
| `tests/test_brd_print.c` | span-кейсы (core) |
| `CMakeLists.txt` | core-исходник, mac app/test sources, новый тест |
| `docs/PLAN.md`, `docs/ARCHITECTURE.md` §13 | ссылка на план/статус |

## 5. Этапы и гейты

### M0 — проба (mac, `temp/print_probe_mac`, вне git)

Отдельный exe (можно Swift/AppKit, `NSApplication` не обязателен) с
документом-стабом из `brd_print`; проверить:

1. `imageablePageBounds` для A4/Letter, portrait/landscape: origin,
   поворот, совпадение `paperSize` с ожидаемым.
2. Порядок вызовов: панель → `knowsPageRange` → `rectForPage`/`draw`;
   вызывается ли пагинация до панели; что меняется в `printInfo` после
   смены бумаги.
3. `NSPrintOperation.pageRange`/`currentPage`: 1-based, поведение
   Pages 2–3, 4–99, 99 (за пределами), All; какие страницы зовутся в
   `draw`.
4. Контекст `draw`: orientation (y-up/flipped), origin страницы, клип;
   как совместить с y-up расчётом painter'а.
5. Accessory view: видимость, высота, меняет ли перерисовку preview
   (если preview в системе есть), persist.
6. «Save as PDF»: PDF-страницы/размеры, векторный текст (`pdftotext`),
   число страниц совпадает с `page_count`.
7. Время: layout + первая отрисовка на 100-страничном документе,
   `draw` одной страницы.
8. Пустой/однострочный документ, `a\n` (trailing row), Cancel панели.

Выход: отчёт `docs/notes/print_probe_mac_2026-12-XX.md` с числами и
GO/NO-GO; открытые вопросы §3 закрываются фактическими данными.

### M1 — core lift (Windows, здесь)

Перенос spans в core + обновление win. Гейт: `build.bat Debug`,
`test_brd_print`, `test_print_win32`, `test.bat fast`; затем обычная
Debug-сборка перед mac-шагом. Коммит отдельный (win не должен сломаться).

### M2 — painter + shared CoreText helper (mac)

`CoreTextGrid`, `PrintPainter`, `PrintGeometry`; headless-тесты
`test_print_mac` (§6). Гейт: `./build.sh Debug`,
`ctest --test-dir build/Debug -LE perf`; `test_render_mac` зелёный без
изменений.

### M3 — frontend и UI (mac)

`PrintView`, `PrintController`, меню, accessory, `SettingsStore`.
Гейт: сборка, `test_print_mac` (view-кейсы), headless-проверка меню
(validate через чистую функцию/сессию).

### M4 — диапазоны и края (mac)

Page range через панель, clamping/пустой диапазон, смена бумаги и
ориентации, большой документ, Cancel, пустой/binary документ.
Гейт: тесты + ручная проба на PDF.

### M5 — гейты (mac)

`./build.sh Debug` + `ctest --test-dir build/Debug -LE perf`;
`./build.sh Release` + ctest (по указанию автора);
`./build.sh DebugAsan` + `ctest --test-dir build/DebugAsan -LE perf`
(Swift-таргетов в Asan-дереве нет — Asan покрывает core-перенос и C-тесты);
strict perf `ctest -L perf` (без регресса `test_perf_mac_strict`).

### M6 — ручная приёмка и доки

Чек-лист §7; `memo/facts-macos.md` (build/gates/print-факты),
`memo/log-macos.md`; PLAN M8.5 + ARCHITECTURE §13 (mac-слайс сделан);
handoff-запись при необходимости.

## 6. Тесты `test_print_mac.swift`

Все — offscreen, без окон и активации (`test_hermetic`-свойства
сохраняются), через `MacTest.expect`; target `fast;core`, TIMEOUT 120.

1. **Геометрия**: A4/Letter/landscape → columns/rows, min-clamp,
   footer-полоса резервируется при `page_numbers = false` (число
   страниц не меняется).
2. **Пагинация**: пустой документ = 0 страниц; одна строка без EOL = 1;
   `"a\n"` = 2 строки (trailing row); wrap-строка на N рядов = N строк;
   `page_count = ceil(rows/rows_per_page)`.
3. **Painter, пиксели**: две строки на странице → ink-пиксели в
   ожидаемых полосах; фон белый; при `page_numbers = false` нижняя
   полоса пуста; при `true` — ненулевые пиксели справа в полосе footer.
4. **Mono/color**: JSON-документ с lex на клоне (`brd_lex_attach` до
   `brd_print_layout_create`); color → пиксели цветов палитры; mono →
   только ink (сравнение с цветным прогоном).
5. **Снапшот**: layout создан, затем doc мутирован; bitmap страницы
   совпадает с baseline (байт-в-байт, два прогона детерминированы).
6. **Смена геометрии**: два layout'а с разными rows_per_page → разный
   page_count; ключ кэша `(paper, imageable, orientation)`.
7. **View-контракт**: `knowsPageRange` отдаёт `1...N`;
   `rectForPage` — bounds; `currentPage` → footer `N / M` (абсолютный
   N, полный M), страницы вне диапазона игнорируются.
8. **Стиль**: `BrdPrintStyle` roundtrip `SettingsStore` `[print]`
   (default true/true).
9. **Пустой документ**: контроллер не создаёт операцию (проверка
   gate-функции), `brd_doc_has_text` = false.
10. **Регресс экрана**: `CoreTextGrid`-рефактор — `test_render_mac`
    без изменений; дополнительно тест «print и screen строят одинаковые
    cluster-позиции для одной строки» (сравнение позиций, не цветов).

## 7. Ручная приёмка (mac, после M3/M4)

- [ ] `File → Print…` (⌘P) на файле с текстом; на пустом/Untitled без
      текста пункт выключен.
- [ ] «Save as PDF»: векторный текст, Menlo, кириллица/CJK, footer
      `N / M` справа; `pdftotext` читает текст.
- [ ] B&W on/off и Page numbers on/off; настройки переживают перезапуск.
- [ ] A4/Letter, portrait/landscape: page count и footer
      пересчитываются; preview/PDF не рвётся.
- [ ] Диапазоны: 2–2, 2–3, 4–99 (кламп), 99 (ничего/ошибки нет), 1–M;
      footer абсолютный, M — весь документ.
- [ ] 100+ страниц: layout не вешает UI дольше разумного, Cancel панели
      возвращает редактор без изменений.
- [ ] Тёмная тема: бумага белая, текст светлой палитры (не бледный).
- [ ] Untitled с текстом: job title `Untitled`; Save As — обычный путь.
- [ ] Split View: печать одинакова из любой панели.
- [ ] После печати `flo exit: 0` при выходе, без роста памяти (leaks
      по желанию).

## 8. Риски и ловушки

| Риск | Мера |
|---|---|
| Порядок пагинации и панели в AppKit | M0 п.2; fallback — двухфазный сценарий (панель отдельно, затем операция без панели) |
| y-up/flipped контекст печати | M0 п.4; painter параметризован `img.maxY`, flip только на входе |
| `imageablePageBounds` и ориентация | M0 п.1; тест A4/Letter/landscape; кламп геометрии |
| `pageRange` 1-based/за пределами | M0 п.3; игнор страниц вне `1...N`, footer от `currentPage` |
| Accessory не обновляет preview | стиль применяется на `draw`; проверить M0 п.5 |
| Долгий layout на UI | лог длительности; кандидат на прогресс/фон в следующем срезе |
| CoreText-дрейф с экраном | общий `CoreTextGrid`; тест позиций; `test_render_mac` регресс |
| Перенос spans ломает win | отдельный win-коммит M1, `test_print_win32` + fast-гейт |
| Asan не видит Swift | span/пагинация в core C-тестах; Swift-кейсы — обычный Debug/Release гейт |
| Sandbox/entitlement | приложение не sandboxed; если включат — добавить `com.apple.security.print` |

## 9. Открытые вопросы (рекомендации)

1. `Page Setup…` — не добавлять в этом срезе (всё в `NSPrintPanel`).
2. Печать с заголовком файла/датой — не в v1 (footer только `N / M`).
3. `Print Selection` — выключен (`options.remove(.showsPrintSelection)`).
4. Дефолт B&W/Page numbers — on/on, как win; ключи `[print]` общие по
   имени.
5. Шрифт печати — Menlo + `settings.fontPt` (как экран); отдельная
   настройка «print font» — позже при запросе.
6. mac CLI-печать — вне среза (win T16 headless batch остаётся win-only).
