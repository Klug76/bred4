# Handoff: печать — общий контракт и статус проб — 01.12.2026

> Статус Probe A обновлён после A2: актуальная версия —
> `handoff_print_a2_2026-12-01.md`. Здесь сохранены архитектурный и
> mac/tty-контекст; §4 (статус проб) устарел.

Состояние: `main` на `33ad147`, дерево bred4 чистое. План v3 —
`docs/notes/plan_print_probes_2026-12-01.md`, исполняемый план Probe A —
`docs/notes/plan_print_probe_a_2026-12-01.md`, аудиты —
`audit_plan_print_probes_2026-12-01.md` (+дополнение) и
`audit_plan_print_probes_2026-12-01_2.md`, исходные заметки —
`printing-macos-tty.md`, `win_print.md`. Probe A реализован **вне
репозитория**: `E:\cpp\work\print_probe1` (win-машина, не коммитится);
стадия A0 прошла go. Production-код и `ARCHITECTURE.md`/`PLAN.md`/
`REQUIREMENTS.md` не тронуты; D2D-грабли — в `memo/facts-windows.md`
(«Print probe A0 — D2D pitfalls»).

## 1. Что решено (коротко, детали в плане v3)

- Windows first; Win7-печать нет; GDI/EMF — только аварийный fallback.
- Пользовательских полей и Page Setup нет: content rect = `ImageableRect`
  системы; бумага/ориентация/принтер — только системный print UI.
- **A4 по умолчанию** (сохранённый выбор > системный UI > A4; при отсутствии
  поддержки — fallback на системный default).
- **B&W default on** (важно из-за подсветки/тёмной темы); B&W off + подсветка
  on — светлая палитра; подсветка off — plain black; тёмная тема/HC в печать
  не попадают.
- **Номера страниц** default on: `N / M`, N — абсолютный, M — весь документ
  (диапазон не меняет M).
- Стиль vs job: `BrdPrintStyle` (monochrome, page_numbers) персистентен
  (win `settings.ini [print]`, mac SettingsStore); paper/orientation/range/
  copies — job settings системного UI, не персистятся.
- Снапшот: layout привязан к `content_version`; правка во время задачи —
  отмена задачи + тост (нужно для WinRT light-dismiss; модальный
  `NSPrintPanel` — нет).
- Пустой документ — пункты серые, пустых страниц нет.
- PDF только системными средствами (Microsoft Print to PDF / mac «Save as
  PDF»); без headless и своего writer.
- MSIX/sparse package не автоматический блокер: B0a unpackaged, B0b sparse с
  timebox; установщик+подпись — B закрыт.
- Если выбран WinRT UI — preview системный, `File → Print Preview` — алиас.
- Реальный принтер локально не проверяется (нет на стенде) — у тестера.

## 2. Общий контракт (core, C-ABI) — черновик API

```c
/* src/core/brd_print.h — C17, без windows.h */
typedef struct { uint32_t columns, rows_per_page, tab_size; } BrdPrintGeom;
typedef struct { bool monochrome, page_numbers; }             BrdPrintStyle;
typedef struct { uint32_t first, last; } BrdPrintPageRange; /* 1-based incl. */

typedef struct BrdPrintLayout BrdPrintLayout; /* owns a temp BrdWrap */

BrdPrintLayout *brd_print_layout_create(BrdDoc *doc, const BrdPrintGeom *g);
void            brd_print_layout_destroy(BrdPrintLayout *l);
uint32_t        brd_print_content_version(const BrdPrintLayout *l);
uint64_t        brd_print_layout_rows(const BrdPrintLayout *l);
uint64_t        brd_print_page_count(const BrdPrintLayout *l);
bool            brd_print_row_at(BrdPrintLayout *l, uint64_t page,
                                 uint32_t index, BrdWrapRow *out);
```

- Core не знает шрифтов/принтеров/тем: платформа даёт `columns`/
  `rows_per_page` из DIP-метрик и tab_size; page count =
  `ceil(rows/rows_per_page)`; layout владеет своим временным `BrdWrap`
  (не экранным).
- `PageMetrics` (paper/imageable/content/footer, DIP) — платформенный тип;
  на mac — из `NSPrintInfo.imageablePageBounds` (points, зависит от
  ориентации), на Win — DEVMODE+DC (A) или `PrintPageDescription` (B).
- Footer: `footer_h = line_h + 8 DIP` резервируется всегда (вкл/выкл
  номеров не меняет пагинацию); `body.h = imageable.h − footer_h`; при
  нехватке — номера отключаются на задаче.
- Имя задания: имя файла или «Untitled», ≤ 63 символов (лимит job name).
- mac получает контракт через существующий мост `Bred4Core`
  (`src/platform/mac/bridging/`); CoreText — только глифы/метрики,
  `CTFramesetter` **не** источник page breaks.

## 3. Слои и платформы

```
core:           brd_print + BrdPrintStyle + BrdPrintPageRange
                  ↓ C (Win32) / Bred4Core bridge (mac, существует)
page painter:   Win32 — command list поверх общего D2D row/glyph engine (A5)
                mac   — CGContext/CoreText поверх RowSource + GridMetrics
                tty   — pager (backlog)
print frontend: WinRT print UI (B) | PrintDlgEx + свой preview (A)
                | NSPrintOperation + NSPrintPanel (mac) | CUPS (tty)
```

- **Windows B (WinRT)** и **macOS** — системный preview: система вызывает
  page provider и рисует preview/print. **Windows A** (custom preview +
  `PrintDlgEx`) — Windows-исключение на случай, если identity/async B
  неприемлемы.
- **mac slice обязателен** и симметричен Windows A5: Swift/AppKit
  (`PrintView: NSView`: `knowsPageRange:` — 1-based `NSRange`, `rectForPage:`
  — 1-based, flipped-координаты сверху вниз, как экранный рендер), painter
  поверх `RowSource` + `GridMetrics` (`RowPainter` — экранное декорации,
  для печати нужен отдельный print painter/декорации, но те же row-данные),
  `NSPrintOperation` + accessory для B&W. mac-линия — Swift/AppKit, `.mm`
  не вводить. B&W на mac — открытый вопрос: accessory `NSPrintPanel` или
  pre-print диалог (проверить обновление системного preview).
- **tty** — backlog: CUPS + свой pager; `text/plain` разбивает cups-filters
  (может разойтись с preview), свой PDF требует subset/CID/ToUnicode;
  `libcups` — зависимость tty-линии. tty не влияет на core API.

## 4. Windows: состояние Probe A и следующие шаги

Проба: `E:\cpp\work\print_probe1\` — `probe.cpp` + `build_probe.bat`
(стадии по argv), артефакты в `out\` (probe фиксирует cwd на каталог exe).

- **A0 — СДЕЛАНО, go.** D3D11(hardware)+D2D1.1 device context → command
  list A4 794×1123 DIP (рамки, 40 строк ASCII/кириллица/CJK/табы, footer) →
  `DrawImage` replay в PNG @96/@192 + повтор @96. Числа: запись 2.1–3.6 мс;
  replay @96 2.0–2.5 мс первый, 0.29–0.41 мс повторный; 2x 0.5–4 мс; PNG
  save 18–68 мс; два replay байт-в-байт идентичны. PNG корректен
  визуально (рамки, текст, footer по центру).
- **A1 — СЛЕДУЮЩИЙ, интерактивный.** `PrintDlgEx` (PD_RETURNDC для
  метрик) → DEVMODE/DEVNAMES → `PTConvertDevModeToPrintTicket` (job scope,
  `Seek(0)`) → `CreateDocumentPackageTargetForPrintJob(printer, job, NULL,
  ticket, &target)` → `CreatePrintControl(wic, target, props 300 rasterDpi,
  sRGB)` (+ контрольный прогон с `nullptr` props) → command lists →
  `AddPage`/`Close` на Microsoft Print to PDF. Проверки: PDF валиден,
  страница == DEVMODE ±0.5 мм, ориентация, **текст не растр**, page count;
  QPC `AddPage`/`Close`. Диалоги (выбор принтера, Save As) кликает автор.
- **A2.** Отмена: (a) watchdog-поток `target->Cancel()` — разведка
  (STA/`RPC_E_WRONG_THREAD`), (b) между `AddPage` на UI-потоке —
  гарантированный production-путь; копии/диапазон (`nCopies`, ranges) —
  фактическое поведение PDF-принтера; `--xps` через `jobOutputStream`
  (валидация `PK`). Пороги: cancel ≤ 2 с, p95 `AddPage` ≤ 250 мс,
  `Close`(100) ≤ 5 с.
- **A3.** `dumpbin //imports`: какие Win8+-импорты остаются, вывод
  Win7-safe пути для bred4 (runtime-проб по образцу D3D-бэкенда M8).
- **Probe B (после отчёта A).** `E:\cpp\work\print_probe2`: B0a unpackaged
  `IPrintManagerInterop::GetForWindow`/`ShowPrintUIForWindowAsync`; B0b
  sparse package (timebox, go/no-go); B1 source/preview (`IPrintDocumentSource`
  маркер + `IPrintDocumentPageSource` + `IPrintPreviewPageCollection`,
  preview target из package target); B2 toggles B&W/page numbers + page
  ranges (Win10 1803+, настройки `PrintTaskOptions` до показа UI); B3
  пагинация больших файлов. **Threading/lifetime-чек-лист B** (план v3 §6):
  быстрый `PrintTaskRequested` (precompute до UI), marshal или read-only
  snapshot, один `ID2D1Device`, cleanup после `Completed`/`Abandoned`,
  отмена между `AddPage`, снапшот-контракт.
- **A5 — production-срез** после выбора frontend: command-list target +
  print mode на реальном D2D row cache/glyph engine, PNG-сверка с экраном,
  mono/color, отсутствие UI-слоёв. mac slice — симметричный этап.

Критерий выбора frontend (план v3 §8): печать переносима на mac без второго
layout/glyph engine; B — только если B0/B2/B3 и поставка приемлемы.

## 5. D2D-грабли из A0 (важно для production painter)

Полный список — `memo/facts-windows.md`, блок «Print probe A0 — D2D
pitfalls». Кратко: WIC-interop-битмап не может быть target (`0x88990024`) —
рисуем в `ID2D1Bitmap1` `D2D1_BITMAP_OPTIONS_TARGET`, затем `CopyFromBitmap`
в `CPU_READ|CANNOT_DRAW` и `Map`/`Unmap`; `TARGET`+`CPU_READ` —
взаимоисключающие; PNG-encoder не ест `32bppPRGBA` — `IWICFormatConverter`
в `32bppRGBA` перед `WriteSource`; lock stride ≠ map pitch; табы —
`SetIncrementalTabStop`; replay векторный (масштаб = `SetTransform`).

## 6. Открытые вопросы

1. Footer `line_h + 8 DIP` — подтвердить визуально на A0/A1 или изменить.
2. A4, если принтер не поддерживает: как задавать в `PrintDlgEx`/
   `PrintTaskOptions`/`NSPrintInfo`.
3. B&W на mac: accessory `NSPrintPanel` или pre-print диалог.
4. `File → Print Preview` при системном preview: алиас или убрать пункт.
5. Sparse Package: допустимая стоимость (timebox B0b).
6. Порог большого документа (>2 млн строк/64 МиБ/5000 страниц — стартово)
   и поведение при смене media/orientation.
7. Тестер с принтером: hardware margins/origin/v3-v4/A4-Letter/landscape.
8. B3 threading-модель: marshal vs read-only snapshot.

## 7. Non-goals v1

Пользовательские поля/Page Setup; печать выделения/номеров строк/колонтитулов
с именем; свой PDF-writer/headless; Win7-печать; GDI/EMF как основной путь;
собственный preview в WinRT-варианте; tty-печать в v1.

## 8. Индекс документов

- План v3: `docs/notes/plan_print_probes_2026-12-01.md`
- План Probe A: `docs/notes/plan_print_probe_a_2026-12-01.md`
- Аудиты: `audit_plan_print_probes_2026-12-01.md` (+дополнение),
  `audit_plan_print_probes_2026-12-01_2.md`
- Заметки: `printing-macos-tty.md`, `win_print.md`
- Факты: `memo/facts-windows.md` («Print probe A0 — D2D pitfalls»)
- Коммиты: `3f07d15` (план v1+аудит), `bd09a24` (v2+дополнение),
  `414337e` (аудит №2 + md-заметки), `ddbe5a8` (план v3 + Probe A план),
  `33ad147` (A0 memo/facts).
