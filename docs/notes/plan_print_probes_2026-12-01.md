# План: печать документов — две пробы и выбор frontend (черновик)

Дата: 2026-12-01. Статус: черновик для обсуждения; production-код bred4 не
меняется. Документ фиксирует текущие решения и порядок двух проб: сначала
базовый D2D/XPS-путь, затем WinRT print UI. Итоговый frontend выбирается
после отчётов проб.

## 1. Зафиксированные решения

- **Windows first.** Печать — новая Windows-линия; mac/tty получают
  контракт через handoff. Win7-печать не поддерживается: штатная
  `IPrintDocumentPackageTargetFactory` — Windows 8+, современный WinRT UI —
  Windows 8+, а нужные нам custom options/page ranges — Win10 1803+.
  Остальное приложение на Win7 работает; пункты печати недоступны.
- **GDI/EMF не тащим в v1.** Базовый путь — Direct2D/DirectWrite +
  `ID2D1PrintControl` + XPS/print package target. GDI/EMF остаётся только
  аварийным fallback в backlog, если реальный драйвер заставит.
- **Пользовательской опции полей нет.** Отдельный Page Setup/margins UI не
  делаем: он плохо ложится на современный print UX и тянет второй UI на
  mac. Геометрия страницы — фиксированные поля приложения, зажатые в
  `ImageableRect` принтера; размер/ориентация бумаги — из системного print
  UI (WinRT) или свойств `PrintDlgEx` (frontend A).
- **Чёрно-белая печать важна.** Подсветка и тёмная тема на бумаге могут
  выглядеть плохо; default — monochrome on. В mono весь текст чёрный на
  белом независимо от темы/подсветки; в color — палитра светлой темы, фон
  всегда белый, тёмная тема не используется.
- **Номера страниц** — опция, default on; колонтитул `N / M` в нижнем поле.
- **Большие документы** — подготовка с прогрессом/отменой, предупреждение и
  page range. PDF больших документов допускаем; бумага для сверхбольших —
  через page range. Page count всё равно считается заранее.
- **PDF** — только системный PDF-принтер (Microsoft Print to PDF), без
  headless и своего PDF-writer.
- **Печать в PDF локально проверяема; реальный принтер — позже у тестера.**
  Пробы здесь используют Microsoft Print to PDF; проверки hardware margins,
  origin и v3/v4-драйверов выносятся в ручную приёмку на машине с принтером.
- **MSIX/sparse package не считаем автоматическим блокером.** Сначала
  проверяем unpackaged WinRT UI; если нужна identity — пробуем Sparse
  Package/внешнюю локацию, оцениваем стоимость регистрации/подписи/upgrade.
  Если это окажется слишком дорого — выбираем frontend A.
- **Если выбран WinRT UI — preview системный.** Собственное окно preview не
  делаем; страницы отдаём системе через page source/preview collection.
  Вопрос отдельного пункта `Print Preview` при системном preview — открытый.

## 2. Общие слои (не зависят от frontend)

- `brd_print` в core: временный `BrdWrap` с шириной в клетках, `columns` и
  `rows_per_page` из DIP-метрик, `page_count = ceil(total_rows /
  rows_per_page)`, `row_at(page, index)`. Полный `IDWriteTextLayout` на весь
  документ не используется.
- `PageMetrics` в DIP: page size, `ImageableRect`, фиксированные поля
  приложения, content rect. Для frontend A — из DEVMODE/`GetDeviceCaps`;
  для frontend B — из `PrintPageDescription`/`PrintTaskOptions`.
- **Фиксированные поля.** Предложение: 0.75" (72 DIP) от края бумаги со всех
  сторон; content rect = paper rect, ужатый на 72 DIP и пересечённый с
  `ImageableRect`. Если железа режет больше — побеждает `ImageableRect`.
  Номер страницы живёт в нижней полосе этих 72 DIP; если она меньше строки
  колонтитула, полоса расширяется внутрь content rect. Число 0.75"
  подтвердить/изменить; UI для него нет.
- Страничный рендер: command list, белая страница, строки текста,
  mono/color, номер страницы. Без caret/selection/gutter/crosshair/
  диагностики/невидимок. Один источник глифов с экранным D2D-рендерером:
  command-list target + print mode либо общий row builder; второй текстовый
  layout не пишем.
- `PrintSettings`: mono, page_numbers, (без margins UI), шрифт 10 pt
  Consolas, wrap always, tab size из документа. Persist в `settings.ini`
  `[print]`; frontend B может держать значения в custom options текущего
  print task.
- Page numbers: `N / M`, absolute N, footer в нижнем поле; при печати
  диапазона M — общее число страниц документа.

## 3. Probe A — базовый D2D/XPS-путь

Отдельный проект `temp/print_probe1` (gitignored, как `dark_probe1`), не в
CMake/гейте. C++/Win32, без кода bred4; минимальный command-list renderer.

- **A0 — preview без печати.** D3D11/D2D device → command list → страница с
  текстом, рамкой по content rect и номером страницы → WIC PNG. Проверить
  vector replay, масштаб, DPI.
- **A1 — PDF.** `PrintDlgEx` (стандартные printer/copies/page range/
  orientation) → DEVMODE/DEVNAMES → `PTConvertDevModeToPrintTicket` →
  `CreateDocumentPackageTargetForPrintJob` → `CreatePrintControl` →
  `AddPage` → `Close` на Microsoft Print to PDF. Проверить: текст в PDF
  выделяется; page size/orientation/content rect/page count; сравнить с PNG;
  QPC вокруг `AddPage`/`Close`.
- **A2 — границы и отмена (PDF-only локально).** `jobOutputStream = NULL`
  (системный sample подтверждает), `target->Cancel()` на job из многих
  страниц, copies/page range, поведение при закрытии. Origin/`PhysicalOffset`
  и обрезка полей — залогировать; реальный принтер — отложить до тестера.
- **A3 — совместимость загрузки.** `dumpbin /imports` probe-exe; отсутствие
  Win8-only статических импортов, которые сломают запуск bred4 на Win7;
  capability probe `CoCreateInstance(CLSID_PrintDocumentPackageTargetFactory)`.
- Отчёт: `docs/notes/print_probe_a_2026-12-01.md`; артефакты — `probe.log`,
  PNG, PDF.

Критерий A: package target работает; PDF текстовый; content rect/page count
предсказуемы; cancel и блокировки приемлемы; загрузка Win7 не ломается.
Если нет — обсуждаем GDI/EMF fallback, но не реализуем заранее.

## 4. Probe B — WinRT print UI

Отдельный проект `temp/print_probe2`, переиспользует минимальный
command-list renderer из A. Цель — проверить современный системный UI,
системный preview и custom options, а не полный пагинатор bred4.

- **B0 — eligibility.**
  - B0a: unpackaged exe → `IPrintManagerInterop::GetForWindow`/
    `ShowPrintUIForWindowAsync` → современное окно. Если activation/identity
    не проходит — зафиксировать HRESULT.
  - B0b: если B0a не проходит — Sparse Package / external location:
    регистрация identity, минимальный манифест, подпись; проверить, что UI
    открывается и что это не требует полного MSIX-распространения.
  - Если оба пути неудобны/дороги — frontend B закрыт.
- **B1 — source/preview.** Реализовать `IPrintDocumentSource` (маркер),
  `IPrintDocumentPageSource` (`GetPreviewPageCollection`, `MakeDocument`) и
  `IPrintPreviewPageCollection` (`Paginate`, `MakePage`). Система даёт
  `IPrintDocumentPackageTarget`; preview target
  (`IPrintPreviewDxgiPackageTarget`) получаем из package target и вызываем
  `SetJobPageCount`, `DrawPage`, `InvalidatePreview`. 2–3 страницы, системный
  preview показывает наши страницы; PDF из `MakeDocument` через
  `ID2D1PrintControl`.
- **B2 — B&W, номера и диапазон.** `PrintTaskOptionDetails`:
  `CreateToggleOption` для `Black and white` (default on) и `Page numbers`
  (default on); `OptionChanged` → пересчёт/перерисовка preview. Проверить
  `PageRangeOptions`/`CustomPageRanges` (Win10 1803+). Поля не добавляем.
  Если custom options недоступны (старая ОС/сборка) — зафиксировать и
  решить: gate на Win10 1803+ или отдельный pre-print диалог (не Page Setup).
- **B3 — пагинация больших файлов.** Синтетический page count: время
  `Paginate`/`MakePage`, `SetJobPageCount(IntermediateCount/FinalCount)`,
  смена media/orientation, поведение preview, cancel/`Abort`, потоки.
  Оценить, нужен ли worker/async и можно ли читать `BrdDoc`/lex без гонок.
- **B4 — стоимость и совместимость.** Объём C++/COM, WinRT events,
  DXGI surfaces, тестируемость, импорты, Win10 1803+ зависимости.
- Отчёт: `docs/notes/print_probe_b_2026-12-01.md`; скриншоты, PDF, лог.

Критерий B: B0 проходит (unpackaged или приемлемый sparse), B1 preview/PDF
работают, B2 даёт B&W/номера/диапазон, B3 не превращается в заморозку
больших файлов. Если нет — frontend A.

## 5. Большие документы и page range

- Порог «большого» — предложение: > 2 млн строк, > 64 МиБ или оценка
  page count > 5000. Порог уточнить после замеров A/B.
- Перед открытием print UI — подготовка `brd_print` с прогрессом/отменой;
  для обычных файлов мгновенно. Готовый layout кэшируется.
- В WinRT-пути `Paginate` использует кэш, если media/orientation не
  менялись; при смене — пересчёт. Для больших файлов это надо делать
  асинхронно/с индикатором; иначе системный UI зависнет. Проверить в B3.
- Бумага для больших — через page range; PDF — разрешаем, но с
  предупреждением о размере/времени. Page count и max page нужны и для
  range, поэтому «не считать пагинацию» не получится.
- Фоновый доступ к `BrdDoc`/lex не вводим, пока не доказана безопасность;
  в v1 — UI-поток + прокачка сообщений/прогресс.

## 6. Критерии выбора frontend

- **A** — custom preview + `PrintDlgEx` + D2D print control: полный контроль
  над preview/опциями/прогрессом, тестируемо, обычный exe; минус — свой
  preview UI, legacy-диалог, B&W/номера только в нашем UI.
- **B** — WinRT print UI + page source/preview: современный системный UX,
  системный preview, стандартные настройки; минус — identity/sparse,
  async-пагинация, custom options ограничены Win10 1803+, полей нет,
  `Print Preview` — часть системного UI.
- B выбираем только если B0 проходит и B3 приемлем; иначе A. Общий
  page renderer/`brd_print` не меняется.

## 7. Deliverables и порядок

1. Этот план + аудит (`audit_plan_print_probes_2026-12-01.md`).
2. Probe A: A0 → A1 → A2/A3; отчёт. Только после отчёта — Probe B.
3. Probe B: B0 → B1 → B2 → B3/B4; отчёт.
4. Решение frontend; затем правки `ARCHITECTURE.md` §13, `PLAN.md` M8.5,
   `REQUIREMENTS.md`, `keys.md`; production-код.
5. Handoff mac/tty после Windows-этапа; mac получает тот же `brd_print` и
   семантику B&W/page numbers, но свой preview/print UI.

## 8. Non-goals v1

- Пользовательские поля/margins UI и Page Setup.
- Печать выделения, номера строк, колонтитулы с именем файла.
- Свой PDF-writer/headless PDF.
- Win7-печать.
- GDI/EMF как основной путь.
- Собственный preview в WinRT-варианте (если B выбран).

## 9. Открытые вопросы

1. Фиксированные поля: 0.75" или другое значение? Как резервировать footer.
2. B&W/page numbers в WinRT UI: `CreateToggleOption` (1803+) или отдельный
   pre-print диалог, если custom options недоступны.
3. `File → Print Preview` при системном preview: алиас системного UI или
   убрать отдельный пункт.
4. Порог большого документа и поведение (prepare/предупреждение/лимит).
5. Sparse Package: допустимая стоимость регистрации/подписи/распространения.
6. Реальный принтер: кто и когда прогоняет hardware margins/origin/v3-v4.
