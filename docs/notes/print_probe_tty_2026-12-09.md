# Проба: tty-печать P0 (mac) — 2026-12-09

Контекст: план `plan_tty_print_2026-12-09.md`, стадия P0. Проводка — на
mac (macOS 27.2.1, AppleClang 21) временным пробником вне git:
`~/…/print-tty/main.c` + боевые `tty_print_font.c`/`tty_print_pdf.c`.
CentOS-часть P0 (реальный `lp` через cups 1.6 + cups-filters/gs 9.07)
остаётся за автором — машины здесь нет.

## 1. Метрики вендорного шрифта (F4) — подтверждено

`assets/fonts/DejaVuSansMono.ttf` (DejaVu 2.37, sha256
`b4a6c3e4…c582`): unitsPerEm 2048, ascent 1901, descent −483, lineGap 0,
advance всех глифов 1233 (`numberOfHMetrics = 4` — сжатый hmtx),
cmap: fmt 4 (3,1) и fmt 12 (3,10) — ридер выбирает fmt 12.
При 10 pt: cell_w 6.021 pt, line_h 11.641 pt → A4 с полями 20/15 мм даёт
80 колонок и 63 ряда (ориентиры §3.4 плана верны). Кириллица 96/96,
box-drawing 128/128, arrows 112/112; CJK и U+1F600 отсутствуют (gid 0).

## 2. PDF-писатель — структура и текст

Пробник сгенерировал 2 страницы A4: кириллица/греческий, CJK→`□`,
комбинирующие (e+U+0301), цветная строка (`rg`), footer `1 / 2`.
`pdfinfo`: PDF 1.4, 2 страницы, 595.28 × 841.89; `pdftotext -layout`
извлекает тело и кириллицу, CJK — `□`. То есть Type0/Identity-H,
FontFile2 и ToUnicode корректны.

## 3. CUPS — mac-фильтр принял FontFile2

`cupsfilter -i application/pdf -m application/postscript out.pdf` →
exit 0, валидный `%!PS-Adobe-3.0` (cgpdftops, Apple Quartz PS). Не door
альтернативы CentOS (poppler/gs), но подтверждает: полный неизменённый
FontFile2 стандартными фильтрами принимается.

## 4. Дефект, найденный пробой (исправлен)

DW/W в CIDFont писались в font units (1233) вместо 1000-й системы
(602): глифы в текстовом слое «перекрывались», pdftotext рвал строку на
символы. Исправлено пересчётом `adv1000` (round(adv·1000/upm)); после
фикса текст извлекается построчно.

## 5. Осталось за автором

- CentOS 7: `lp` на реальный принтер, бинарник из P4-приёмки; машина без
  cups-filters — ожидается внятный отказ.
- Реальный принтер на mac (если настроен).
