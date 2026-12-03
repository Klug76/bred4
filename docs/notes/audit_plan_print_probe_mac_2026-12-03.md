# Аудит плана M0-пробы печати mac

Дата: 2026-12-03. Объект: `plan_print_probe_mac_2026-12-03.md`.
Основания: план, `plan_print_mac_2026-12-03.md`,
`audit_plan_print_mac_2026-12-03_2.md`, SDK-заголовки, уже выполненные
headless-пробы (`NSPrintOperation` → PDF без `NSApplication`, CTM
imageable/paper, page range) и C-проба core (version/lex-state).

## Вердикт

**GO.** План покрывает нужные вопросы и использует правильные ассеты;
доработки ниже — уточнения реализации, а не смена подхода. Блокеров нет.

## Правки, обязательные до кода

1. **Сборка.** В `build.sh` явно перечислены `tests/posix_vmem.c` **и**
   `src/platform/win32/render/win_edit_glyphs.c` (второй тянет
   `brd_grid/brd_invis/brd_sesc` из `libbred4_core.a`). `GridMetrics.swift`
   и палитра/`drawUnit` для painter'а — либо включить
   `src/platform/mac/render/GridMetrics.swift` (и при необходимости
   `RowPainter.swift`/`RowSource.swift`/`EditGeometry.swift`), либо
   скопировать минимум в `ProbePainter.swift`. `swiftc` — с
   `-target arm64-apple-macosx14.0` и Clang-модулем `Bred4Core`.
2. **`Replace Source`.** План говорит «освобождает layout/view» — при
   открытой панели это может уронить процесс раньше, чем лог сбросится.
   Разделить `--replace=safe` (старый layout уходит в retired-список до
   callback, ссылки живы) и `--replace=unsafe` (реально free; только
   отдельный прогон, лог flush перед действием). Иначе тест UAF
   неинформативен.
3. **`NSPrintInfo`.** Строить явно (`NSPrintInfo(dictionary:)` + свойства),
   не брать `NSPrintInfo.shared` как источник значений: проба показала,
   что с `NSApplication` дефолтные margins 72/90, без него — 0; imageable
   зависит от принтера. `NSPrintInfo.shared` не мутировать; для изоляции
   `CFFIXED_USER_HOME` (влияет на presets, не на список принтеров).
4. **Первый layout и frame.** `NSPrintOperation` создаётся первым; layout
   строится из `operation.printInfo`; `knowsPageRange` обновляет
   `frame.size.height = imgH·N` (paper-режим — `paperH·N`) до возврата,
   иначе AppKit может использовать старую рамку. Записывать, растёт ли N и
   меняется ли frame при смене бумаги.
5. **Режимы геометрии.** В обоих режимах layout один и тот же —
   imageable-размера; различается только view/rect/offset (`imageable`:
   origin 0; `paper`: `img.minX/img.minY`). Это надо явно писать в лог,
   иначе сравнение paper-vs-imageable смешается с разной пагинацией.
6. **Headless без `NSApplication`.** Подтверждено; в `--no-panel` не
   создавать `NSApplication.shared`, окно и панель. Для панели — только
   `.app` и `NSApplication.shared`; это не `bred4.app`, `test_hermetic`
   к пробе не применяется.
7. **PDFKit-ассерты.** У `foo4.txt` emoji/ZWJ/RI могут извлекаться
   частично или не в исходном порядке — это фиксируется как наблюдение,
   а не провал. Жёсткие ассерты: маркеры `print_wrap_pages`, footer
   `N / M`, число страниц, отсутствие обрезанного текста на границе.
8. **Page range.** В лог писать и `op.pageRange` (полный диапазон), и
   `printInfo.dictionary()[firstPage/lastPage]` (выбор), и страницы
   `draw`/PDF. Панель может клампить 99 — это тоже результат.
9. **Accessory.** Современные имена (`NSPrintPanel.AccessorySummaryKey`,
   `[[NSPrintPanel.AccessorySummaryKey: String]]`); чекбоксы `@objc
   dynamic`; KVO-пути. План это учитывает — зафиксировать в коде.
10. **`--auto-print`.** Печатать после `window.makeKeyAndOrderFront` +
    `makeFirstResponder` и короткой задержки (0.5–1 с), иначе sheet может
    не привязаться к ключевому окну; в лог — момент открытия панели.

## Средние и мелкие

- **`print_wrap_pages`**: точное число страниц зависит от `fontPt`,
  paper и метрик; ассерт «маркеры A/B на разных страницах» условен — на
  маленьком шрифте они могут попасть на одну. Проверять по фактическому
  `page_count`/позициям, а не по константе.
- **`foo4`**: 21 строка, при A4/13 pt — 1 страница; на очень узкой
  бумаге может стать 2; лог печатает факт.
- **Панель и `printInfo`**: после `runModal`/PDF брать paper/orientation
  из `operation.printInfo`, не из исходной копии; проверить, что панель
  не подменила объект (identity).
- **`scalingFactor`**: программно в headless не влияет на CTM; панельный
  Scale проверить отдельно; если инертен — кандидат на удаление
  `.showsScaling`.
- **Панель preview**: число/порядок `knowsPageRange`/`rectForPage`/`draw`
  до OK; смена paper должна давать новый цикл. Это GO/NO-GO №1–2.
- **Threading**: все колбэки печати — main; лог `isMainThread`; если
  появятся фоновые — зафиксировать.
- **Память**: `--repeat=20` даёт ~90–100 страниц; LRU(3) и три клона
  малы для этого ассета, но лог `layout_ms`/RSS нужен; `leaks --atExit`
  после headless-прогона.
- **Core-проверки** (`--core-checks`): версия layout'а после relayout из
  клона (сейчас 0 — известный дефект) и comment-спаны дальней страницы
  первой (сейчас 0). В отчёт — до/после core-фикса.
- **`NSPrintInfo` margins после paper**: панель может сбросить 0 на
  дефолт; логировать после каждой смены и переустанавливать перед
  геометрией, если нужно.
- **Безопасность**: реальный принтер не использовать; только `.save` PDF;
  инстанс закрывать по PID, не `killall`.

## Дополнения к сценариям

- S1: два paper-режима и два ассета; PDF-маркеры `TL/BR` для проверки
  посадки.
- S4: после смены paper проверить не только N, но и `columns/rows`,
  footer, `margins/centered`; записать identity `printInfo`.
- S9: `safe`/`unsafe` replace; закрытие окна при панели; ⌘Q; kill -9.
- S10: страница `N` первой (не по порядку) на wrap×N; synthetic block
  comment; `layout_ms` повторного relayout A4↔Letter (LRU hit).
- S11: `foo4` grid painter в PDF; PDFKit-текст; mono/color; footer.

## Порядок

Аудит не меняет P1–P5. P1 — shell/headless paper-vs-imageable + PDFKit;
P2 — панель/accessory/range/lifecycle; P3 — grid painter/PDF-корпус;
P4 — perf/lex; P5 — отчёт. Начинать с P1, панельные пункты — после
сборки `.app`.

## По итогам CUA (2026-12-03)

- **Selection**: `printPanel.options.remove(.showsPrintSelection)` в пробе
  не скрыл радио Selection; оно кликабельно, на 1-страничном документе
  выбор Selection напечатал полную страницу. Плану нужен отдельный
  способ скрыть/принять этот контрол; текущая строка §3.4 неверна.
- **Без принтера**: `No Printer Selected` → `Print` disabled, Paper
  Handling `Destination Paper Size` disabled, orientation/scale controls
  отсутствуют. Bonjour-попытка с `ippeveprinter` без очереди не помогла:
  панель видит только `Add Printer…`/`Printers & Scanners`, сам принтер в
  списке не появляется; нужен `lpadmin` (sudo).
- **Dummy_PDF_Printer**: принтер появился в списке и выбран по умолчанию,
  `Print` enabled, imageable `(16.84,16.84,561.32,808.32)`; N-up 2
  работает (3 sheet'а, draw страниц 1–5 без нового `knowsPageRange`).
  S4/S5 через print panel не проверяются: `Destination Paper Size`
  disabled, orientation/scale controls отсутствуют.
- **Page Setup — обязательный контрол.** `NSPageLayout` на общем
  `NSPrintInfo` даёт Paper Size (A4/Letter/Legal/…), Orientation и
  Scaling; margins 0/centering false/pagination clip сохраняются. После
  Letter landscape 150 % print panel дал 6 страниц (было 5), CTM
  `0.6667` (AppKit применил 1/1.5), PDF 792×612 с footer `6 / 6`.
  План §1/§9.2 исправлен: Page Setup добавляется, иначе paper/
  orientation/scale недоступны; scaling применяется к CTM, пагинация
  не меняется (контент может обрезаться — осознанно).
- **Диапазон/accessory/Cancel/PDF**: через CUA подтверждены; диапазон
  2–2 даёт 1 PDF-лист и footer `2 / 5`, Cancel — `panel.done
  success=false` с живым окном, PDF из панели сохраняется.
- **Lifecycle**: закрытие окна при panel блокирует sheet, ⌘W/⌘Q через
  CUA не доставились; закрытие/quit остаётся ручным сценарием.
- **B&W не дубль system Print in Color**: system Color off не меняет
  preview/PDF (`json-systemoff.pdf` цветной), наш B&W даёт чёрный PDF
  и серый preview. System — драйверная ColorMode, наша — контентная
  (syntax off/pure black); оставить, возможно переименовать в
  «Black & white text».
- **Scale to Fit → Destination Paper Size** — это масштабирование вывода
  под destination (B5 PDF 499×709, page count 1, CTM 0.7815), а не
  source paper; layout/пагинация не меняются. Source paper/orientation/
  scale — Page Setup (Letter landscape 150 % → 6 страниц). Оба контрола
  разные; план должен явно различать их в UI/доках.

