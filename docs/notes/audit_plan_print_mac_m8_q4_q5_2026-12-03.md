# Аудит плана M8 (Q4/Q5 GUI-матрица)

Дата: 2026-12-03. Объект: `plan_print_mac_m8_q4_q5_2026-12-03.md`.
Проверено по SDK (`NSPrintInfo.h`), M0-отчёту, коду M3 и headless-пробе
N-up/scaling.

## Вердикт

**GO.** Матрица корректна и закрывает Q4/Q5 в объёме, доступном на
Dummy_PDF_Printer; реальный принтер (Q10) остаётся. Нужно разрешение на
запуск app.

## Проверено

- SDK: `NSPrintInfo.AttributeKey.pagesAcross/.pagesDown` (бывшие
  `NSPrintPagesAcross/Down`), `scalingFactor`; typecheck проходит.
  Headless `run()` эти ключи игнорирует (проба 03.12: draws/PDF не
  меняются), поэтому только панель/Page Setup.
- M0: N-up 2 — `Sheet 1 of 3`, draw страниц 1–5 без нового
  `knowsPageRange`; scale 150 % — CTM `0.6667`, page count меняется;
  Scale to Fit B5 — PDF 499×709, page count не меняется, `pdftotext`
  терял тело.
- Наш `PrintView.draw` рисует полосы по `dirtyRect`; AppKit для N-up
  масштабирует/раскладывает листы сам. Ожидаем: на листе N-up два
  вызова draw (по странице) или один широкий dirtyRect — цикл по
  пересечённым полосам покрывает оба случая.
- Footer: `PrintPainter` считает `page/totalPages` из layout, не из
  листа; под N-up footer остаётся абсолютным (`2 / 10`), это и
  проверяем.
- `PrintController` не персистит Page Setup; на новом запуске —
  системные A4/portrait. Кейсы 1–2 не трогают Page Setup; кейс 3
  ставит 150 %; кейс 4 добавляет N-up; кейс 5 требует вернуть 100 % и
  portrait, затем Scale to Fit B5 (иначе масштабы сложатся).
- Range 99–99: AppKit alert + `run() == false`; в автотест не входит,
  в GUI-матрице — только зафиксировать.

## Риски и меры

| Риск | Мера |
|---|---|
| N-up popup недоступен/AX не виден | раскрыть `Layout` disclosure, наблюдать элементы после клика |
| Destination Paper disabled | сначала включить `Scale to fit` в Paper Handling |
| Page Setup 150 остаётся для следующих кейсов | порядок кейсов + возврат 100 %/portrait |
| PDFKit/ToUnicode под scale | отдельная Swift-проба `PDFDocument.string`, сравнить с `pdftotext` |
| CUA-индексы после раскрытия секций | наблюдать заново перед каждым кликом/вводом |
| Сохранение PDF в repo docs | сохранять в `~/Downloads` или temp, удалить после |

## Ожидаемые результаты

- Q4: таблица «настройки → листы/draw/PDF/page count/footer»; если
  footer или page count расходятся — дефект, отдельный фикс.
- Q5: PDFKit-текст под Scale to Fit: если тело извлекается — Q5
  закрыт как ограничение `pdftotext`; если нет — записать в F4
  (группировка run) и не менять painter в этом этапе.
