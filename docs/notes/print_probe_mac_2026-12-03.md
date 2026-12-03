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
- **Принтер не выбран** (`No Printer Selected`): `Print` кнопка disabled,
  «Destination Paper Size» в Paper Handling disabled (A4), controls
  orientation/scale отсутствуют. **S4 (paper/orientation) и S5 (scale)
  на этой машине не проверить**; нужен настроенный принтер или отдельная
  проба с `NSPrintInfo` (программная смена paper preview не обновляет).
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

## Статус GO/NO-GO

- **Preview есть и вызывает пагинацию** — да (panel-прогон).
- **`NSPrintInfo` операции** — да (`sameObject=false`, view читает
  `current.printInfo`).
- **imageable-посадка** — да; paper-вариант сдвигает контент.
- **Диапазоны** — да: headless и панельный UI (2–2 → 1 лист, footer
  `2 / 5`, `draw` только стр. 2).
- **Смена paper/orientation в панели** — **не проверена**: на машине
  `No Printer Selected`, в Paper Handling поле Destination Paper Size
  disabled, orientation/scale controls отсутствуют; нужен настроенный
  принтер.
- **Accessory/KVO** — да: переключения B&W/Page numbers меняют состояние
  и перерисовывают preview; состояния переживают переоткрытие панели.
- **Lifecycle** — Cancel да (`panel.done success=false`, окно живёт,
  повторный Print работает); закрытие окна при panel блокируется sheet,
  ⌘Q/⌘W через CUA не доставились — остаётся ручным сценарием.

## Артефакты

- `out/runs/foo4-imageable4/`, `foo4-paper2/`, `wrap-imageable2/`,
  `wrap-range-2-2/`, `wrap-repeat20/`, `wrap-bench2/`, `panel-foo4/`,
  `panel-paper/`, `panel-cua/`, `panel-selection/`, `core-checks/` —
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
