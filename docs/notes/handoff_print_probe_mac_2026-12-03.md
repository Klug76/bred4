# Handoff: mac-печать после M0-пробы (2026-12-03)

## Вердикт

**M0 закрыт, GO на M2/M3 с правками.** Проба ответила на главные вопросы:
системный preview существует и перерисовывается, геометрия imageable
подтверждена, `NSPrintInfo` операции — источник истины, диапазоны/N-up/
Page Setup работают, JSON-синтаксис печатается. Код пробы — вне git и не
production; источник: `~/bred4-probes/print-mac/`.

Перед M2/M3 обязательно прочитать:
`docs/notes/audit_plan_print_mac_2026-12-03_2.md` — критические правки
плана; `plan_print_mac_2026-12-03.md` уже обновлён по Page Setup, но его
§3.2–§3.4 в части геометрии/painter ещё надо привести к imageable-локальной
модели (ниже).

## Что уже сделано

- **Проба**: `/Users/gladiator/bred4-probes/print-mac/`
  (`app/*.swift`, `build.sh`, `Info.plist`, `AUDIT.md`). Сборка:
  `app/build.sh` (core target + ad-hoc `codesign`; без подписи macOS убивает
  пересобранный `.app` с `SIGKILL Code Signature Invalid`).
- **Ассеты**: `assets/acceptance/print_wrap_pages.txt`,
  `assets/acceptance/valid.json`, `assets/render/foo4.txt`.
- **Core-фикс Q7**: `brd_print_layout_create` наследует
  `content_version` источника до lex/wrap; регресс
  `test_brd_print/RelayoutKeepsSourceVersion`; `test_brd_print` 21/21.
  `--core-checks` теперь `live=1/layout1=1/layout2=1` (было 1/1/0).
  Win-часть не пересобиралась на этой машине — прогнать `test_print_win32`
  и win-гейт.
- **Отчёт/аудит**: `print_probe_mac_2026-12-03.md` (результаты),
  `audit_plan_print_probe_mac_2026-12-03.md` (аудит плана),
  `AUDIT.md` (entry для стороннего аудита). Zip-снапшот пробы больше не
  обновляется по решению автора; актуален каталог-источник.

## Что доказано пробой

| Вопрос | Результат |
|---|---|
| Preview | есть; `knowsPageRange` до draw, повторные `rectForPage`/`draw`, всё main |
| `NSPrintInfo` | фабрика копирует; view читает `operation.printInfo`/`current.printInfo` |
| Геометрия | imageable-полоса: CTM `(img.minX,img.minY)`; полоса с бумагу сдвигает/клипует |
| Page Setup | `NSPageLayout`: Paper Size/Orientation/Scaling; margins 0/centering false/pagination clip сохраняются |
| Destination Paper | `Scale to Fit → Destination Paper Size` масштабирует вывод (B5 PDF 499×709), page count/layout не меняет |
| Диапазон | 2–2: draw только стр. 2, PDF 1 лист, footer `2 / 5`; `pageRange` остаётся полным |
| N-up | Pages per Sheet 2: 3 sheet'а, draw страниц 1–5 без нового `knowsPageRange` |
| Accessory | B&W/Page numbers переключаются, preview перерисовывается; «Print syntax colors» — checked = цвет |
| B&W vs system Color | system `Print in Color` не меняет preview/PDF; наш B&W — контентный (syntax off/pure black) |
| JSON | lexer attach по расширению: 14 спанов, цветной PDF |
| Перф | 101 страница wrap: layout ~36 мс, PDF ~2.6 с; LRU hit ~0.09 мс |
| Core Q6 | дальняя страница 250 первой: 0 comment-спанов; стр. 1 — 10; повторно 250 — 0 |

## Правки, обязательные в M2/M3

1. **Геометрия imageable-локальная.** `PrintView.frame`/`rectForPage` —
   `imgW × imgH·N`; painter `origin=(0,0)`, `rowBottom=imgH−(i+1)·lineH`,
   footer right=`imgW`. Не использовать paper-полосу и `img.minX/minY` в
   координатах (это даёт двойное смещение/клип). `imageablePageBounds`
   пересекать с paper.
2. **`NSPrintInfo` операции.** Создавать операцию, брать
   `operation.printInfo`; первый layout и relayout — из него; после Page
   Setup/панели читать выбранные paper/orientation/scale оттуда.
   `normalizePrintInfo`: margins 0, centering false, pagination `.clip`.
3. **CoreTextGrid.** Добавить row `cellBase` (screen `row.cellBase`, print
   `row.start_cell`); `compCellOffset` — только GB11; сбрасывать
   `textMatrix`/`textPosition` перед `CTFontDrawGlyphs` (иначе глифы после
   `CTLineDraw` уезжают).
4. **Page Setup.** Добавить `File → Page Setup…` (`NSPageLayout`) с общим
   `NSPrintInfo`; без него source paper/orientation/scale недоступны.
   Print panel `Scale to Fit` — отдельная destination-постобработка.
5. **Версия снапшота** — core-фикс уже сделан; не возвращать проверку
   версии клона против живого doc. `PrintJob` хранит `snapshotVersion`.
6. **Q6 far-page lex** — решить: checkpoint-таблица состояния в layout
   (лениво, один линейный проход на снапшот) или принять plain (win
   parity). Сейчас цвет дальней страницы теряется.
7. **Selection** — `remove(.showsPrintSelection)` не скрывает радио;
   решить: поддержать `.selectionOnly`/selection range или принять.
   Лог `panel.options.contains` в пробе поможет подтвердить.
8. **Scaling** — Page Setup scale применяется к CTM (`0.6667` при 150 %);
   пагинация не меняется, контент может клипаться. Задокументировать или
   ограничить; Destination Paper Size — только вывод.
9. **Footer** — `N / M` абсолютный; полоса `lineH + footerGap`
   резервируется всегда; B&W footer/ink — pure black.
10. **Тесты**: core — версия/дальняя страница; mac — imageable geometry,
    continuation-row print≡screen, range/footer, N-up, PDFKit, пустой
    doc; e2e PDF headless без `NSApplication` (проверено).
11. **B&W label**: «Print syntax colors» (checked = цвет), default для
    продукта решить (win parity — syntax off); не связывать с system
    `Print in Color` (драйверная ColorMode).

## Открытые вопросы (не блокируют M2)

- **Q4** матрица scale × N-up × range (headless: `PMLayoutNUp`/keys
  сверить по SDK).
- **Q5** PDF-текст под Scale to Fit: `pdftotext` потерял тело на B5;
  проверить PDFKit/ToUnicode; при необходимости группировать run.
- **Q6** far-page lex (см. выше).
- **Q9** lifecycle: `.terminateLater`, `endSheet(.cancel)`,
  `reply(toApplicationShouldTerminate:)`; sheet блокирует close, ⌘Q/⌘W
  через CUA не доставились — ручная проверка.
- **Q10** реальный принтер: ColorSwitch, media list, hardware margins,
  landscape; Dummy_PDF_Printer — только A4/фикс. media.
- **F4** painter perf: группировка одностильных кластеров в run, один
  проход по спанам; 2.6 с/101 стр. профилировать.
- **F6** `win_edit_glyphs.c`/`posix_vmem` вынести в общий слой.

## Что делать следующим агентом

1. Прочитать `audit_plan_print_mac_2026-12-03_2.md` и
   `print_probe_mac_2026-12-03.md`; свериться с текущим
   `plan_print_mac_2026-12-03.md` §3.2–§3.4 (геометрия/painter всё ещё
   paper-ориентирована — исправить при реализации).
2. M2: `CoreTextGrid` (`cellBase`, textMatrix), `PrintGeometry`
   (imageable-локальные единицы s=4, safe-cast), `mac_vmem`; strict perf;
   headless tests.
3. M3: `PrintView`/`PrintController`, operation.printInfo, async sheet,
   Page Setup, accessory «Print syntax colors», SettingsStore `[print]`;
   e2e PDF без `NSApplication`.
4. M4/M5: диапазоны, N-up, scaling, lifecycle, LRU, gates; M6 — реальный
   принтер и чек-лист.
5. Win: после core-фикса прогнать `test_print_win32` и `gate.bat`; Q6
   проверить/закрыть и на win.

## Проба: ограничения

`ProbePrintView`/`ProbePainter` — минимальная модель, не production;
debug-события `row.debug`/`cluster.debug`; `.app` требует ad-hoc
`codesign`; headless умышленно без `NSApplication`. Пробу использовать
как референс поведения, код не копировать вслепую.
