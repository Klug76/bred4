# План: печать — общий контракт и две пробы (v3)

Дата: 2026-12-01. Статус: черновик v3; production-код bred4 не меняется.
v3 учитывает оба аудита (`audit_plan_print_probes_2026-12-01.md`,
`audit_plan_print_probes_2026-12-01_2.md`): core-контракт как C-ABI, split
style/job settings, mac print slice, threading/lifetime-чек-лист Windows B,
контракт снапшота правок, `BrdPrintPageRange`, семантика пустого документа
и отключённой подсветки. Исполняемый план первой пробы — отдельный документ
`plan_print_probe_a_2026-12-01.md`.

## 1. Зафиксированные решения

- **Windows first.** Печать — Windows-линия; mac/tty получают контракт через
  handoff. Win7-печать не поддерживается (package target factory — Win8+,
  WinRT UI — Win8+, custom options/page ranges — Win10 1803+); остальное
  приложение на Win7 работает, пункты печати недоступны.
- **GDI/EMF не тащим в v1.** Базовый путь — D2D/DWrite + `ID2D1PrintControl`
  + XPS/print package target. GDI/EMF — аварийный fallback в backlog, если
  реальный драйвер заставит.
- **Пользовательских полей и Page Setup нет.** Граница страницы —
  `ImageableRect` системы; собственных полей приложения нет. `File → Page
  Setup` убираем: бумага/ориентация/принтер — системный print UI (WinRT),
  свойства `PrintDlgEx` (frontend A), `NSPrintPanel` (mac), меню tty.
- **A4 по умолчанию.** Precedence: явный выбор в системном print UI >
  сохранённый системный default > A4. Если принтер не поддерживает A4 —
  fallback на системный default без ошибки. На mac `NSPrintInfo` может
  стартовать с Letter — A4 выставляем явно при отсутствии выбора.
- **Чёрно-белая печать важна.** B&W on → весь текст чёрный на белом,
  независимо от темы/подсветки. B&W off + подсветка on → светлая палитра.
  B&W off + подсветка off → plain black. Тёмная тема и HC в печать не
  попадают никогда.
- **Номера страниц** — опция, default on; `N / M` в нижней фиксированной
  полосе: N — абсолютный номер страницы, M — общее число страниц документа
  (выбранный диапазон M не меняет).
- **Стиль vs job settings.** `BrdPrintStyle` (monochrome, page_numbers) —
  персистентный стиль печати. Job settings (paper, orientation, copies,
  page ranges, printer) живут в системном print UI и в v1 не персистятся.
- **Storage по платформам.** Win — `settings.ini [print]` (только style);
  mac — `SettingsStore`/UserDefaults; tty — свой ini позже. Ini-модель на
  mac не тащим.
- **Снапшот правок.** Layout привязан к `content_version` документа. Правка
  во время активной печатной задачи → тихая отмена задачи + тост. mac
  `NSPrintPanel` модален и правила не требует; WinRT flyout (light-dismiss) —
  требует.
- **Пустой документ.** Пункты Print/Print Preview серые при отсутствии
  текста (как Select All); пустые страницы не печатаем.
- **Большие документы** — подготовка с прогрессом/отменой, предупреждение и
  page range; PDF больших документов допускаем. Page count считается
  заранее (диапазону нужен max page).
- **PDF** — только системный PDF-принтер (Microsoft Print to PDF; mac —
  системный «Save as PDF»); без headless и своего PDF-writer.
- **Реальный принтер локально не проверяется.** Пробы используют Microsoft
  Print to PDF; hardware margins/origin/v3-v4 — ручная приёмка у тестера.
- **MSIX/sparse package не автоматический блокер.** B0a — unpackaged; B0b —
  Sparse Package/external location с timebox и явным go/no-go (полноценный
  установщик и подпись — B закрываем).
- **Если выбран WinRT UI — preview системный.** Своё окно preview не делаем;
  `File → Print Preview` — алиас системного print UI. В frontend A preview
  собственный. На mac preview системный, на tty — свой pager (backlog).

## 2. Общий контракт печати (core, C-ABI)

Core не знает шрифтов, принтеров, тем и системных API: платформа даёт
геометрию в клетках и стиль, core разбивает документ на страницы. Свифт-линия
mac получает контракт через существующий мост `Bred4Core`
(`src/platform/mac/bridging/`), Win32 — напрямую.

```c
/* src/core/brd_print.h — C17, без windows.h */
typedef struct {
    uint32_t columns;        /* content width in cells, from DIP metrics */
    uint32_t rows_per_page;  /* body rows per page, footer excluded       */
    uint32_t tab_size;
} BrdPrintGeom;

typedef struct {
    bool monochrome;      /* default true */
    bool page_numbers;    /* default true */
} BrdPrintStyle;

/* Job-side 1-based inclusive ranges; count == 0 — all pages. */
typedef struct { uint32_t first, last; } BrdPrintPageRange;

typedef struct BrdPrintLayout BrdPrintLayout;   /* owns a temp BrdWrap */

BrdPrintLayout *brd_print_layout_create(BrdDoc *doc, const BrdPrintGeom *g);
void            brd_print_layout_destroy(BrdPrintLayout *l);
uint32_t        brd_print_content_version(const BrdPrintLayout *l);
uint64_t        brd_print_layout_rows(const BrdPrintLayout *l);
uint64_t        brd_print_page_count(const BrdPrintLayout *l);
/* page is 1-based; index < rows_per_page; false past the end */
bool            brd_print_row_at(BrdPrintLayout *l, uint64_t page,
                                 uint32_t index, BrdWrapRow *out);
```

Правила:

- `page_count = ceil(rows / rows_per_page)`; пустой документ не печатается.
- **`PageMetrics` — платформенный тип, не core**: paper/imageable/content/
  footer в DIP. Win — DEVMODE + `GetDeviceCaps` (A) или
  `PrintPageDescription` (B); mac — `NSPrintInfo.imageablePageBounds`
  (points, пересчитывается при смене paper/orientation). Core получает
  только клетки.
- **Footer**: `content = imageable`; `footer_h = line_h + 8 DIP` резервируется
  всегда — вкл/выкл номеров не меняет пагинацию; `body.h = content.h −
  footer_h`; при `body.h < line_h` номера на этой задаче отключаются.
- **Имя задания**: имя файла или «Untitled», ≤ 63 символов (лимит job name
  у package target).
- Полный `IDWriteTextLayout`/`CTFramesetter` на весь документ не
  используется: DWrite/CoreText — только глифы и метрики клетки/строки.

## 3. Слои

```
core:          brd_print + BrdPrintStyle + BrdPrintPageRange  (C17, no windows.h)
                 ↓ plain C (Win32) / Bred4Core bridge (mac, exists)
page painter:  Win32 — command list поверх общего D2D row/glyph engine (A5)
               mac   — CGContext/CoreText поверх RowSource + GridMetrics (mac slice)
               tty   — pager (backlog)
print frontend: WinRT print UI (B) | PrintDlgEx + свой preview (A)
               | NSPrintOperation + NSPrintPanel (mac) | CUPS (tty, backlog)
```

- **Один источник глифов.** Painter печати не пишет второй текстовый layout.
  Win — тот же D2D row cache в print mode (срез A5, production). Mac —
  сплит `RowPainter`: row-уровень (глифы/клетки/метки) переиспользуется
  печатью, экранные декорации (caret, selection, gutter, crosshair, find,
  диагностика) остаются в экранном painter и в печать не попадают.
- **Mac print slice обязателен.** Симметричен A5: `PrintView: NSView`
  (`knowsPageRange:` — 1-based `NSRange`, `rectForPage:` — 1-based, flipped
  координаты — сверху вниз, как экранный рендер), painter поверх
  `RowSource` + `GridMetrics`, `NSPrintOperation` + accessory. Handoff mac
  без этого среза не начинаем — иначе «переносимость без второго layout»
  не доказана.
- **tty не влияет на core API.** `libcups`/pager — tty-слой; core
  проектируем от Win/mac потребностей.

## 4. Кросс-платформенная картина

- **Windows B (WinRT)** и **macOS** — системный preview: система вызывает
  page provider и рисует preview/print сама. Windows A — Windows-исключение
  (собственный preview + legacy-диалог), нужен если identity/async у B
  окажутся неприемлемыми.
- **macOS.** Swift/AppKit (репозиторий mac — Swift, `.mm`-слой не вводим).
  `NSPrintOperation`/`NSPrintPanel`, page callbacks `NSView`, системный
  «Save as PDF». B&W: в общем `BrdPrintStyle`, UI-подача — accessory view
  `NSPrintPanel` или pre-print диалог (открытый вопрос); проверить, что
  смена accessory реально обновляет системный preview. Page numbers рисует
  `PrintView` в footer-полосе. Layout — `brd_print` через Bred4Core;
  `CTFramesetter` не используется.
- **tty/Linux.** Backlog/handoff, не v1. CUPS + свой pager; `text/plain`
  разбивает cups-filters и может разойтись с preview; свой PDF требует
  subset/CID/ToUnicode и шрифтов. Для grid-редактора точное совпадение
  важнее простоты: путь 1 только если приёмка докажет совпадение, иначе
  путь 2/отказ. `libcups` — зависимость tty-линии.

## 5. Probe A — базовый D2D/XPS-путь

Исполняемый план — `plan_print_probe_a_2026-12-01.md`. Суть: отдельный проект
`temp/print_probe1` (gitignored, не в CMake/гейте), C++/Win32, без кода
bred4; минимальный command-list renderer. Стадии: A0 — command list → WIC
PNG без диалогов; A1 — `PrintDlgEx` → DEVMODE → PrintTicket → package target
→ `CreatePrintControl` → `AddPage` → `Close` на Microsoft Print to PDF;
A2 — отмена/копии/диапазон/XPS-стрим, тайминги против порогов; A3 —
импорт-аудит и вывод для Win7-safe runtime-проба. A5 — интеграция реального
renderer — отдельный production-срез после выбора frontend, в пробу не
входит.

## 6. Probe B — WinRT print UI

`temp/print_probe2`, переиспользует минимальный renderer из A.

- **B0 — eligibility.** B0a: unpackaged `ShowPrintUIForWindowAsync`; B0b:
  sparse package/external location с timebox и go/no-go.
- **B1 — source/preview.** `IPrintDocumentSource` (маркер) +
  `IPrintDocumentPageSource` (`GetPreviewPageCollection`, `MakeDocument`) +
  `IPrintPreviewPageCollection` (`Paginate`, `MakePage`); preview target из
  package target: `SetJobPageCount`/`DrawPage`/`InvalidatePreview`. 2–3
  страницы A4; PDF из `MakeDocument` через `ID2D1PrintControl`.
- **B2 — B&W, номера и диапазон.** `CreateToggleOption` для `Black and
  white` и `Page numbers` (default on), `OptionChanged` → пересчёт preview;
  `PageRangeOptions`/`CustomPageRanges` (Win10 1803+). Настройки
  `PrintTaskOptions` (A4, `DisplayedOptions`) выставляем до показа UI.
  Frontend B поддерживает Win10 1803+; недоступность custom options —
  причина остаться на A.
- **B3 — пагинация больших файлов.** Синтетический page count; `Paginate`/
  `MakePage` тайминги, `SetJobPageCount(Intermediate/Final)`, смена
  media/orientation, отмена, потоки.
- **B4 — стоимость и совместимость.** Объём C++/COM/WinRT, тестируемость,
  импорты, согласованность с mac system preview.

**Threading/lifetime-чек-лист B (модель до кода, обязательные свойства):**

- `PrintTaskRequested` возвращает source быстро; тяжёлая подготовка
  (`brd_print` layout) — precompute до `ShowPrintUIForWindowAsync`.
- Колбэки (`OptionChanged`, `Paginate`, `MakePage`, `MakeDocument`) могут
  приходить не с UI-потока: доступ к документу — либо marshal в UI-поток,
  либо read-only layout-snapshot по ключу `(content_version, BrdPrintGeom)`;
  после `Paginate` ссылок на живой `BrdDoc` в page renderer нет.
- Один `ID2D1Device` на печатную задачу; command lists и
  `ID2D1PrintControl` — на нём; preview surface — DXGI того же device.
- Время жизни source/page collection/preview target — до
  `Completed`/`Abandoned`; cleanup строго после completion-события.
- Отмена: между `AddPage` на UI-потоке — гарантированный путь; `Cancel()`
  из watchdog-потока — проверить (Probe A A2 даёт первый сигнал); правка
  документа во время задачи → отмена задачи (снапшот-контракт §1).

## 7. Большие документы и page range

- Порог «большого» — стартово > 2 млн строк, > 64 МиБ или оценка
  page count > 5000; уточнить после замеров A/B.
- Перед открытием print UI — подготовка `brd_print` с прогрессом/отменой;
  для обычных файлов мгновенно; layout кэшируется по
  `(content_version, geom)`.
- В WinRT-пути `Paginate` использует кэш, если media/orientation не менялись;
  при смене — пересчёт; для больших файлов асинхронно/с индикатором, иначе
  системный UI зависнет. Проверить в B3.
- Бумага для больших — через page range; PDF — с предупреждением о
  размере/времени.
- Фоновый доступ к `BrdDoc`/lex не вводим, пока не доказана безопасность;
  в v1 — UI-поток + прокачка сообщений/прогресс, если это выдержит B3.

## 8. Критерии выбора frontend

- **A** — custom preview + `PrintDlgEx`: полный контроль, тестируемо,
  обычный exe, Win8+; минус — свой preview UI, legacy-диалог, расходится с
  mac-моделью системного preview.
- **B** — WinRT print UI: современный системный UX, системный preview,
  согласован с mac; минус — identity/sparse, async-пагинация, Win10 1803+.
- **Общий критерий: печать переносима на mac без второго layout/glyph
  engine** — page provider + `brd_print` одинаковы, mac slice (§3) заложен.
- B выбираем только если B0 проходит, B2 даёт B&W/номера/диапазон, B3
  приемлем, identity не ломает поставку; иначе A.

## 9. Deliverables и порядок

1. План v3 (этот документ) + исполняемый план Probe A; production-документы
   не трогаем до выбора frontend.
2. Probe A: A0 → A1 → A2 → A3; отчёт `print_probe_a_2026-12-01.md`.
3. Probe B: B0 → B1 → B2 → B3/B4; отчёт `print_probe_b_2026-12-01.md`.
4. Решение frontend; правки `ARCHITECTURE.md` §13, `PLAN.md` M8.5,
   `REQUIREMENTS.md`, `keys.md`.
5. Production: core `brd_print` + интеграционный срез реального renderer
   (A5) + mac slice; тесты (общая матрица + mac-кейсы); handoff mac/tty.

## 10. Non-goals v1

- Пользовательские поля/margins UI и Page Setup.
- Печать выделения, номера строк, колонтитулы с именем файла.
- Свой PDF-writer/headless PDF.
- Win7-печать.
- GDI/EMF как основной путь.
- Собственный preview в WinRT-варианте (если B выбран).
- tty-печать в v1 (backlog/handoff).

## 11. Открытые вопросы

1. Footer-полоса: `line_h + 8 DIP` — подтвердить визуально на A0 или
   изменить; поведение при `imageable.h` меньше полосы.
   — Подтверждено на A0/A1/B (визуально), осталось за автором.
2. A4: как задавать стартовое значение в `PrintDlgEx`/`PrintTaskOptions`/
   `NSPrintInfo`, если принтер не поддерживает A4.
   — Для B закрыто: `put_MediaSize(IsoA4)` до показа UI, доезжает до PDF
   (Probe B). Для A и mac — открыто.
3. B&W на macOS: accessory view `NSPrintPanel` или pre-print диалог
   (проверить обновление системного preview при смене).
4. `File → Print Preview` при системном preview: алиас системного UI или
   убрать отдельный пункт. — **Решено 01.12: пункт удаляется** (решение
   автора, вместе с выбором B).
5. Sparse Package: допустимая стоимость регистрации/подписи/поставки
   (timebox на B0b). — **Закрыто: B0b не потребовался** (unpackaged
   работает).
6. Порог большого документа и поведение при смене media/orientation.
   — Частично: repagination дешёвая (0.4–1.4 мс) при ленивом превью;
   порог — за планом production.
7. Реальный принтер: кто/когда прогоняет hardware margins/origin/v3-v4
   (чек-лист тестера).
8. B3 threading-модель: marshal vs read-only snapshot — выбрать по итогам
   B0–B2. — **Решено 01.12: snapshot (S) как основа + marshal точечно для
   control-plane** (см. §12; полный разбор —
   `design_print_threading_2026-12-01.md`).

## 12. Решение по итогам проб (01.12)

**Frontend — B (WinRT print UI)**, решение автора. Обоснование — отчёт
Probe B (`print_probe_b_2026-12-01.md`): unpackaged без sparse package
(поставка не меняется), тумблеры/A4/цвет end-to-end, отмена, 100-стр.
числа приемлемы (`AddPage` 284 мс total; `Close` 9.8 с — вне UI),
preview-контракт классический и ленивый.

**`File → Print Preview` — пункт удаляется** (не алиас): preview — часть
системного print UI (тот же `ShowPrintUIForWindowAsync`).

**Threading-контракт (№8) — snapshot как основа**:
- до показа UI, на UI-потоке: `brd_print_layout_create` (снапшот,
  ключ `(content_version, geom)`) + отдельный `ID2D1Device` задачи;
- pool-колбэки (`Paginate`/`MakePage`/`MakeDocument`) читают только
  снапшот + print-renderer + иммутабельный `BrdPrintStyle`; `BrdDoc`/lex
  не трогают;
- control-plane на UI-потоке: `PrintTaskRequested` (task/опции/тумблеры),
  `OptionChanged` (флаги стиля + `InvalidatePreview`), правка документа →
  сверка `content_version` → `Cancel()` + тост, `Completed` → teardown;
- пересоздание снапшота при смене media/orientation: marshal пул → UI с
  ожиданием + inline-фолбэк ( Paginate может прийти и на STA), кэш по
  `(content_version, geom)`;
- D2D: сериализация внутри печатной задачи (print-мьютекс, как в пробе,
  или MULTITHREADED factory), экранный device не шарится;
- lifetime: revoke/release строго после `Completed/Abandoned`;
  отмена — флаг между `AddPage`.

Следующий шаг — production-документы (§9 шаг 4): `ARCHITECTURE.md` §13,
`PLAN.md` M8.5, `REQUIREMENTS.md`, `keys.md` — с выбором B, без
`File → Print Preview`, с threading-контрактом выше.
