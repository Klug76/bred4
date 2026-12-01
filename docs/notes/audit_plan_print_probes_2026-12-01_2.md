# Аудит плана печати №2 — macOS и архитектура

Дата: 2026-12-01. Объект: `plan_print_probes_2026-12-01.md` v2,
`printing-macos-tty.md`, `win_print.md`, текущая структура
`src/core`, `src/platform/win32/render`, `src/platform/mac`.
Базовые аудиты: `audit_plan_print_probes_2026-12-01.md` и его дополнение.
Метод: статический разбор плана и архитектуры, сверка с реальными
Swift/C-слоями mac и Win32. Пробы и production-код не запускались.

**Вердикт.** План v2 заметно лучше: mac больше не «неизвестная платформа»,
page provider и отказ от полей выглядят правильно, Windows A честно назван
исключением. Но план ещё описывает печать слишком «Windows-центрично»:
общий контракт печати не зафиксирован на уровне core/C-ABI, mac-срез
интеграции отсутствует, `PrintOptions` смешивает стиль печати и настройки
задания, а у Windows B не зафиксированы потоки/время жизни объектов. Это
ровно те места, где позже появится дублирование и расхождение между
платформами.

## Что стало лучше после v2

- mac/tty больше не «где-то потом»: mac описан через системный preview и
  `NSPrintOperation`, tty — честно отложен в backlog.
- Отказ от пользовательских полей и Page Setup упростил модель: content
  rect строится из `ImageableRect`, а не из Ui-настроек.
- A4 по умолчанию и footer-полоса зафиксированы как layout-решения, а не
  как UI-опции.
- `Print Preview` в WinRT-варианте честно назван алиасом системного UI, а
  не «ещё одним окном».
- Появилась идея общего page provider вместо перегруженного
  `IPrintBackend` из ранних заметок.

## P1 — закрыть до/во время Probe A/B

1. **Общий контракт печати не зафиксирован как C-ABI.** В плане есть
   концепты `brd_print`, `PageMetrics`, page provider и `PrintOptions`, но
   нет уровня API. Для mac это критично: Swift-линия уже работает с core
   через `Bred4Core` (`src/platform/mac/bridging/bred4core.h`), и печать
   должна попадать туда тем же способом, а не через второй мост.
   Рекомендация: зафиксировать в core минимальный контракт, например
   `BrdPrintGeom {columns, rows_per_page, tab_size}`,
   `BrdPrintLayout` + `brd_print_layout_create/destroy/page_count/
   page_rows(...)`, и отдельный `BrdPrintStyle {monochrome,
   page_numbers}`. Без этого mac-интеграция неизбежно начнёт изобретать
   свой layout.
2. **`PrintOptions` смешивает стиль печати и настройки задания.** В плане
   `PrintOptions` содержит одновременно `monochrome`, `page_numbers`, шрифт
   и default A4. Но monochrome/page numbers — персистентный стиль, а
   paper/orientation/range/copies — настройки задания, которые системный UI
   может менять на каждом прогоне. Рекомендация: разделить на
   `BrdPrintStyle` (персистентный) и `BrdPrintJobSettings` (на задание).
   Тогда `settings.ini`/mac SettingsStore/store tty хранят стиль, а
   системные диалоги — job settings, без ложной унификации.
3. **Mac-срез интеграции отсутствует.** В плане есть A5 для Windows
   (command-list target + print mode на реальном renderer), но нет
   аналогичного mac-среза. При этом mac уже имеет почти всё нужное:
   `RowSource.swift` тянет кластеры через `brd_grid_ensure_map*` и
   `win_edit_glyphs_build`, `GridMetrics.swift` даёт cell/line метрики,
   `RowPainter.swift` рисует row-контент в CGContext. Для печати не нужен
   новый glyph engine — нужен отдельный print painter/página target,
   переиспользующий `RowSource` и те же правила клеток. Рекомендация:
   добавить mac-интеграционный срез в план как обязательный этап handoff,
   а не «потом».
4. **`RowPainter` — screen-ориентированный.** Он знает selection, caret,
   crosshair, find highlights, gutter и diagnostics. Печатный painter
   должен использовать те же row-данные и, возможно, часть draw-функций,
   но не весь экранный pipeline. Лучше заранее зафиксировать split:
   row-level painter (glyphs/клетки) + screen decorations + print
   decorations. Иначе на mac появится второй painter или «флаги не рисовать
   caret/gutter» внутри общего кода.
5. **macOS print callbacks не уточнены.** `NSView`-печать — это не только
   «knowsPageRange/rectForPage/drawRect»: важно, что `knowsPageRange:`
   возвращает 1-based `NSRange`, `rectForPage:` тоже 1-based, координаты
   `NSView` могут быть flipped/non-flipped, а `NSPrintInfo.
   imageablePageBounds` даны в points и зависят от ориентации. План v2
   говорит про imageable/A4, но не фиксирует mapping этих значений в
   PageMetrics. Рекомендация: добавить mac-подсистему в план как отдельный
   контракт: Swift-адаптер переводит `NSPrintInfo`/`NSView` в общие
   `PageMetrics` и вызывает page provider.
6. **A4 на mac не получится «просто поставить».** `NSPrintInfo` по умолчанию
   берёт paper size из локали/принтера, и это может быть Letter. Если
   сохранённого пользовательского выбора нет, приложение должно явно
   выставить A4. Нужно описать precedence явно: сохранённый выбор >
   явный выбор в системном UI > A4; и проверить, что `imageablePageBounds`
   корректно пересчитывается после смены paper/orientation.
7. **Windows B: threading/lifetime не зафиксированы.** `PrintTaskRequested`
   должен вернуть source быстро; на больших документах это возможно только
   через precompute/deferral. `OptionChanged` и preview callbacks могут
   приходить не с UI-потока; command list и `ID2D1PrintControl` должны
   жить на одном D2D device; `IPrintDocumentSource`/
   `IPrintDocumentPageSource`/`IPrintPreviewPageCollection` должны жить
   дольше UI-колбэков. План говорит «модель до кода», но не перечисляет
   эти требования. Рекомендация: сделать их явными чек-листом B1/B3.
8. **Page range стоит сделать общим типом.** Windows `PrintDlgEx`/WinRT
   page ranges и mac `NSPrintInfo` page range выглядят по-разному, но
   семантика одна: список 1-based inclusive диапазонов + «all». Рекомендация:
   общий `BrdPrintRange`/`BrdPrintPageRange` в core/опциях, платформа
   конвертирует UI-представление. Это же снимет вопрос «N — абсолютный,
   M — общий page count» на всех платформах.
9. **Настройки печати описаны только как `settings.ini [print]`.** Для
   Windows это верно, для mac это не storage. Лучше зафиксировать: стиль
   печати (`BrdPrintStyle`) хранится платформенным settings store
   (`settings.ini` на Windows, `SettingsStore`/UserDefaults на mac), а
   job settings не персистятся как «печатные поля», если системный UI их
   меняет. Иначе mac-линия получит искусственную зависимость от ini.
10. **Нет правила для документа во время системного print UI.** План
    предполагает precompute и стабильный layout, но не говорит, что делать,
    если системный UI не модален или пользователь как-то меняет документ.
    Нужен явный контракт: print job работает на фиксированном snapshot/фон;
    правки во время print UI либо невозможны (модальный UI), либо job
    отменяется/пересобирается. Это же закрывает вопрос инвалидации кэша
    layout.
11. **Поведение при отключённой подсветке не определено.** `monochrome=on`
    очевидно даёт чёрный текст. Но если пользователь отключил syntax
    highlighting в документе, а B&W выключен, печать должна быть plain
    black, а не «цветная палитра без подсветки». Нужно записать.
12. **Пустой документ и page count не определены.** Логическая пустая
    строка в `BrdDoc` существует; нужно решить, печатается ли одна пустая
    страница или печать запрещена, и как это выглядит в preview/page range.
    Мелочь, но она всплывёт в первом же тесте.

## P2 — уточнить по ходу проб

13. **Windows B: `PrintTaskOptions` нужно настраивать до показа UI.** A4
    (`PrintMediaSize.IsoA4`, если поддерживается), orientation и
    `DisplayedOptions` лучше выставлять до открытия системного окна; иначе
    пользователь увидит printer default, а не A4. Это стоит добавить в B1/B2.
14. **Windows B: `PageRangeOptions.Allow*`.** Для page range мало
    `CustomPageRanges`: нужно проверить/выставить `AllowAllPages`,
    `AllowPageRange`, `AllowCustomPages` и поведение, когда диапазон не
    поддерживается принтером. Иначе range-UI может молча отсутствовать.
15. **Windows B: driver color mode и app-level B&W.** Пользователь может
    выключить app-level B&W, а драйвер поставить grayscale. Нужно
    зафиксировать, что app-level monochrome управляет только нашей палитрой;
    при желании можно синхронно выставлять `PrintColorMode`, но это
    отдельное поведение, а не скрытая зависимость.
16. **Windows B: preview DPI и DXGI surface.** `DrawPage` ожидает
    `IDXGISurface`; нужно проверить формат (B8G8R8A8), DPI preview,
    переиспользование surface и поведение при изменении preview size.
    Это стоит добавить в B3.
17. **Windows B: `PrintTask` completion/cleanup.** Нужен явный cleanup
    command lists, preview target, source и print control после
    `Completed`/`Abandoned`; иначе будут утечки COM-объектов только в
    WinRT-ветке.
18. **Mac: `NSPrintInfo` и `jobDisposition`.** Системный «Save as PDF» —
    это disposition/save-поток вокруг `NSPrintOperation`. Для симметрии с
    Windows PDF-принтером нужно проверить, что text layer сохраняется и
    что B&W/page numbers применяются к PDF так же, как к бумаге.
19. **Mac: print panel accessory и обновление preview.** Если B&W/page
    numbers делать accessory view, надо проверить, что их изменение реально
    обновляет системный preview. Если нет — pre-print диалог надёжнее.
    Это и есть открытый вопрос плана, но его стоит проверить именно в
    терминах AppKit, а не абстрактно.
20. **Mac: page range и absolute page numbers.** Как и на Windows, нужно
    проверить, что выбранный диапазон не ломает «N / M» и что `NSPrintInfo`
    не переупорядочивает страницы. Это должно попасть в mac-приёмку.
21. **Mac: document name/job title.** `NSPrintOperation` и Windows package
    target принимают job name; нужно единое правило: имя файла или
    «Untitled». Мелочь, но она видна пользователю в системном UI.
22. **Mac: системный UI и модальность.** Нужно проверить, блокирует ли
    print panel правки документа. Если нет — тот же контракт snapshot/
    отмены, что и для Windows B (см. P1-10).
23. **Тестовая матрица должна включать mac-specific кейсы.** Помимо общей
    матрицы: A4/Letter, landscape, imageable bounds, B&W accessory/pre-print,
    page range, PDF text layer, отсутствие caret/selection/gutter.
24. **tty не должен влиять на core API.** `libcups` и pager — tty-слой.
    Если core API вдруг проектируется «удобно для CUPS», это будет
    преждевременная абстракция. Лучше проектировать от Windows/mac и
    оставить tty consumer'ом.

## Архитектурные улучшения, которые стоит зафиксировать

- **Слои печати:** core layout (`brd_print`, `BrdPrintStyle`,
  `BrdPrintRange`) → platform page painter (Win32 command list, mac
  CGContext/CoreText, tty pager) → platform print frontend (WinRT UI/
  PrintDlgEx+preview, NSPrintOperation, CUPS). Это соответствует текущей
  архитектуре проекта и не создаёт нового «print backend god-object».
- **Mac reuse:** печатный painter должен опираться на `RowSource` +
  `GridMetrics`, а не на новый layout-движок. Это тот же принцип, что и
  Windows A5: «один источник глифов».
- **Windows A5 и mac print slice — симметричные этапы.** Если A5 есть, а
  mac-среза нет, мы узнаем, что WinRT UI работает, но не узнаем, что
  печать вообще переносима.
- **Settings split:** `BrdPrintStyle` персистентен, `BrdPrintJobSettings` —
  на задание. Это уберёт будущий спор «как хранить orientation в ini».
- **Core не знает fonts/printer:** он получает columns/rows_per_page и
  tab_size. Font/metrics/imageable — platform. Это уже почти в плане, но
  стоит записать как явное правило.

## Рекомендации

1. Обновить план v2 → v3: добавить core-контракт печати, split
   `BrdPrintStyle`/`BrdPrintJobSettings`, mac print slice, threading/
   lifetime чек-лист Windows B, `BrdPrintRange`, контракт snapshot правок.
2. Probe A можно начинать после фиксации core-контракта и split options;
   Probe B — после threading/lifetime чек-листа.
3. mac handoff не начинать без mac print slice в плане; иначе он сведётся к
   «NSView как-то рисует», и мы получим второй layout.
4. В критерии выбора frontend добавить пункт «печать переносима на mac без
   второго layout/glyph engine».
5. Production-документы по-прежнему не трогать до выбора frontend.
