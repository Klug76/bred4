# Проба M0: пустое окно + печать mac (первый прогон)

Дата: 2026-12-03. План: `plan_print_probe_mac_2026-12-03.md`, аудит:
`audit_plan_print_probe_mac_2026-12-03.md`. Проба живёт в
`~/bred4-probes/print-mac/` (вне git), логи/PDF — в
`~/bred4-probes/print-mac/out/runs/`. Сборка: `app/build.sh` (core →
`libbred4_core.a`, `posix_vmem.c`, `win_edit_glyphs.c`, Swift + `.app`).

## Что уже проверено (автоматически)

| Сценарий | Команда (сокращённо) | Результат |
|---|---|---|
| S1 foo4, imageable | `--asset foo4 --geom=imageable --pdf` | 1 страница, columns 71, rows 49; CTM `(18,41)`, текст начинается в imageable |
| S1 foo4, paper | `--geom=paper` | frame 595×842, CTM `(18,−18)`, текст сдвинут на `(18,20)` pt внутрь листа; в этой геометрии обрезки нет |
| S2 wrap, imageable | `--asset print_wrap_pages --pdf` | **5 страниц**, маркеры A/B, footer `N / 5`, текст на всех страницах |
| Диапазон 2–2 | `--first=2 --last=2` | `rectForPage(2)`/`draw` только стр. 2; PDF 1 лист; footer `2 / 5`; `op.pageRange` = `{1,5}` (полный) |
| Landscape | `--orientation=landscape` | paper 842×595, imageable `(18,18,783,559)`, columns 99, rows 34 |
| Page numbers off + mono | `--no-page-numbers --mono` | 1 страница, footer нет, текст извлекается |
| 101 страница | wrap ×20 | layout **35.8 мс**, полный PDF **2.57 с**, 101 draw |
| LRU A4↔Letter | `--bench` | Letter build 63.5 мс; возврат A4 — **0.09 мс** (hit из snapshot) |
| Панель, preview | `--panel --auto-print` foo4 | preview есть: `knowsPageRange` ×2, затем `rectForPage`/`draw`, повторные draw; всё main |
| Панель, printInfo | там же | `op.printInfo === info` = **false** (фабрика копирует); view читает `current.printInfo` |
| Core version | `--core-checks` | live=1, layout1=1, **layout2=0** — дефект версии воспроизведён |
| Core lex | там же | дальняя стр. 250 первой: 0 comment-спанов; стр. 1: 10; 250 повторно: 0 |

PDFKit: `foo4` извлекается (Cyrillic/CJK/emoji, включая ZWJ/RI — без
гарантии точной последовательности); wrap-страницы и маркеры извлекаются;
footer `N / M` на месте. `NSPrintOperation.run()` headless без
`NSApplication.shared` работает.

## Находки реализации пробы (важны для M2)

1. **`CTFontDrawGlyphs` после `CTLineDraw`.** Если до по-кластерного
   рисования вызвать `CTLineDraw` (уголки/подписи), последующие глифы
   уезжают к правому краю: `CTLineDraw` оставляет text matrix/position.
   В `ProbePainter` помогает `ctx.textMatrix = .identity;
   ctx.textPosition = .zero` перед `CTFontDrawGlyphs`. В будущем
   `CoreTextGrid` это надо либо выставить, либо не смешивать `CTLineDraw`
   и глифы в одном контексте.
2. **Страничная полоса.** AppKit уже транслирует view-координаты в
   страницу (`CTM ty` для page n). В `draw` нельзя вычитать
   `(page−1)·pageH`; нужно **прибавлять** смещение (или рисовать в
   view-координатах). Иначе страницы 2+ пустые (поймано на wrap).
3. **`jobDisposition`/`jobSavingURL` только на `op.printInfo`.** Фабрика
   копирует `NSPrintInfo`; установка на исходной копии после создания
   операции не доходит — `run()` вернул false, PDF не создан.
4. **Парсер `--key=value`** нужен и для флагов; без него `--geom=paper`
   молча оставался `imageable` (поймано сравнением).
5. `NSPrintInfo(dictionary: [:])` даёт margins 0; дефолтные 72/90
   появляются только с `NSApplication`/shared. Проба строит printInfo
   явно и логирует.
6. **`--auto-close` при открытой панели** логируется, но окно не
   закрывается (sheet блокирует close); закрытие/⌘Q надо проверять после
   Cancel/OK. `NSPrintOperation` не имеет `cancel()` — отмена только
   пользователем (или закрытием панели).
7. **Программная смена `op.printInfo.paperSize` при открытой панели** не
   вызвала новый `knowsPageRange`/preview (панель не обновила popup).
   Смена бумаги/ориентации через UI — ручной сценарий; это остаётся
   главным незакрытым GO/NO-GO.

## Панель через CUA (ручной UI)

- **Диапазон 2–2** (`print_wrap_pages`): в панели выбран Range 2–2, PDF из
  панели — **1 лист**, footer `2 / 5` (Page numbers on), `panel.done
  success=true`; `printInfo` first/last = 2/2, `draw` только стр. 2.
- **Accessory**: B&W и Page numbers переключаются, состояния переживают
  повторное открытие панели, `accessory.change` в логе; preview
  перерисовывается.
- **Cancel**: `panel.done success=false`, окно остаётся, повторное Print…
  работает.
- **PDF из панели**: кнопка PDF открывает Save panel; сохранены
  `range22` (1 лист) и `range22-footer` (1 лист, footer `2 / 5`).
- **Dummy_PDF_Printer (установлен автором)**: появляется в списке и
  выбран по умолчанию, `Print` enabled; imageable стал
  `(16.84,16.84,561.32,808.32)`; есть драйверные `Print in Color` и
  Printer Options (Color Matching/Paper Feed). **В самом print panel
  paper size/orientation/scale отсутствуют**: `Destination Paper Size`
  в Paper Handling disabled (A4), orientation/scale controls нет.
- **Page Setup — это и есть место paper/orientation/scale.**
  `NSPageLayout` показывает Format For (Dummy_PDF_Printer), Paper Size
  (A3/A4/A5/B5/Letter/Legal/…), Orientation Portrait/Landscape и
  Scaling. С нашим `printInfo` (margins 0, centering false, pagination
  clip) Page Setup сохранил margins/centering/pagination; после Letter
  landscape + 150 % в print panel стало **6 страниц** (было 5), CTM
  `0.6667` (AppKit применил масштаб 1/1.5), PDF — 6 листов 792×612,
  footer `6 / 6`. Значит, **план ошибочно исключил Page Setup**:
  без него paper/orientation/scale пользователю недоступны.
- **JSON + B&W vs system Print in Color**: на `valid.json` спаны
  собираются (14), preview/PDF цветные. System **Print in Color = off**
  не меняет preview и PDF (`json-systemoff.pdf` остался цветным); наш
  **Black and white** даёт чёрный PDF (`json-bw.pdf`) и серый preview.
  Это разные уровни: system — драйверная ColorMode, наша — контентная
  (syntax off + pure black). **Не дубль**; можно переименовать нашу в
  «Black & white text», чтобы не путать.
- **Scale to Fit + Destination Paper Size**: включение `Scale to fit`
  разрешает Destination Paper Size; B5 даёт PDF **499×709** при том же
  page count 1, CTM `0.7815` — это масштабирование вывода под destination,
  а не source paper: layout/пагинация не меняются. Source paper/
  orientation/scale — по-прежнему Page Setup (Letter landscape 150 %
  дал 6 страниц). Оба контрола разные, оба нужны.
- **N-up**: Pages per Sheet = 2 → preview переключился на `Sheet 1 of 3`;
  AppKit зовёт `rectForPage/draw` для страниц 1–5 **без нового
  `knowsPageRange`**, сам раскладывает по 2 на лист. Stripe-модель
  выдерживает N-up.
- **До установки принтера** (`No Printer Selected`): `Print` был
  disabled, всё то же без media/ориентации.
- **Ad-hoc подпись пробы**: после пересборки .app без `codesign` процесс
  получал SIGKILL (exit 137); в `build.sh` добавлен
  `codesign --force --deep --sign -`. Это только про пробу, не про
  bred4.
- **Bonjour-попытка без sudo**: `/usr/bin/ippeveprinter -p 8631 -F
  application/pdf ...` запускается и анонсирует
  `ipp://mac-mini-gladiators.local.:8631/ipp/print`, но панель печати
  по-прежнему показывает только `No Printer Selected`, `Add Printer…`,
  `Printers & Scanners Settings…` — неавторизованный Bonjour-принтер в
  список печати не попадает. Без `lpadmin` (sudo) очередь не создать;
  S4/S5 остаются незакрытыми. Процесс остановлен, очередь не добавлялась.
- **`options.remove(.showsPrintSelection)`**: в пробе опция удалена, но
  радио **Selection** в Pages осталось и кликабельно; на 1-страничном
  документе выбор Selection всё равно напечатал полную страницу. Плану
  нельзя рассчитывать на скрытие этим вызовом — проверить/принять.
- **Lifecycle**: `performClose` при открытой панели игнорируется (sheet);
  ⌘W/⌘Q через CUA в этом окружении не доставились (фокус), поэтому
  закрытие/quit остаётся ручным сценарием. `NSPrintOperation.cancel()`
  отсутствует — отмена только кнопкой панели.

## Ответ на сторонний аудит (2026-12-03)

**Исправлено.** Q7 — core: клон наследует `content_version` источника
(`brd_print.c`), регресс `test_brd_print/RelayoutKeepsSourceVersion`
(21/21); `--core-checks` теперь live=1/layout1=1/layout2=1. В пробе: F2
(scale убран из ключа layout), F3 (страница из `currentPage`/midY
dirtyRect), F5 (один источник стиля через `pageSpans(page:mono:)`), F7
(проверка `isValidJSONObject`), Q1 (label “Print syntax colors”,
checked = цвет), F1 (`normalizePrintInfo` на printInfo операции:
margins 0/centering false/pagination clip). Q3 — добавлен лог
`panel.options.contains(.showsPrintSelection)`.

**Открыто.** Q4 (матрица scale×N-up×range), Q5 (PDF-текст под Scale to
Fit), Q6 (lex-state дальней страницы), Q9 (lifecycle `.terminateLater`),
Q10 (реальный принтер), F4 (группировка run/спанов), F6 (слои сборки).
Аудит также подтвердил: Q2 (Page Setup как source, Destination Paper как
постобработка), Q8 (cellBase/textMatrix), Q11 (не мутировать shared).

## Crash 14:53–14:54 — не логика пробы

Диалог «Probe quit unexpectedly» относится к `SIGKILL (Code Signature
Invalid)` (DiagnosticReports `Probe-2026-12-03-145358/145411/145414.ips`,
`Taskgated Invalid Signature`): после пересборки бинарь копировался в
`.app` без повторной ad-hoc подписи. Это артефакт сборки пробы, не
падение print-кода. В `build.sh` добавлен
`codesign --force --deep --sign -`; после этого `--core-checks` и
Page Setup/Print прогоны проходят. Если диалог ещё висит — `Ignore`.

## Статус GO/NO-GO

- **Preview есть и вызывает пагинацию** — да (panel-прогон).
- **`NSPrintInfo` операции** — да (`sameObject=false`, view читает
  `current.printInfo`).
- **imageable-посадка** — да; paper-вариант сдвигает контент.
- **Диапазоны** — да: headless и панельный UI (2–2 → 1 лист, footer
  `2 / 5`, `draw` только стр. 2).
- **Paper/orientation/scale** — они **не в print panel**, а в
  `NSPageLayout` (Page Setup): с Dummy_PDF_Printer доступны Paper Size,
  Orientation и Scaling; после Letter landscape 150 % print panel дал
  6 страниц, CTM `0.6667`, PDF 792×612 с footer `6 / 6`. План должен
  добавить `File → Page Setup…` (или отказаться от этих контролов);
  текущее «Page Setup не добавлять» несовместимо с parity.
  В print panel только N-up 2 (3 sheet'а, draw страниц 1–5 без нового
  `knowsPageRange`).
- **Accessory/KVO** — да: переключения B&W/Page numbers меняют состояние
  и перерисовывают preview; состояния переживают переоткрытие панели.
- **Lifecycle** — Cancel да (`panel.done success=false`, окно живёт,
  повторный Print работает); закрытие окна при panel блокируется sheet,
  ⌘Q/⌘W через CUA не доставились — остаётся ручным сценарием.

## Артефакты

- `out/runs/foo4-imageable4/`, `foo4-paper2/`, `wrap-imageable2/`,
  `wrap-range-2-2/`, `wrap-repeat20/`, `wrap-bench2/`, `panel-foo4/`,
  `panel-paper/`, `panel-cua/`, `panel-selection/`, `panel-dummy-pdf/`,
  `panel-bonjour/`, `panel-pagesetup4/`, `core-checks/` —
  `events.jsonl`, PDF, PNG (где снят); PDF из панели сохранены в
  `~/Documents/bred4-print-probe-cua-*.pdf`.
- `app/*.swift`, `app/build.sh`, `app/Info.plist`.

## Дальше

1. S4/S5 (paper/orientation/scale) — только на машине с настроенным
   принтером: панель без принтера не даёт этих контролов. S6–S8 (диапазон,
   тумблеры, Cancel/PDF/повтор) пройдены через CUA; S11 (PDF-корпус) —
   headless; остаётся ручное закрытие/⌘Q (S9).
2. По результатам S4 решить fallback (если preview не перезапрашивает
   пагинацию).
3. Core-фиксы версии клона и дальнего lex-state — отдельным этапом (чинят
   и win); после них перезапустить `--core-checks` и добавить тесты.
4. Перед M2 убрать debug-события `row.debug`/`cluster.debug` из пробы или
   оставить под флагом `--debug`.
