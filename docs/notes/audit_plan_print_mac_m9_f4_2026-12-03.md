# Аудит плана M9 (F4 PDF baseline)

Дата: 2026-12-03. Объект: `plan_print_mac_m9_f4_2026-12-03.md`.
Проверено по `test_print_mac.swift`, M4-baseline, M0 PDF-пробе.

## Вердикт

**GO.** Измерение корректно и не требует новых API; F4 закрывается
данными. Риск — только время Debug-PDF на 2000 строк, TIMEOUT 120
покрывает.

## Проверено

- `runPDF` в тесте уже делает `PrintJob → PrintView → NSPrintOperation
  → PDF`; новый кейс дублирует setup с таймером (или расширяет
  `runPDF` возвратом ms). PDFKit-проверка pageCount/текста — как в M3.
- M4 baseline: 2000 строк → 38 страниц, layout 6.2 мс, last page draw
  8.2 мс; полный PDF ожидается порядка 0.3–1 с Debug.
- 2000 строк текста ≈ 60 КБ; PDF страницы 38; `job.pageCount` после
  trim хвоста = 38.
- `NSPrintOperation.run()` без панели уже используется в
  `testE2EPDF`/`testE2ERange`; `.save` + `jobSavingURL` работает.
- Текст первой страницы `row 0 …`, последней — `row 1999 …`; PDFKit
  `string` содержит оба маркера (M8 PDFKit-проба).
- Тест добавляется в `main()` до `MacTest.finish()`; `bred4_add_test_mac`
  даёт `fast;core`, TIMEOUT 120; Asan Swift не собирает.

## Уточнения

1. Мерять `run()` (не только draw); отдельно печатать `layout ms` из
   `PrintJob.onRelayout`.
2. Проверять `pdf.pageCount == job.pageCount`, а не фиксированные 38
   (геометрия машины может дать другое число).
3. PDFKit-текст: `row 0` и `row 1999` (последняя строка) — если PDF
   обрезал хвост, тест поймает.
4. Не добавлять strict-бюджет; M9 только baseline/decision.
