# План: tty-слайс печати (br4) — свой PDF-писатель + CUPS через lp

Дата: 2026-12-09 (ред. 3: реализовано P0–P4 в тот же день по явному go;
решения автора — §9, ответ на аудит — §10, итог — §11).
Контекст: ARCHITECTURE §13 (печать frontend B; «tty — libcups — backlog» —
этот план заменяет формулировку), REQUIREMENTS T16 (win-слайс закрыт 02–03.12;
mac-слайс закрыт 03.12 — `plan_print_mac_2026-12-03.md`), roadmap TTY
(`plan_tty_2026-11-20.md` — печати в стадиях T1–T6 нет, добавляется как
отдельный слайс линии), аудит печати win (`audit_print_2026-12-08.md` —
дефекты win-обвязки, на общее ядро не влияют). Реализация — на mac-машине
(tty-тесты идут на mac), живая приёмка lp — на CentOS 7 (через шару, как
BUILD_LINUX.md).

## 1. Цель и границы

Печать документа из br4 без GUI-стека:

- **File → Print…** — задание в CUPS через `lp` (принтер — минибуфер,
  default из `lpstat -d`);
- **File → Print to PDF…** — PDF-файл по пути из минибуфера (работает
  без CUPS вообще).

Пагинация, снапшот, диапазоны, кластеры и lex-спаны — готовое общее ядро
(`brd_print*`); **ядро не меняется**, срез целиком платформенный
(`src/platform/tty`). Опции — паритет win/mac: Black & white (default on),
Page numbers (default on, footer `N / M`), диапазон страниц (минибуфер,
`brd_print_resolve_range`), пустой документ — пункты серые.

В срезе нет: печати выделения, номеров строк, header'а, Page Setup/выбора
бумаги (A4 portrait фиксировано), landscape, цветных эмодзи, дуплекс/копий,
CLI `br4 --print` (backlog), собственного print preview (backlog).

## 2. Что уже есть и переиспользуется

Core print API (обе GUI-линии уже на нём; сигнатуры — win/mac-отчёты 08.12):

- `brd_print.h:40` `BrdPrintGeom {columns, rows_per_page, tab_size}`;
  `:48` `BrdPrintStyle {monochrome, page_numbers}`; `:54` `BrdPrintPageRange`;
  `:63` `BrdPrintHooks` (progress/cancelled);
- `:74` `brd_print_layout_create_snapshot(doc, vmem)` — O(T) клон в
  приватном `FloPool`; `:82` `brd_print_layout_measure(snap, geom, hooks)`;
  `:116` `brd_print_page_count` (хвостовые пустые страницы тримятся —
  mac §3.9); `:122` `brd_print_resolve_range`; `:139`
  `brd_print_geom_fit(img_w, img_h, cell_w, line_h, footer_gap, tab_size)`
  — все величины в единицах вызывающего (у нас — пункты PDF);
  `:145` `brd_print_row_at(page, index) → BrdWrapRow`;
- `brd_print_row.h:21` `brd_print_row_clusters(...)` — UTF-16 +
  `BrdDisplayCluster` строки страницы (invisibles off; escape приходит
  заменённым `×`, таб — реальным U+0009, его замена на пустую клетку —
  обязанность пейнтера, аудит F3); `:31` `brd_print_apply_span_styles`;
- `brd_print_spans.h:43` `brd_print_page_spans(layout, page, ...)` —
  lex-спаны страницы с прогревом лексера до дальней страницы (core, Q6 mac);
- `brd_glyphs.h` `brd_glyphs_build` — общий builder кластеров.

Платформенные швы tty: `tty_file_io` (atomic write/mkstemp-паттерн),
`tty_clip_exec` (прецедент exec-сейма: фиксированный argv + сеттер для
тестов), `tty_prompt` (минибуфер), `tty_menu` (пункты File),
`tty_settings` (оверлей настроек), `tty_theme` (палитра; для печати нужна
**светлая** — своя в tty_print, как win `print_build_colors`/mac
`RowPainter.syntaxColor`).

Прецеденты геометрии: `win_gdi_page` (метрики DC → `brd_print_geom_fit`),
mac `PrintGeometry` (imageable-локальные пункты). У PDF единицы — пункты,
квант s=4 не нужен (координаты пишутся с 2 знаками, сетка 6.02 pt
не плывёт).

## 3. Ключевые решения

### 3.1 Шрифт: вендоренный DejaVu Sans Mono + свой TTF-ридер

Постановка автора («главная проблема — шрифт с unicode») — разбор:

1. **Терминальный шрифт не участвует.** Печать — не клеточный вывод в pty,
   а PDF, который генерируем сами; шрифт выбираем и встраиваем мы.
   Проблема «шрифта терминала» существует только для экрана, и она уже
   решена ambiwidth-крючком (T4.11).
2. **Системного текстового стека на Linux без GUI нет.** win — GDI/D2D,
   mac — CoreText, у tty — ничего. Линковать fontconfig+FreeType — против
   стиля репо (прецедент отказа от ncurses в roadmap §0): mac-машина
   разработки их не имеет (ломает дев-цикл tty-линии — тесты печатного
   кода должны идти на mac), CentOS 7 требует -devel пакеты и тянет
   runtime .so.
3. **Пропуск голого текста в cupsfilters (`lp file.txt`) отклонён:**
   `texttopdf` сам решает ширины/переносы — расхождение с клеточной
   моделью ядра (EAW/табы → съезжающие колонки), нет page numbers/цветов/
   диапазонов, зависимость от наличия cups-filters.
4. **Принято:** **вендоренный DejaVu Sans Mono** (~342 КБ TTF; лицензия
   Bitstream Vera/DejaVu допускает ре-дистрибуцию — файл LICENSE рядом)
   + **свой минимальный TTF-ридер** (cmap fmt 4/12, hmtx, head
   unitsPerEm; ~300 строк pure C — контуры не парсим: FontFile2
   встраивается as-is, глифы рисует просмотрщик, аудит F1) + **свой
   PDF-writer** (§3.2). Шрифт **встраивается в бинарник**
   блобом: `tools/gen_font_blob.py` → checked-in
   `src/platform/tty/tty_print_font_blob.c` (прецедент — lex-блобы;
   br4 остаётся «без ассетов», свойство BUILD_LINUX §7; бинарник
   +~340 КБ).

Покрытие: DejaVu Sans Mono — Latin/Cyrillic/Greek/box-drawing/типографика;
целевой сегмент (код + кириллица) закрыт полностью. Не покрытое (CJK,
emoji, редкие письменности): кластер рисуется как **□ (U+25A1) на каждую
клетку** — паритет с Win7-GDI санитайзером (`win_gdi_canvas.c:185`);
escape-байты уже приходят `×` из `brd_glyphs`. Per-codepoint fallback
(`fc-match` через exec-сейм) — backlog. Комбинирующие: кластер уже
сгруппирован билдером, zero-advance глифы рисуются поверх базы внутри
клетки; шейпинг не нужен (моноширинная сетка — истина, как на экране).

### 3.2 Выход: PDF 1.4 (векторный текст, FontFile2), не PostScript/растр

- Единицы PDF — пункты: `brd_print_geom_fit` применяется напрямую.
- `lp`/CUPS принимает PDF нативно (CentOS 7 — cups 1.6, mac — CUPS);
  «Print to PDF» получается бесплатно; приёмка pdftotext/pdfinfo — та же
  цепь, что mac M6.
- **PostScript отвергнут** (Type42-встраивание сложнее, инструментов
  проверки меньше); **растр отвергнут** (нужен растеризатор — FreeType —
  это больше кода, чем glyf→PDF, плюс теряется текстовый слой и растёт
  файл).
- v1 без сжатия потоков: вендорен только tinfl (декомпрессия), компрессора
  нет; FontFile2 полный (342 КБ на PDF — приемлемо). tdefl + сабсет
  шрифта — backlog.
- Поднабор PDF-объектов: Catalog / Pages / Page / content stream,
  Type0-шрифт (Identity-H, CIDFontType2: DW = advance основных глифов +
  W-записи нулевых глифов по hmtx — combining marks в моноширинном шрифте
  нулевые, аудит F2; FontDescriptor + FontFile2 с точным Length1,
  CIDToGIDMap /Identity, ToUnicode CMap).
  Координаты: текст-матрица на строку, позиция каждого кластера — явный
  Td по клетке (клеточная арифметика в пунктах; накопление advance'ов
  не доверяем — тот же приём, что `lpDx` у win/позиции у mac). Числа —
  собственный %-.2f-форматтер (locale не трогаем). GB11-компоненты
  (`comp_*` кластера) v1 рисует одним u16-прогоном кластера (ZWJ нулевой,
  компоненты рядом — картинка как у терминала); suffix-sum внутри клетки
  (mac-паритет `CoreTextGrid`) — деталь P1 (аудит F10).

### 3.3 Отправка: exec-сейм lp/lpstat (паттерн tty_clip_exec)

- `tty_print_exec.{h,c}`: **fork+execv, не popen/shell** — фиксированные
  программы (`lp`, `lpstat` из PATH), аргументы отдельными элементами argv
  (путь tmp-файла, `-d <принтер>`, `-t <заголовок>`); инъекций нет.
  Контракт tty_clip_exec («no user data reaches the command line»)
  расширяется осознанно: shell не участвует, данные — одиночные argv.
- Принтер по умолчанию: `lpstat -d` (парс строки «system default
  destination:»), вызов ленивый, при построении меню печатного пункта.
- Результат: stdout `lp` (job id) → статус «Print: queued <id>»;
  неудача → «Print: failed (<первая строка stderr>)».
- CUPS может отсутствовать (bare-сервер): Print… даёт внятный отказ,
  Print to PDF… работает всегда; если `lpstat`/`lp` не найдены — пункт
  Print… неактивен (гейт как `win_print_available`).

### 3.4 Геометрия и шрифт по умолчанию

- A4 portrait 595.28×841.89 pt; поля 20 мм слева/справа, 15 мм
  сверху/снизу → imageable ≈ 481.9×756.9 pt (константы в tty_print).
- `print_font_pt` default 10 (настройка, §3.7; диапазон 6..24):
  advance DejaVu Sans Mono = 1233/2048 em → cell_w ≈ 6.02 pt →
  **columns = 80**; line_h = (1901+483)/2048 em ≈ 11.64 pt →
  **rows_per_page ≈ 63**; footer_gap = 6 pt (win-паритет 8 DIP).
- Layout один на job: LRU геометрий win/mac не нужен (нет живой панели
  предпросмотра). Метрики шрифта парсятся лениво при первом job
  (statics; блоб в RO-памяти, ридер — только чтение).

### 3.5 Снимок, потоки, прогресс

- Снимок — `brd_print_layout_create_snapshot` на старте job. Главный цикл
  tty однопоточный, threading-контракт §B3 (`brd_print.h:20-24`)
  выполняется автоматически; политика «снапшот по открытию» (решение
  08.12) вырождается: job синхронный, печатается снапшот старта.
- Мера-pass — `BrdPrintHooks.progress` → лог каждые 200k строк (win-CLI
  паритет). Measure может вернуть NULL на защёлкнутом wrap-бюджете
  (`BRD_WRAP_BYTES_MAX`, аудит F9) — явный путь «Print: internal
  error (log)», job не строится. UI-фриз на огромных документах осознан
  (baseline mac: 2000 строк/38 страниц — layout 6.2 мс; PDF ≈ 17 мс/
  страницу); нарезка job'а по idle-тикам — backlog.
- Отмены нет (v1). SIGINT/SIGTERM во время job — штатный выход приложения;
  tmp-файл может осиротеть (риск §8).

### 3.6 Цвета и стиль

- Светлая print-палитра — своя в `tty_print.c` (значения — конверсия
  light-темы win, как `tty_theme` сделал для dark; слоты = kind−1,
  style из `brd_print_page_spans`). Источник значений — комментарий рядом
  с таблицей.
- `monochrome = on` — ink чёрный, spans не запрашиваются (win/mac
  паритет: `PrintPainter.swift:33-37`).
- Фон белый, без gutter/caret/selection/invisibles/diag.

### 3.7 UI и настройки

- Меню File: после Save As — separator, `Print…`, `Print to PDF…`;
  гейт `brd_doc_has_text` (пустой — серый, паритет win/mac).
- **Print…**: минибуфер «Printer [default]:» (префилл из `lpstat -d`,
  пусто → без `-d`; Esc — отмена) → минибуфер «Pages [All]:» (пусто —
  все; `A|A-B|A-` → `brd_print_resolve_range`; кривой ввод — повтор
  промпта с сообщением) → job. Заголовок задания — имя файла
  (`-t`, Untitled для безымянного).
- **Print to PDF…**: минибуфер «File:», default — `<имя документа>.pdf`
  рядом с документом; Untitled — `Untitled.pdf` в cwd (решено 09.12);
  ошибка записи (cwd read-only) → сообщение + повтор промпта, не
  молчаливый отказ (аудит F7).
- Настройки `[print]` в settings.ini (те же ключи, что win/mac):
  `print_monochrome`, `print_page_numbers`, + `print_font_pt`;
  правка — страница Print в Settings-оверлее (`tty_settings`): два
  чекбокса + поле Font size (pt) (решено 09.12).
- Сообщения: «Printing…» → «Print: queued/failed», «Nothing to print.»
  (`page_count == 0`, операция не строится), «Print: internal error» +
  ERROR-лог; лог — те же INFO-строки, что win/mac (старт: страницы,
  геометрия, layout ms, lexer yes/no).
- Хоткей — **нет (пункты menu-only)**: Ctrl+P в tty занят Find Previous
  (`k_binds`, tty_keys.c:125 — алиас Shift+F3 для терминалов, где F3 не
  доставляется), linux-TUI-конвенции print-хоткея нет (mcedit/nano
  печать не имеют вовсе) — доступ через F9/F10 → File и есть TUI-UX
  (решено 09.12).

### 3.8 Границы паритета (осознанные отличия от win/mac)

Нет системного диалога печати (минибуферы вместо PrintDlgEx/NSPrintPanel),
нет preview, бумага фиксирована A4, диапазон вводится текстом. Это
ограничения терминала — реестр roadmap §3.1 пополняется строкой «Печать».

## 4. Файлы

| Файл | Действие |
|---|---|
| `assets/fonts/DejaVuSansMono.ttf` + `LICENSE` | новый: вендоренный шрифт (источник и sha256 — в LICENSE/манифесте) |
| `tools/gen_font_blob.py` | новый: TTF → C-блоб |
| `src/platform/tty/tty_print_font_blob.c` | генерируемый блоб (checked in) |
| `src/platform/tty/tty_print_font.{h,c}` | новый: TTF-ридер (cmap fmt 4/12, hmtx, head unitsPerEm, coverage; без контуров — аудит F1) |
| `src/platform/tty/tty_print_pdf.{h,c}` | новый: PDF-writer (объекты, xref, текстовые руны, шрифт, ToUnicode) |
| `src/platform/tty/tty_print_exec.{h,c}` | новый: lp/lpstat-сейм + сеттер для тестов |
| `src/platform/tty/tty_file_io.c` | шов tmp-файла job'а (FS-owner; имена вне token-гейта — аудит F6) |
| `src/platform/tty/tty_print.{h,c}` | новый: job-оркестрация + светлая палитра |
| `src/platform/tty/tty_menu.c` | пункты File → Print…/Print to PDF… |
| `src/platform/tty/tty_settings.c`, `tty_session.c` | ключи `[print]` + страница настроек |
| `tests/test_print_tty.c` | новый набор (fake font + fake exec) |
| `tests/assets/fonts/test_mono.ttf` | синтетический минимальный TTF |
| `tools/gen_test_font.py` | генератор тестового шрифта (детерминированный, без fonttools) |
| `CMakeLists.txt` | tty-исходники, блоб, тест-таргет |
| `docs/REQUIREMENTS.md`, `docs/ARCHITECTURE.md` §13, `docs/third_party.md`, `docs/keys.md` | пункт/статус/лицензия/хоткей |

Ядро (`src/core`) не меняется. EOL: новые `.c` — как соседи (CRLF),
`docs/notes/*.md` — LF.

## 5. Этапы и гейты

### P0 — проба (вне git, `~/bred4-probes/print-tty`; mac + CentOS 7) — СДЕЛАНО 09.12 (mac; CentOS — за автором)

1. **Сверка метрик**: head/hhea/hmtx вендорного DejaVu Sans Mono против
   чисел §3.4 (advance/ascent/descent, upm); при расхождении пересчитать
   ориентиры 80×63 (аудит F4). cmap fmt 4/12 — покрытие кириллицы/□.
2. Сгенерировать PDF (кириллица + CJK→□ + footer + 2 страницы, полный
   FontFile2 без модификаций), проверить: mac — `pdfinfo`/`pdftotext`/
   Preview; **CentOS 7 — `lp` на реальный принтер** (главное: старый
   cupsfilters/ghostscript-путь съедает FontFile2; на выходе очереди —
   `pdfinfo`).
3. **Матрица cups-filters** (аудит F5): стек с cups-filters (ожидаем
   печать) и без него (ожидаем внятный «filter failed», не зависание);
   gs 9.07 (RHEL7) — часть пробы.
4. GO/NO-GO. Если полный FontFile2 отвергается (маловероятно — файл не
   модифицируется, checksum валиден): fallback в пробе — сабсет +
   пересборка `head.checkSumAdjustment`. Отчёт —
   `docs/notes/print_probe_tty_2026-12-XX.md`.

### P1 — TTF-ридер + PDF-writer (pure C, тесты без ОС) — СДЕЛАНО 09.12

- `tools/gen_test_font.py` (синтетический шрифт с fmt 4 + fmt 12 cmap,
  композитом, notdef), `tty_print_font`, `tty_print_pdf`, блоб-генератор.
- Гейт: `./build.sh Debug`, `ctest -LE perf` зелёный на mac
  (`test_print_tty` не делает ОС-вызовов — идёт и в CI/Linux);
  `test_brd_print` не меняется.

### P2 — job-оркестрация + exec-сейм — СДЕЛАНО 09.12

- Палитра, геометрия на реальных метриках, snapshot→measure→страницы→
  PDF→lp; tmp-файлы (`mkstemp`-паттерн tty_file_io, unlink на успех);
  range; fake-exec (захват argv) и fake-font (счётчики вызовов) в тестах.
- Гейт: `ctest -LE perf`; тест в Asan-дереве (C, Swift-таргетов не
  требует) и в UBSan-наборе.

### P3 — UI: меню, минибуферы, настройки, хоткей — СДЕЛАНО 09.12

- Пункты меню (без хоткея, §3.7) + гейты пустого документа; промпты
  Printer/Pages/File; `[print]` roundtrip (ini + Settings-страница);
  writer settings.ini расширяет merge-паттерн «[tty] + чужие секции» на
  `[print]` (аудит F8).
- Гейт: расширенный `test_tty_app` (промпты/гейты/настройки), ctest
  зелёный; живая приёмка в Terminal.app — за автором.

### P4 — приёмка и доки — СДЕЛАНО 09.12 (CentOS/реальный принтер — за автором)

- mac: Print to PDF → `pdfinfo`/`pdftotext` (кириллица, footer `N / M`,
  диапазон `2-3` → 2 листа, footer абсолютный); mono=off — цвета.
- CentOS 7 (шара): `lp` на реальный принтер (прод-бинарник из P0-пробы —
  пересборка); отсутствие CUPS — внятный отказ.
- Доки: REQUIREMENTS (новый пункт T17 — §9.9), ARCHITECTURE §13
  (tty-строка: сделано, схема «PDF-writer + lp»), third_party.md
  (лицензия DejaVu), keys.md (хоткей), roadmap §3.1 (строка «Печать»).
- `memo/log-macos.md`; факты CentOS — когда появится `facts-linux.md`.

## 6. Тесты `test_print_tty.c` (label `fast;core;tty`)

1. **TTF-ридер** (синтетический шрифт): метрики (unitsPerEm, advance,
   ascent/descent), cmap fmt 4 и fmt 12, miss → notdef, композитный глиф
   (рекурсия флаттера, цикл-гард), loca fmt 0/1, coverage-запрос пачкой.
2. **PDF-writer**: golden-структура (порядок объектов, xref-смещения
   байт-точны), число страниц, content stream — текстовые матрицы в
   ожидаемых клеточных позициях, ToUnicode содержит кодпоинты, FontFile2
   Length1 == размер блоба.
3. **Геометрия**: `brd_print_geom_fit` на дефолтах (числа от синтетических
   метрик), резерв footer-полосы, `print_font_pt` диапазон и клампы.
4. **Пагинация**: пустой doc → 0 и job не строится; `"a\n"` → 2 ряда;
   хвостовые пустые страницы тримятся (core); wrap-строка на N рядов;
   мега-строка на много страниц.
5. **Спаны/цвет**: color — комментарий окрашен (слот style−2), mono —
   spans не запрашиваются (fake-font счётчик), дальняя страница с
   продолжением блочного комментария, запрошенная первой — цвет есть
   (core-прогрев).
6. **Футер**: `N / M` справа при page_numbers; off — текста нет.
7. **Диапазон**: resolve + генерируются только выбранные страницы,
   footer абсолютный.
8. **Exec-сейм**: fake захватывает argv (`lp -d X -t T путь`; без `-d`
   при пустом принтере); отказ → false + сообщение; парс `lpstat -d`.
9. **Покрытие глифов**: кириллица → глифы, CJK → □ на клетку,
   escape → `×`, таб → пустая клетка (U+0009 в PDF-строку не попадает —
   пейнтер, аудит F3; advance — клеточный, win-GDI паритет).
10. **Lifecycle**: tmp unlink на успехе/неудаче submit, N jobs подряд без
    утечек (Asan), destroy идемпотентен.

Корпус: кириллица/CJK/комбинирующие/ZWJ, табы, CRLF, escape-байты,
страница-граница с блочным комментарием, columns уже footer'а.

## 7. Ручная приёмка

- [ ] br4 (mac или CentOS): файл с кириллицей+CJK+табами → Print to PDF…
      → `pdfinfo` (A4, N страниц), `pdftotext` видит тело и footer;
      mono=off — цвет в PDF.
- [ ] Print… на mac (любой настроенный принтер/CUPS) — «queued», job
      появился (`lpstat -W not-completed`).
- [ ] CentOS 7: реальный принтер; машина без CUPS — внятный отказ,
      Print to PDF… работает.
- [ ] Диапазон «2-3» → 2 листа, footer «2 / M», «3 / M».
- [ ] Пустой/Untitled — пункты серые; документ из одних EOL —
      «Nothing to print.».
- [ ] Повторный Print сразу после job; `flo exit: 0` (чистый пул).

## 8. Риски и ловушки

| Риск | Мера |
|---|---|
| Старый cupsfilters (CentOS 7, ghostscript-путь) отвергает FontFile2 | P0 на CentOS — первый гейт всего плана; fallback: сабсет + checkSumAdjustment (полный неизменённый файл checksum не трогает) |
| cups-filters/ghostscript не установлены → `lp` «filter failed» | кейс P0-матрицы; Print to PDF… работает без CUPS, отказ в статусе внятный (аудит F5) |
| Preview/macOS отвергает шрифт | P0 на mac; Length1 точный |
| Композитные глифы (диакритика) — пустые контуры | свой флаттер с рекурсией и цикл-гардом; тест на синтетике |
| xref-смещения плывут | writer фиксирует offset каждого объекта; golden-тест байт-точный |
| Координаты float в PDF | собственный форматтер %.2f; тест позиций; локаль не трогается |
| UI-фриз на гигантском doc | лог-прогресс каждые 200k строк; idle-tick нарезка — backlog; baseline mac P1 |
| SIGINT/SIGTERM в job — сирота-tmp в /tmp | принять (имя mkstemp); handler-unlink — не в v1 |
| Светлая палитра дрейфует от win | значения — константы с комментарием-источником; интероп-тест не нужен |
| 80 колонок vs широкий экран | осознанно (A4@10pt); настройка print_font_pt |
| lp/lpstat отсутствуют | гейт пункта Print… (`win_print_available`-аналог); Print to PDF… всегда активен |
| Терминальные ширины (файл с wide-глифами) уплывут на бумаге? | нет: клетки считаются core-таблицей, а не шрифтом; □-политика делает missing-глифы видимыми |

## 9. Решения автора (09.12)

1. **Шрифт** — принят: один вендоренный DejaVu Sans Mono (v1);
   fc-match fallback для CJK/emoji — backlog (+~340 КБ бинарника
   приняты).
2. **print_font_pt** — настройка в v1: страница Print в Settings-оверлее
   (поле Font size, диапазон 6..24, дефолт 10) + ключ
   `[print] print_font_pt` в settings.ini; влияние — метрики шрифта →
   `brd_print_geom_fit` → columns/rows_per_page следующего job'а (на лету
   не применяется — нечему). В tty это единственный размерный крючок
   (зума и шрифта экрана нет — клетка терминальная), в отличие от mac,
   где pt общий с экраном.
3. **Диапазон страниц** — принят: минибуфер «Pages [All]:» в v1.
4. **Print to PDF дефолт-путь** — принят: `<имя документа>.pdf` рядом с
   документом; Untitled — `Untitled.pdf` в cwd.
5. **Missing-glyph** — принят: □ на клетку (win-GDI паритет).
6. **Settings-страница Print** — принята: в v1 (два чекбокса + Font size).
7. **Хоткей** — решён: пункты menu-only; Ctrl+P в tty занят Find Previous
   (алиас Shift+F3 для терминалов без F3, tty_keys.c:125), linux-TUI
   конвенции print-хоткея нет — F9/F10 → File и есть TUI-UX.

Остаток P4 (доки): ARCHITECTURE §13 — заменить «tty (libcups — backlog)»
на «tty — свой PDF-writer + lp (T17)»; REQUIREMENTS — новый пункт T17
«tty-печать» (ограничения терминального слайса не влезают в T16 без его
раздувания).

## 10. Ответ на аудит 09.12

Аудит — `audit_plan_tty_print_2026-12-09.md` (вердикт: план пригоден,
блокеров нет).

| Находка | Решение |
|---|---|
| F1 TTF-ридер без контуров | **Принято**: cmap + hmtx + head (~300 строк); P0 без флаттера; glyf только в `gen_test_font.py` |
| F2 W-массив не константа | **Принято**: DW + W-записи нулевых глифов по hmtx |
| F3 таб → U+0009 из brd_glyphs | **Принято**: замена — обязанность пейнтера (пустая клетка); §2/§3.1/тест 9 уточнены |
| F4 метрики DejaVu не сверены | **Принято**: P0.1 — сверка с файлом, пересчёт §3.4 при расхождении |
| F5 cups-filters/ghostscript | **Принято**: строка рисков + матрица стеков в P0 |
| F6 tmp-шов в tty_file_io | **Принято**: строка в файл-таблице, token-гейт в P2 |
| F7 Untitled.pdf в cwd | **Принято**: ошибка записи → сообщение + повтор промпта |
| F8 merge settings.ini | **Принято**: `[print]` переписывается как `[tty]` (P3) |
| F9 measure NULL на latch | **Принято**: путь «Print: internal error» в §3.5 |
| F10 GB11-компоненты | **Принято**: одна руна на кластер v1, suffix-sum в P1 |
| F11 CJK-расхождение платформ | Остаётся принятым (§9.5), фиксация в roadmap §3.1 |

## 11. Итог реализации (09.12)

Реализовано P0–P4. Файлы: `assets/fonts/` (TTF + лицензия),
`tools/gen_font_blob.py`, `tools/gen_test_font.py`,
`src/platform/tty/tty_print_{font,pdf,exec,font_blob}.{h,c}`,
`src/platform/tty/tty_print.{h,c}` (job + parse_pages),
`tty_file_io` (temp-шов), `tty_app`/`tty_keys`/`tty_menu`/`tty_prompt`/
`tty_session`/`tty_settings` (UI и `[print]`), `tests/test_print_tty.c` +
`tests/test_print_tty_font_data.{c,h}`, `tests/test_tty_app.c`.
Ядро не менялось; CMake — tty-исходники + линковка `bred4_glyphs(_test)`
(без неё `brd_print_row_clusters` не резолвился во всех tty-целях).

Пробой P0 пойманы и исправлены два дефекта: DW/W в font units вместо
1000-й системы (pdftext «перекрытие») и переполнение `uint16_t` в
бинарном поиске cmap fmt 4 на границе сегмента (`hi = mid - 1` при
mid=0). Метрики F4 подтверждены (80 колонок × 63 ряда при 10 pt).
Отклонения от плана: P0-CentOS (реальный `lp`) не выполнен здесь — за
автором, отчёт `print_probe_tty_2026-12-09.md`; подпись пункта Pages —
`Pages [All]:` (фактическая), хоткея нет (menu-only, §9.7).

Гейты: `./build.sh Debug`; `ctest -LE perf` 69/69 (Debug);
`./build.sh DebugAsan` + `ctest -LE perf` 57/57; `test_print_tty` 21/21,
`test_tty_app` 150/150 (3 старых теста обновлены под новую геометрию
меню/диалога). Живая приёмка 09.12: pty-сценарии (Print to PDF →
`Print: saved`, PDF проверен pdfinfo/pdftotext; Print → реальный job
`Dummy_PDF_Printer-3`, «request id is …») и literal-прогон в Terminal.app
(кадр с меню/документом/статусом, `flo exit: 0`). Остаток — реальный
бумажный принтер на CentOS 7 (сценарий — `print_probe_tty_2026-12-09.md`
§5).

### Дополнение 09.12 — CLI-печать и page-опции

Паритет с win CLI и page setup без диалога (решения автора: `--printer`
опционален, `--out` без принтера — только PDF, бумага/ориентация — ещё
и строки Settings, поля — опцией). Сделано: `tty_cli.{h,c}` — строгий
парсер `br4 --print FILE [--printer NAME] [--out PDF] [--pages
A|A-B|A-] [--bw|--no-bw] [--page-numbers|--no-page-numbers] [--encoding
…] [--paper a4|letter|legal] [--orientation portrait|landscape]
[--font-pt N] [--margin-x-mm N] [--margin-y-mm N]`; headless-ветка в
`tty_main` до alt-screen; auto-кодировка — детектор с ext-hint, явная —
`brd_file_from_mem_force`; exit 0/1, терминал/MRU/settings/recovery не
трогаются. Геометрия `TtyPrintOptions`: paper/landscape/margin_x/y_mm
(A4/Letter/Legal, swap сторон, поля по осям листа), `lp -o media=<Paper>`
без orientation-requested. Settings: `[print] print_paper/
print_orientation/print_margin_x_mm/print_margin_y_mm`, строки Paper и
Orientation в странице Print. Гейты: `test_print_tty` 27/27 (парсер,
геометрия MediaBox, CLI --out и lp-argv), `test_tty_app` 150/150;
Debug `ctest -LE perf` 69/69, Asan 57/57; живой CLI на mac: `--out` с
letter+landscape → 792×612, `--printer Dummy_PDF_Printer` → «request id
is Dummy_PDF_Printer-4», строгие ошибки (exit 1).
