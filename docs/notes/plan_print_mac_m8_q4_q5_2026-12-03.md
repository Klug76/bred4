# План M8: Q4/Q5 — матрица N-up × scale × range, PDF-текст

Дата: 2026-12-03. База: `plan_print_mac_2026-12-03.md` §9 (Q4/Q5),
`print_probe_mac_2026-12-03.md`, M2–M7 в дереве. Реализация — GUI-проба
на этой машине (нужно разрешение на запуск app).

## 1. Цель

Закрыть два открытых вопроса mac-печати:

- **Q4** — матрица `scale × N-up × range`: сколько листов/вызовов draw,
  какие страницы попадают на лист, footer абсолютный, нет ли рассинхрона
  панели и painter'а.
- **Q5** — PDF-текст под `Scale to Fit → Destination Paper Size`:
  `pdftotext` в M0 терял тело на B5; проверить PDFKit/ToUnicode и решить,
  нужна ли группировка run (F4).

## 2. Факты M0, на которые опираемся

- N-up 2: preview `Sheet 1 of 3`, AppKit зовёт `rectForPage`/`draw` для
  страниц 1–5 без нового `knowsPageRange`; stripe-модель выдерживает.
- Page Setup Letter landscape 150 %: 6 страниц (было 5), CTM `0.6667`,
  PDF 792×612, footer `6 / 6`.
- Scale to Fit → B5: PDF 499×709, page count 1, CTM `0.7815`;
  `pdftotext` потерял тело.
- Headless `NSPrintOperation.run()` игнорирует `pagesAcross/pagesDown` и
  `scalingFactor` (проба 03.12) — матрицу можно снять только через
  панель/Page Setup.

## 3. Матрица (GUI, Dummy_PDF_Printer, `print_wrap_pages.txt`, 10 стр.)

| # | Настройки | Ожидание/проверка |
|---|---|---|
| 1 | N-up 2, All | 5 листов; draw 1–10; footer на каждом листе `N / 10` |
| 2 | N-up 2, range 2–3 | 1 лист, страницы 2,3; footer `2 / 10`, `3 / 10` |
| 3 | Page Setup 150 %, range 2–2 | 1 лист A4; CTM 0.6667 (pdfinfo/page size), footer `2 / 10` |
| 4 | N-up 2 + Page Setup 150 %, range 2–3 | 1 лист; две страницы уменьшены; footer абсолютный |
| 5 | Scale to Fit → B5, All | PDF B5 499×709, page count 10; PDFKit и `pdftotext`: тело+footer |
| 6 | N-up 2 + range 99–99 | AppKit alert «No pages…», PDF нет (не запускать в автотесте) |

Для каждого кейса: preview (page/sheet count), `pdfinfo`, `pdftotext`
(тело + footer), PDFKit (`PDFDocument.string`) — записать в отчёт.

## 4. Реализация

- Запуск `open -n build/bred4.app --args assets/acceptance/print_wrap_pages.txt`
  (после разрешения автора).
- Панель: раскрыть `Layout` (N-up), `Paper Handling` (Scale to Fit/
  Destination Paper Size); Page Setup — отдельное окно, Scaling 150.
- PDF сохранять через кнопку PDF → Save as PDF в `~/Downloads`/temp,
  имена `bred4-q4-caseN.pdf`; после — `pdfinfo`/`pdftotext`, PDFKit
  отдельной Swift-пробой; файлы удалить.
- Если PDFKit теряет тело под Scale to Fit — зафиксировать как Q5
  (кандидат F4: группировка run), код не менять без отдельного решения.
- Отчёт `q4_q5_mac_2026-12-03.md`; обновить §9 плана и handoff.

## 5. Гейт

Кодовых изменений нет; проверка — отчёт + обновление плана. Если
найден дефект кода (рассинхрон footer/page count) — отдельный фикс с
Debug/Asan гейтом.
