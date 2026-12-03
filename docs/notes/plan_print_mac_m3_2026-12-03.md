# План M3: mac print frontend (PrintView + sheet + Page Setup)

Дата: 2026-12-03. База: `plan_print_mac_2026-12-03.md` ред. 3
(§3.2–§3.5, §3.7), M0/`print_probe_mac_2026-12-03.md`,
`audit_plan_print_mac_2026-12-03_2.md`, M2 в дереве
(`CoreTextGrid`, `PrintGeometry`, `PrintPainter`, `mac_vmem`,
`test_print_mac`). Реализация — mac-машина.

## 1. Цель

`File → Page Setup…` и `File → Print…` (⌘P): системная панель с
встроенным preview, accessory B&W/Page numbers, диапазоны, «Save as
PDF», настройки `[print]`. Всё на главном потоке; painter читает только
layout-клон.

## 2. Слои и владение

```
AppController
  └─ PrintController          (один на приложение, живёт с окном)
       ├─ pageSetupInfo: NSPrintInfo   (app-owned копия shared, нормализована)
       └─ active: (operation, view, job)?  — только на время sheet
            ├─ PrintView: NSView      (frame imgW×imgH·N, stripe draw)
            └─ PrintJob               (клоны/layout LRU, style, версия)
```

- `PrintJob` не знает AppKit: doc + fontPx/fontPt + style + geometry.
  Владеет базовым layout'ом и LRU(2) дополнительных (итого ≤3 пула).
- `PrintView` — единственное место, читающее `NSPrintOperation.current`
  (в `knowsPageRange`/`rectForPage`/`draw`); fallback — info, переданный
  контроллером.
- `PrintController` создаёт/освобождает job/view; teardown — только
  `printOperationDidRun`.
- `PrintAccessoryController` через KVO обновляет style и preview; пишет
  `SettingsStore`.

## 3. PrintJob

```swift
final class PrintJob {
    let sourceDoc: UnsafeMutablePointer<BrdDoc>   // borrowed, session жив
    let snapshotVersion: UInt32
    let fontName: String
    let fontPt: CGFloat
    let tabSize: UInt32
    var style: BrdPrintStyle
    var geometry: PrintPageGeometry? { get }
    var pageCount: UInt64 { get }
    var layout: OpaquePointer? { get }

    func update(geometry: PrintPageGeometry) -> Bool
    func destroy()
}
```

- init: `snapshotVersion = doc.pointee.content_version`, `tabSize =
  doc.pointee.tab_size`; первый `update` создаёт layout **с живого doc**;
  все последующие — с `brd_print_layout_doc(baseLayout)`. `baseLayout`
  не эвиктится; LRU(2) держит текущую/предыдущую геометрию.
- Ключ — `(Int(imgW), Int(imgH))` (юниты s=4; квант 1/4 pt достаточен,
  `scalingFactor` в ключ не входит).
- `update`: та же геометрия → true без работы; новая → `BrdPrintGeom` из
  `geometry.brdGeom(tabSize:)`, `brd_print_layout_create(source, ...,
  mac_vmem_ops())`; при OOM → false, прежний layout остаётся.
- Политика версии: `snapshotVersion` сравнивается только с живым doc
  (INFO-лог в контроллере); layout-версии не сравниваются, mismatch не
  уничтожает layout (Q7).
- `destroy`: уничтожить все layout'ы; вызывается ровно один раз из
  teardown.

## 4. PrintView

- `init(frame:job:printInfo:)`: `isFlipped = false`; страница 1 — нижняя
  полоса.
- `sync() -> Bool`:
  - `info = NSPrintOperation.current?.printInfo ?? fallbackInfo`;
  - метрики `GridMetrics.make(size: fontPt, scale: PrintPageGeometry.units)`;
  - `PrintPageGeometry(paper: info.paperSize, imageable:
    info.imageablePageBounds, metrics:)`;
  - `job.update(geometry:)`; при смене ключа/успехе обновить
    `frame.size = (imgW/s, imgH/s · max(1,pageCount))`;
  - false при `pageCount == 0` или ошибке layout.
- `knowsPageRange`: `sync()`, `NSRange(location: 1, length: max(1, pageCount))`.
- `rectForPage`: `sync()`, клам `1...pageCount`, полоса
  `(0, (n−1)·imgH/s, imgW/s, imgH/s)` в пунктах.
- `draw(_ dirtyRect)`: `sync()`; страницы, пересекающие dirtyRect
  (`floor(minY/pageH)+1 ... ceil(maxY/pageH)`), каждая:
  `save → scaleBy(1/s) → translateBy(0, (n−1)·imgH) →
  PrintPainter.drawPage(...) → restore`. Цикл, а не одна страница из
  `minY`: N-up/большой dirtyRect не теряют полосы.
- `PrintPainter.PageContext` получает `layout`, page/total, geometry,
  style, fontName/fontPt.

## 5. PrintController

- `pageSetupInfo`: `NSPrintInfo.shared.copy() as! NSPrintInfo`;
  нормализация: margins 0, centering false, pagination `.clip` обе оси.
  `NSPrintInfo.shared` не мутируется.
- `pageSetup()`: `NSPageLayout().runModal(with: pageSetupInfo)`; лог
  `print: page setup <response>`; ничего не печатает.
- `printDocument(window:session:settings:)`:
  1. guard `active == nil`, `doc != nil && brd_doc_has_text(doc)`.
  2. style из `settings.values.printMonochrome/printPageNumbers`.
  3. `PrintJob(doc:fontName:"Menlo",fontPt:fontPt,style:)`; первый
     `update` с геометрией из копии `pageSetupInfo`.
  4. `pageCount == 0` → alert «Nothing to print.», выйти (без операции).
  5. `PrintView(frame:job:fallbackInfo:)`;
     `NSPrintOperation(view:printInfo:)` на **копии** `pageSetupInfo`.
  6. после создания операции — `job.update(geometry(operation.printInfo))`
     (единственный источник; если ключ другой, view перерисуется).
  7. операция: `canSpawnSeparateThread = false`, `showsPrintPanel = true`,
     `showsProgressPanel = true`, `jobTitle = session.displayName`;
     `printPanel.options.remove(.showsPrintSelection)` (радио панель всё
     равно может показать — принятое ограничение).
  8. accessory: `PrintAccessoryController(style:job.style)`;
     `onChange` → `job.style`, `view.needsDisplay = true`,
     `settings.update` (persist сразу).
  9. `active = (...)`; `runModal(for:delegate:didRun:contextInfo:)`.
- `printOperationDidRun(_:success:contextInfo:)`: `job.destroy()`,
  `active = nil`, лог `print: done success=<bool>`; Cancel — не ERROR.
- `abort()` (install/closeSession): если active — `aborted = true` + лог;
  память освобождает только callback (sheet window-modal блокирует
  install/close; Q9/M4 — доказать или добавить принудительный teardown).
- Повторный Print при active — игнор в `AppController.validateMenuItem`.

## 6. Accessory

`PrintAccessoryController: NSViewController, NSPrintPanelAccessorizing`:

- `@objc dynamic var monochrome`, `pageNumbers`; чекбоксы
  `Black & white text` (default on) и `Page numbers` (default on);
- `loadView` — NSStackView с двумя NSButton; без nib;
- `localizedSummaryItems() -> [[NSPrintPanel.AccessorySummaryKey: String]]`
  (itemName/itemDescription);
- `keyPathsForValuesAffectingPreview -> Set<String>` =
  `["monochrome","pageNumbers"]`;
- изменение сразу зовёт `onChange` (style не влияет на пагинацию —
  relayout не нужен, только `needsDisplay`).

## 7. Меню, настройки, жизненный цикл

- File после `Copy Full Path`: separator, `Page Setup…` (⇧⌘P),
  `Print…` (⌘P), separator, `Close`.
- `validateMenuItem`: Page Setup — `session != nil && !printActive`;
  Print — `brd_doc_has_text(doc) && !printActive`.
- `AppController`: `private let printController = PrintController()`;
  `abort()` в `install` и `closeSession` до `session.close()`.
- `SettingsStore`: `printMonochrome = true`, `printPageNumbers = true`;
  `[print]` с `print_monochrome`, `print_page_numbers`; load/save/clamp.
- Font — `Menlo` + `settings.values.fontPt` (zoom parity, §9.4 плана).

## 8. Тесты (`test_print_mac.swift`)

1. **PrintJob**: первый layout с живого doc; повторный `update` той же
   геометрии возвращает тот же layout; другая геометрия → новый;
   возврат к первой → LRU-hit; edit doc после snapshot → page rows не
   меняются, `snapshotVersion` неизменен.
2. **PrintView контракт**: `knowsPageRange` = `1...N`,
   `rectForPage` = полосы, frame height = `imgH/s·N`; draw страницы 2
   попадает в полосу 2 (offscreen).
3. **e2e PDF без `NSApplication`**: explicit `NSPrintInfo`
   (paper A4, margins 0, centering off, `.clip`), `.save` +
   `jobSavingURL`, `showsPrintPanel/showsProgressPanel=false`, `run()`;
   PDFKit: pageCount, текст «Hello/мир/你好», footer `N / M`. PDFKit
   вставляет пробел между широкими CJK-кластерами (каждый рисуется
   отдельным `CTFontDrawGlyphs`); тест сравнивает текст без пробелов,
   ограничение принято (группировка run — F4).
4. **Range**: `dictionary()[.firstPage/.lastPage] = 2` → PDF 1 лист,
   текст только страницы 2, footer `2 / M`.
5. **Settings**: `[print]` roundtrip, defaults true/true.
6. **Empty doc**: `PrintJob` update → pageCount 0; контроллер не создаёт
   операцию (проверяется по `PrintJob`, UI-путь — вручную).

e2e — единственный тест с NSPrintOperation; без NSApp, hermetic-гейт
соблюдён (запрет только на `NSApplication.shared`/`NSApp.`).

## 9. Файлы

| Файл | Действие |
|---|---|
| `src/platform/mac/print/PrintJob.swift` | новый |
| `src/platform/mac/print/PrintView.swift` | новый |
| `src/platform/mac/print/PrintController.swift` | новый |
| `src/platform/mac/print/PrintAccessoryController.swift` | новый |
| `src/platform/mac/app/AppController.swift` | меню, actions, validate, abort |
| `src/platform/mac/app/SettingsStore.swift` | `[print]` |
| `CMakeLists.txt` | app/test sources (кроме Accessory/Controller в тестах) |
| `tests/test_print_mac.swift` | job/view/e2e/settings/range |

## 10. Риски

| Риск | Мера |
|---|---|
| `current.printInfo` nil в колбэке | fallback info; sync идемпотентен |
| Смена бумаги в preview меняет pageCount | sync в knows/rect/draw, frame обновляется |
| N-up dirtyRect шире полосы | цикл по пересечённым страницам |
| Layout создаётся в draw при open panel | O(1) после первого; LRU; лог ms |
| Page Setup и Print на разных info | один `pageSetupInfo`; Print на его копии |
| Sheet + close/quit | abort-флаг, teardown только didRun; Q9/M4 |
| Пустой doc | `brd_doc_has_text` + pageCount 0 alert |
| e2e без NSApp | явный NSPrintInfo; проверено M0 |
| PDFKit текст под footer | footer отдельной CTLine, тело — cluster draw |
