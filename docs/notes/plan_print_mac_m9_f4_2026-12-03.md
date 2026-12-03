# План M9: F4 — стоимость полного PDF (mac painter) — СДЕЛАНО 03.12

Результат: 37 страниц Debug PDF за 643 мс (17.4 мс/страница), layout
6.2 мс — F4-оптимизация не требуется.

Дата: 2026-12-03. База: `plan_print_mac_2026-12-03.md` §9 F4,
`audit_plan_print_mac_2026-12-03_2.md` (drawUnit/perf), Q5-отчёт (текст
корректен, группировка run не нужна для извлечения).

## 1. Цель

Измерить полный путь `PrintJob → PrintView → NSPrintOperation →
PDF` на большом документе и решить, нужна ли F4-оптимизация
(группировка одностильных кластеров в run, один проход по спанам).
Ожидание: per-page draw ~8 мс (M4 baseline), полный 38-страничный PDF —
сотни мс; если так, F4 закрывается без изменений painter'а.

## 2. Метод

Новый non-blocking кейс `testFullPDFBaseline` в `test_print_mac.swift`:

- 2000 строк (`row N tail…`), A4 12 pt, `PrintJob` + `PrintView` +
  `NSPrintOperation` с `.save`/`jobSavingURL`, `showsPrintPanel=false`;
- замер `CFAbsoluteTimeGetCurrent` вокруг `run()`; PDFKit:
  `pageCount == job.pageCount`, текст первой/последней страницы и
  footer;
- печать baseline: `pages`, `total ms`, `ms/page`; без strict-бюджета,
  TIMEOUT 120 (кейс в `fast;core`);
- PDF во временном файле, удаляется.

Решение:

- `ms/page < 100` (Debug) → F4 не требуется, painter оставить;
- иначе — отдельный план оптимизации (run-группировка), не в M9.

## 3. Файлы/гейт

`tests/test_print_mac.swift` (+1 кейс), отчёт в `q4_q5`? нет — запись в
`plan_print_mac_2026-12-03.md` §9 F4 и memo. Гейт: `./build.sh Debug` +
`ctest -LE perf` + strict perf; Asan не затрагивается (Swift).
