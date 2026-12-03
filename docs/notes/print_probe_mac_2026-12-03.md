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

## Статус GO/NO-GO

- **Preview есть и вызывает пагинацию** — да (panel-прогон).
- **`NSPrintInfo` операции** — да (`sameObject=false`, view читает
  `current.printInfo`).
- **imageable-посадка** — да; paper-вариант сдвигает контент.
- **Диапазоны** — headless подтверждены; панельный UI — вручную.
- **Смена paper/orientation в панели** — **не подтверждена**; нужен
  ручной прогон (S4), т.к. программная установка не обновляет preview.
- **Accessory/KVO** — код собран, live-проверка вручную (S7).
- **Lifecycle** — закрытие окна при panel заблокировано; нужен ручной
  Cancel/OK + ⌘Q/Close; `didRun` пока не сработал в авто-прогоне.

## Артефакты

- `out/runs/foo4-imageable4/`, `foo4-paper2/`, `wrap-imageable2/`,
  `wrap-range-2-2/`, `wrap-repeat20/`, `wrap-bench2/`, `panel-foo4/`,
  `panel-paper/`, `core-checks/` — `events.jsonl`, PDF, PNG (где снят).
- `app/*.swift`, `app/build.sh`, `app/Info.plist`.

## Дальше

1. Ручные S4–S9/S11: смена paper/orientation, scale, диапазоны, тумблеры,
   Cancel/PDF/повтор, закрытие/⌘Q. Для paper-change можно добавить в
   пробу кнопки/шов, дергающие UI панели, либо проверять лог после ручных
   действий.
2. По результатам S4 решить fallback (если preview не перезапрашивает
   пагинацию).
3. Core-фиксы версии клона и дальнего lex-state — отдельным этапом (чинят
   и win); после них перезапустить `--core-checks` и добавить тесты.
4. Перед M2 убрать debug-события `row.debug`/`cluster.debug` из пробы или
   оставить под флагом `--debug`.
