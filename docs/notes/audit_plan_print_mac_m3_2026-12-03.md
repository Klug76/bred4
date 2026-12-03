# Аудит плана M3 (mac print frontend)

Дата: 2026-12-03. Объект: `plan_print_mac_m3_2026-12-03.md`. Проверено по
коду `src/platform/mac/**`, `src/core/brd_print*`, win-прецеденту
(`win_print.cpp`, `win_main.c`, `win_d2d_print.cpp`), заголовкам SDK и
`swiftc -typecheck` пробе (AppKit + PDFKit: `knowsPageRange`,
`rectForPage`, `NSPrintInfo` margins/pagination/job keys,
`NSPrintOperation.current?.printInfo`, `printPanel`,
`NSPageLayout.runModal(with:) -> Int`, accessory protocol).

## Вердикт

**GO с обязательными правками.** Архитектура плана совпадает с
M0-фактами; критические места — время жизни `sourceDoc` в `PrintJob`,
источник `NSPrintInfo` у view (view создаётся раньше операции) и
teardown при закрытии сессии. Остальное — уточнения реализации.

## Критичные

### 1. `PrintJob.sourceDoc` должен стать optional

`PrintJob` держит `UnsafeMutablePointer<BrdDoc>` живой сессии. Первый
layout читает doc, последующие — клон. Но если сессия закрывается
(`install`/`closeSession`/⌘Q) до первого успешного layout'а или между
`update`, указатель уже мёртв. Правка: `var sourceDoc: ...?`; после
первого успешного `brd_print_layout_create` — `sourceDoc = nil`;
`update` с `sourceDoc == nil` и без base layout возвращает false (не
разыменовывает). `tabSize` и `snapshotVersion` снимаются в init.

### 2. View создаётся до операции — fallback info надо заменить

`NSPrintOperation(view:printInfo:)` требует view, поэтому view
инициализируется info-копией, а не `operation.printInfo`. План верен,
что view читает `NSPrintOperation.current?.printInfo`, но в
`knowsPageRange`/`rectForPage`/`draw` вне run (offscreen-тест) current
nil. Правка: `PrintView.fallbackInfo` — `var`, контроллер после создания
операции ставит `view.fallbackInfo = operation.printInfo` (объект
операции, не копия) и делает `job.update` по нему. Тест view-контракта
использует явный fallback.

### 3. Teardown при закрытии сессии

`abort()` не может освободить `PrintView`/`PrintJob`, пока операция
жива: AppKit может вызвать `draw` после закрытия окна/сессии. Правка:
`abort()` только ставит флаг и пишет лог; память освобождает
`printOperationDidRun`. Если callback не придёт (Q9, sheet заблокировал
close), утечка до выхода процесса — известное ограничение M3, M4
закрывает lifecycle. `PrintController` не должен читать `session.doc`
после abort: painter читает только layout, `jobTitle`/`displayName`
захвачены строкой.

### 4. `sync()` и frame

`sync()` вызывается из `knowsPageRange`, `rectForPage`, `draw`.
Обновлять `frame.size` только при смене `(imgW,imgH,pageCount)`;
`pageCount == 0` не должен давать frame высотой 0 — контроллер вообще
не создаёт операцию, а view defensive ставит одну полосу. M0 подтвердил,
что AppKit перезапрашивает `knowsPageRange`/`rectForPage` после смены
бумаги; frame менять внутри этих колбэков допустимо.

### 5. draw по dirtyRect должен покрывать все пересечённые полосы

N-up/большой dirtyRect может накрыть несколько страничных полос.
Рисовать циклом `floor(minY/pageH)+1 ... ceil(maxY/pageH)`, каждую со
своим `translate`, а не только страницу из `minY`. Пустой/внешний
dirtyRect — no-op.

## Серьёзные

### 6. `GridMetrics` кэшировать

`sync` сейчас создаёт CTFont/метрики на каждый вызов (панель зовёт
колбэки многократно). Кэш в `PrintView` по `(fontName, fontPt,
PrintPageGeometry.units)`; `PrintPainter` уже принимает готовые метрики
внутри page context — передавать их же, не пересоздавать на страницу.

### 7. Accessory closure — weak self

Панель ретенсит accessory; closure `onChange` не должен ретенсить
`PrintController`/`PrintView`/`PrintJob` (цикл до освобождения панели).
`onChange = { [weak self] style in self?.applyStyle(style) }`;
`applyStyle` берёт `active` и обновляет style/`needsDisplay`/settings.

### 8. Persist toggles — сразу, как win

Win `print_style_persist` пишет `[print]` на каждое изменение
(`win_main.c`), Cancel панели сохранённые тумблеры не откатывает.
План это повторяет — подтверждено, менять не надо. Тест roundtrip
`[print]` обязателен.

### 9. Page Setup: re-normalize после runModal

`NSPageLayout` меняет paper/orientation/scale; margins/centering/
pagination в пробе сохранились, но после `runModal` defensive
переставить margins 0, centering false, `.clip` обе оси — иначе
будущая версия панели/системы может сдвинуть rect. `runModal` возвращает
`Int` (не `NSApplication.ModalResponse`) — лог по Int.

### 10. `PrintJob.update` и LRU

Ключ `(Int(imgW), Int(imgH))` в юнитах s=4; base layout не эвиктится,
LRU(2) — текущая+предыдущая. Возврат к геометрии после двух смен
пересобирает из base — корректно. `scalingFactor` в ключ не входит.
Ошибка layout (OOM) оставляет прежний layout и возвращает false; view
рисует прежнюю геометрию, контроллер логирует ERROR один раз.

### 11. Версия снапшота

`snapshotVersion` сравнивается только с живым doc, INFO при
расхождении; layout-версии не сравниваются и layout не уничтожается
(Q7). Relayout из клона наследует версию источника (core-фикс M2).

### 12. e2e PDF

Без `NSApplication.shared`/`NSApp.` (hermetic). Явный `NSPrintInfo`:
paper, margins 0, centering off, `.clip`, `.save` +
`AttributeKey.jobSavingURL`; `showsPrintPanel/showsProgressPanel=false`;
`run()`. PDFKit: `pageCount`, `string`. Диапазон — через
`dictionary()[.firstPage/.lastPage]` до `run()`; `pageRange` readonly не
использовать. M0 уже доказал, что этот путь создаёт PDF без NSApp и
PDFKit извлекает смешанный текст.

## Средние и мелкие

- **Меню:** `Page Setup…` ⇧⌘P, `Print…` ⌘P; validate: Page Setup —
  `session != nil && !printActive`, Print — `brd_doc_has_text(doc) &&
  !printActive` (binary печатается как текст, win parity).
- **abort-хук:** `AppController.install` и `closeSession` — до
  `session.close()`; повторный вызов идемпотентен.
- **`pageSetupInfo`:** `NSPrintInfo.shared.copy() as! NSPrintInfo`;
  shared не мутируется; Print — на новой копии pageSetupInfo.
- **Accessory:** `@objc dynamic` свойства, KVO key paths
  `["monochrome","pageNumbers"]`; `localizedSummaryItems` —
  `[[NSPrintPanel.AccessorySummaryKey: String]]` (современные имена,
  typecheck прошёл).
- **SettingsStore:** `printMonochrome = true`, `printPageNumbers =
  true`; ключи `print_monochrome`/`print_page_numbers`, секция `[print]`;
  load не через prefix (точные имена).
- **CMake:** `PrintJob.swift`/`PrintView.swift` — в app и test sources;
  `PrintController.swift`/`PrintAccessoryController.swift` — только app
  (тестам не нужны окна/панели); `test_print_mac` уже в
  `bred4_add_test_mac`.
- **fs_policy_mac:** `PrintController` не использует FileManager/Data/
  NSOpenPanel/NSSavePanel; PDF пишет только тест через AppKit URL.
- **`PrintPainter`:** `job.layout` может быть nil — view рисует пустую
  страницу; контроллер такой layout не создаёт.
- **Пагинация при смене бумаги в preview:** job пересобирает layout из
  base-клона; `pageCount`/frame обновляются в `sync`; M0 подтвердил
  порядок вызовов.
- **Логи:** `print: start pages=... geometry=... ms=...`, `print:
  relayout ...`, `print: done success=...`, `print: abort requested`,
  `print: page setup <int>`; без ERROR на Cancel.

## Проверено по коду/SDK

- `NSView.knowsPageRange(_:)`/`rectForPage(_:)`/`draw(_:)` — сигнатуры
  Swift приняты typecheck.
- `NSPrintInfo`: margins, `isHorizontally/VerticallyCentered`,
  `horizontal/verticalPagination = .clip`, `jobDisposition = .save`,
  `dictionary()[.jobSavingURL/.firstPage/.lastPage]`, `copy()`,
  `paperSize`, `imageablePageBounds`, `scalingFactor`, `orientation` —
  typecheck без ошибок.
- `NSPrintOperation`: `view:printInfo:`, `current?.printInfo`,
  `printPanel`, `canSpawnSeparateThread`, `showsPrintPanel`,
  `showsProgressPanel`, `jobTitle`, `pageRange`, `runModal(for:...)`,
  `run()` — typecheck.
- `NSPrintPanel`: `options.remove(.showsPrintSelection)`,
  `addAccessoryController`, `AccessorySummaryKey.itemName/
  .itemDescription` — typecheck; M0: опция radio не скрывает.
- `NSPageLayout.runModal(with:) -> Int`.
- `NSPrintPanelAccessorizing` в Swift: `localizedSummaryItems()`,
  `keyPathsForValuesAffectingPreview()` — typecheck.
- Win: `print_style_persist` сохраняет оба ключа на изменение;
  `win_print_session_abort` вызывается на замене doc — mac повторяет
  `abort()`.
- M0: preview перерисовывается при смене accessory; `operation.printInfo
  !== info`; диапазон 2–2 даёт один PDF-лист и draw только страницы 2;
  N-up draw страниц 1–5 без нового `knowsPageRange`.

## Правки плана перед реализацией

1. `PrintJob.sourceDoc` — optional, nil после первого layout (§1).
2. `PrintView.fallbackInfo` — var; контроллер ставит
   `operation.printInfo` после создания операции (§2).
3. `abort()` — только флаг/лог, teardown в didRun (§3).
4. draw — цикл по всем полосам dirtyRect (§5).
5. Кэш `GridMetrics` в view, передача в painter (§6).
6. Accessory closure `[weak self]` (§7).
7. Page Setup — re-normalize + лог Int (§9).
