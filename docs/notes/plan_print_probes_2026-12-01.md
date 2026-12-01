# План: печать — две пробы и общий page provider (v2)

Дата: 2026-12-01. Статус: черновик v2; production-код bred4 не меняется.
v2 учитывает аудит `audit_plan_print_probes_2026-12-01.md`, решение «A4 по
умолчанию», отказ от пользовательских полей/Page Setup и заметку
`printing-macos-tty.md` (общая архитектура page provider). Документ
фиксирует порядок проб: сначала базовый D2D/XPS-путь, затем WinRT print UI.
Итоговый frontend выбирается после отчётов.

## 1. Зафиксированные решения

- **Windows first.** Печать — Windows-линия; mac/tty получают контракт через
  handoff. Win7-печать не поддерживается: package target factory — Win8+,
  WinRT UI — Win8+, custom options/page ranges — Win10 1803+. Остальное
  приложение на Win7 работает; пункты печати недоступны.
- **GDI/EMF не тащим в v1.** Базовый путь — Direct2D/DirectWrite +
  `ID2D1PrintControl` + XPS/print package target. GDI/EMF — только аварийный
  fallback в backlog, если реальный драйвер заставит.
- **Пользовательских полей и Page Setup нет.** Отдельный margins UI не
  делаем. Граница страницы — `ImageableRect`, который отдаёт система;
  собственных полей приложения нет. `File → Page Setup` убираем: бумага,
  ориентация и принтер — в системном print UI (WinRT), свойствах
  `PrintDlgEx` (frontend A), `NSPrintPanel`/`NSPrintInfo` (mac) или меню
  tty. Единственная фиксированная полоса внутри `ImageableRect` — footer для
  номеров страниц (см. §2).
- **A4 по умолчанию.** Если система/принтер не дают явного выбора, стартовая
  бумага — A4. Системный print UI может её изменить; это нормально. Если
  принтер не поддерживает A4 — fallback на системный default, без ошибки.
- **Чёрно-белая печать важна.** Default — monochrome on; весь текст чёрный
  на белом независимо от темы/подсветки. Color (если включён) — палитра
  светлой темы, фон всегда белый, тёмная тема не используется. На mac способ
  подачи B&W — отдельный handoff-вопрос (accessory у `NSPrintPanel` или
  pre-print диалог), но опция обязана быть в общем `PrintOptions`.
- **Номера страниц** — опция, default on; колонтитул `N / M` в нижней
  фиксированной полосе; при печати диапазона N — абсолютный номер, M —
  общее число страниц документа.
- **Большие документы** — подготовка с прогрессом/отменой, предупреждение и
  page range. PDF больших документов допускаем; бумага для сверхбольших —
  через page range. Page count всё равно считается заранее.
- **PDF** — только системный PDF-принтер (Microsoft Print to PDF; на mac —
  системный «Save as PDF»); без headless и своего PDF-writer.
- **Реальный принтер локально не проверяется.** Пробы используют Microsoft
  Print to PDF; hardware margins/origin/v3-v4 — ручная приёмка у тестера.
- **MSIX/sparse package не считаем автоматическим блокером.** B0a —
  unpackaged; B0b — Sparse Package/external location с timebox и явным
  go/no-go. Если identity требует установщика/подписи/смены поставки —
  frontend B закрываем, выбираем A.
- **Если выбран WinRT UI — preview системный.** Своё окно preview не
  делаем; `File → Print Preview` открывает тот же системный print UI с
  preview (алиас), если не решим иначе. В frontend A preview собственный.
  На mac preview системный (`NSPrintOperation`), на tty — свой pager
  (backlog).

## 2. Общие слои (не зависят от frontend)

- `brd_print` в core: временный `BrdWrap` с шириной в клетках, `columns` и
  `rows_per_page` из DIP-метрик, `page_count = ceil(total_rows /
  rows_per_page)`, `row_at(page, index)`. Полный `IDWriteTextLayout`/
  `CTFramesetter` на весь документ не используется; CoreText/DirectWrite —
  только глифы и метрики.
- **`PageMetrics`** (platform-provided): paper size (default A4), orientation,
  `imageable` rect. Никаких app margins. Content rect формируется так:
  ```
  content = imageable
  footer_h = line_h + 8 DIP   // резервируется всегда
  if content.h > footer_h + line_h:
      body.h = content.h - footer_h
  else:
      page numbers отключаются/предупреждение, body.h = content.h
  ```
  Footer — фиксированная полоса внутри imageable; это не пользовательское
  поле. Резерв всегда, чтобы включение/выключение номеров не меняло
  пагинацию.
- **Page provider** (общий контракт для платформ):
  ```
  page_count()
  page_metrics(page) -> {paper, imageable, content, footer}
  render_page(page, target, options)
  ```
  Windows B адаптирует его к `IPrintPreviewPageCollection`/
  `IPrintDocumentPageSource`; mac — к `NSView` (`knowsPageRange:`,
  `rectForPage:`, `drawRect:`); Windows A — к своему preview/PrintDlgEx;
  tty — к pager/CUPS. Frontend/UI не входит в общий контракт.
- **Page renderer**: command list/страница, белый фон, строки текста,
  mono/color, номер страницы. Без caret/selection/gutter/crosshair/
  диагностики/невидимок. Один источник глифов с экранным D2D-рендерером
  (command-list target + print mode или общий row builder); второй текстовый
  layout не пишем.
- **`PrintOptions`** (общие): monochrome (default on), page_numbers (default
  on), print font 10 pt Consolas (на mac — соответствующий mono-шрифт),
  wrap always, tab size из документа, default A4. Persist в `settings.ini`
  `[print]`; frontend B может держать значения в custom options текущего
  task.
- **A4 precedence:** явный выбор в системном print UI/`PrintTaskOptions`/
  `NSPrintInfo` > сохранённый системный default > A4. Для PDF-принтера
  стартовое значение — A4, если API позволяет.

## 3. Кросс-платформенная картина

- **Общий слой** — `brd_print` + PageMetrics + page provider + `PrintOptions`
  + page renderer (по платформе). Пагинация везде наша; не `CTFramesetter`/
  `GetLineMetrics` и не «пусть фильтр печати разобьёт».
- **Windows B (WinRT)** и **macOS** обе используют системный preview:
  система вызывает page provider и рисует preview/print; своего preview
  окна нет. Это архитектурно согласовано.
- **Windows A** (custom preview + `PrintDlgEx`) — исключение: собственный
  preview и legacy-диалог; нужен, если WinRT identity/async окажутся
  неприемлемыми.
- **macOS.** `NSPrintOperation` + `NSPrintPanel`, `NSPrintInfo.
  imageablePageBounds`, page callbacks `NSView`. Система сама делает preview
  и PDF («Save as PDF»). B&W: в общем `PrintOptions`, но UI-подача — handoff:
  accessory view у `NSPrintPanel` или pre-print диалог; нельзя терять
  опцию. Page numbers рисует `NSView` в footer-полосе. Репозиторий mac —
  Swift/AppKit, поэтому «тонкий .mm» из заметки не обязателен; это не
  Objective-C-проект.
- **tty/Linux.** Печать — backlog/handoff, не v1. CUPS + свой pager; два
  пути: `text/plain` (разбивку делает cups-filters, может разойтись с
  preview) или свой PDF (нужен subset/CID/ToUnicode и шрифты). Для grid-
  редактора точное совпадение страниц важнее простоты; путь 1 — только если
  приёмка докажет совпадение, иначе путь 2/отказ. B&W там естественная,
  page numbers рисует приложение. `libcups` — отдельная зависимость tty-
  линии, не тащим в Windows/mac.
- **Page numbers** — общая опция; footer-полоса и `N / M` одинаковы по
  смыслу, рисуются платформенным renderer.

## 4. Probe A — базовый D2D/XPS-путь

`temp/print_probe1` (gitignored, не в CMake/гейте). C++/Win32, без кода
bred4; минимальный command-list renderer.

- **A0 — preview без печати.** D3D11/D2D device → command list → страница
  A4 с текстом, рамкой по `ImageableRect`/content, footer `1 / 1` → WIC PNG.
  Проверить vector replay, масштаб, DPI.
- **A1 — PDF.** `PrintDlgEx` (printer/copies/page range/orientation, A4
  стартово, если поддерживается) → DEVMODE/DEVNAMES →
  `PTConvertDevModeToPrintTicket` → `CreateDocumentPackageTargetForPrintJob`
  → `CreatePrintControl` → `AddPage` → `Close` на Microsoft Print to PDF.
  Проверить: текст в PDF выделяется; page size/orientation/imageable/content/
  page count; сравнить с PNG; QPC вокруг `AddPage`/`Close`.
- **A2 — PDF-only границы и отмена.** `jobOutputStream = NULL`
  (Microsoft-пример подтверждает), `target->Cancel()` на job из многих
  страниц, copies/page range. Origin/hardware margins/обрезка полей —
  залогировать, но физический принтер отложить до тестера. Предварительные
  пороги: cancel виден ≤ 2 с, p95 `AddPage` ≤ 250 мс на локальном PDF,
  `Close` для ~100 страниц ≤ 5 с; если хуже — worker/прогресс или пересмотр.
- **A3 — совместимость загрузки.** `dumpbin /imports`; отсутствие Win8-only
  статических импортов для bred4 на Win7; capability probe фабрики.
- **A5 — интеграция реального renderer.** Отдельный production-срез после
  выбора frontend (не standalone probe): command-list target + print mode на
  реальном D2D row cache/glyph engine, PNG-сверка с экраном, mono/color,
  отсутствие UI-слоёв. Без этого нельзя считать, что страничный рендер
  переиспользован.
- Отчёт: `docs/notes/print_probe_a_2026-12-01.md`; артефакты `probe.log`,
  PNG, PDF.

Критерий A: package target работает; PDF текстовый; content rect/footer/page
count предсказуемы; cancel/время приемлемы для PDF; Win7-загрузка не
ломается. Если нет — обсуждаем GDI/EMF fallback, но не реализуем заранее.

## 5. Probe B — WinRT print UI

`temp/print_probe2`, переиспользует минимальный command-list renderer из A.

- **B0 — eligibility.**
  - B0a: unpackaged exe → `IPrintManagerInterop::GetForWindow`/
    `ShowPrintUIForWindowAsync` → современное окно.
  - B0b: если B0a не проходит — Sparse Package/external location: манифест,
    подпись, регистрация, установка/обновление/удаление, права, влияние на
    Win7/поставку. Timebox и явный go/no-go; если это полноценный установщик
    и подпись — B закрываем.
- **B1 — source/preview.** Реализовать `IPrintDocumentSource` (маркер),
  `IPrintDocumentPageSource` (`GetPreviewPageCollection`, `MakeDocument`) и
  `IPrintPreviewPageCollection` (`Paginate`, `MakePage`). Система даёт
  `IPrintDocumentPackageTarget`; preview target
  (`IPrintPreviewDxgiPackageTarget`) получаем из package target:
  `SetJobPageCount`, `DrawPage`, `InvalidatePreview`. 2–3 страницы A4,
  системный preview показывает наши страницы; PDF из `MakeDocument` через
  `ID2D1PrintControl`.
- **B2 — B&W, номера и диапазон.** `PrintTaskOptionDetails`:
  `CreateToggleOption` для `Black and white` (default on) и `Page numbers`
  (default on); `OptionChanged` → пересчёт/перерисовка preview.
  `PageRangeOptions`/`CustomPageRanges` (Win10 1803+). Полей нет.
  **Решение:** frontend B поддерживает Win10 1803+ (custom options/page
  ranges — часть требований); если custom options недоступны — B не
  используется, остаётся A. Это надо проверить в B0/B2.
- **B3 — пагинация больших файлов.** Синтетический page count; время
  `Paginate`/`MakePage`, `SetJobPageCount(Intermediate/Final)`, смена
  media/orientation, поведение preview, cancel/`Abort`, потоки. **Модель до
  кода:** precompute `brd_print` до показа UI; `Paginate` использует кэш,
  если настройки не менялись; при смене — пересчёт; для больших файлов —
  выбранный механизм (marshal в UI, worker с read-only snapshot/локом или
  отказ от B для больших). Без этой модели B не выбираем.
- **B4 — стоимость и совместимость.** Объём C++/COM/WinRT, DXGI surfaces,
  тестируемость, импорты, зависимости от Win10 1803+, cross-platform
  согласованность с mac system preview.
- Отчёт: `docs/notes/print_probe_b_2026-12-01.md`; скриншоты, PDF, лог.

Критерий B: B0 проходит (unpackaged или приемлемый sparse), B1 preview/PDF
работают, B2 даёт B&W/номера/диапазон, B3 не превращается в заморозку
больших файлов, identity не ломает поставку. Если нет — frontend A.

## 6. Большие документы и page range

- Порог «большого» — стартово > 2 млн строк, > 64 МиБ или оценка page count
  > 5000; уточнить после замеров A/B.
- Перед открытием print UI — подготовка `brd_print` с прогрессом/отменой;
  для обычных файлов мгновенно. Готовый layout кэшируется.
- В WinRT-пути `Paginate` использует кэш, если media/orientation не
  менялись; при смене — пересчёт. Для больших файлов это надо делать
  асинхронно/с индикатором; иначе системный UI зависнет. Проверить в B3.
- Бумага для больших — через page range; PDF — разрешаем, но с
  предупреждением о размере/времени. Page count и max page нужны и для
  range, поэтому «не считать пагинацию» не получится.
- Фоновый доступ к `BrdDoc`/lex не вводим, пока не доказана безопасность;
  в v1 — UI-поток + прокачка сообщений/прогресс, если это выдержит B3.

## 7. Критерии выбора frontend

- **A** — custom preview + `PrintDlgEx` + D2D print control: полный контроль
  над preview/опциями/прогрессом, тестируемо, обычный exe, Win8+; минус —
  свой preview UI, legacy-диалог, B&W/номера только в нашем UI; расходится с
  mac-моделью системного preview.
- **B** — WinRT print UI + page source/preview: современный системный UX,
  системный preview, стандартные настройки, согласован с mac; минус —
  identity/sparse, async-пагинация, Win10 1803+, полей нет, `Print Preview`
  — системный/алиас.
- B выбираем только если B0 проходит, B3 приемлем, B2 даёт B&W/номера/
  диапазон и sparse/поставка приемлемы; иначе A. Общий page provider/
  `brd_print` не меняется.

## 8. Deliverables и порядок

1. Этот план + аудит; production-документы не трогаем до выбора frontend.
2. Probe A: A0 → A1 → A2/A3; отчёт. После отчёта — Probe B.
3. Probe B: B0 → B1 → B2 → B3/B4; отчёт.
4. Решение frontend; затем правки `ARCHITECTURE.md` §13, `PLAN.md` M8.5,
   `REQUIREMENTS.md`, `keys.md`; production-код.
5. Интеграция реального page renderer (A5-срез) и тесты; затем handoff
   mac/tty. mac получает тот же `brd_print`/PageMetrics/PrintOptions и
   системный preview; tty — отдельный CUPS/pager handoff в backlog.

## 9. Non-goals v1

- Пользовательские поля/margins UI и Page Setup.
- Печать выделения, номера строк, колонтитулы с именем файла.
- Свой PDF-writer/headless PDF.
- Win7-печать.
- GDI/EMF как основной путь.
- Собственный preview в WinRT-варианте (если B выбран).
- tty-печать в v1 (backlog/handoff).

## 10. Открытые вопросы

1. Footer-полоса: `line_h + 8 DIP` — подтвердить/изменить; поведение при
   `imageable.h` меньше полосы.
2. A4: как задавать стартовое значение в `PrintDlgEx`/`PrintTaskOptions`/
   `NSPrintInfo`, если принтер не поддерживает A4.
3. B&W на macOS: accessory view `NSPrintPanel` или pre-print диалог.
4. `File → Print Preview` при системном preview: алиас системного UI или
   убрать отдельный пункт.
5. Sparse Package: допустимая стоимость регистрации/подписи/поставки.
6. Порог большого документа и поведение при смене media/orientation.
7. Реальный принтер: кто/когда прогоняет hardware margins/origin/v3-v4.
