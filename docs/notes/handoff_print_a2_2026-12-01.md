# Handoff: печать — Probe A (A0–A2) и общий контракт — 01.12.2026

> **Заменён**: `handoff_print_m8_5_s1_2026-12-01.md` (Probe B завершён,
> выбран frontend B, threading-контракт, M8.5 срез 1). Ниже — статус Probe A
> на момент написания.

Состояние на конец дня: A0, A1 (props и `--nullprops`), A2, A3 — **GO**.
Probe A живёт **вне репозитория**:
`E:\cpp\work\print_probe1` (`probe.cpp` + `build_probe.bat`, артефакты в
`out/`), не коммитится. Production-код и `ARCHITECTURE.md`/`PLAN.md`/
`REQUIREMENTS.md` не тронуты. Этот handoff заменяет
`handoff_print_2026-12-01.md` в части статуса Probe A; архитектурные
решения и mac/tty-контекст оттуда сохранены ниже.

## 1. Что доказано на стенде

Стенд: Windows 11 23H2 (22631), VS 18 Community, Microsoft Print to PDF
(порты `PORTPROMPT:`/`FILE:`); Adobe PDF — принтер по умолчанию.
Бумага в прогонах — системная Letter (paper size в Win11-диалоге спрятан
в «More settings»); A4-default — задача production-кода.

- **A0 (D2D command list → PNG)** — GO. D3D11(hardware)+D2D1.1 → command
  list A4 → replay @96/@192; replay 2.02/0.25 мс, 2x 0.39 мс, PNG 18–67 мс;
  два replay байт-в-байт.
- **A1 (PrintDlgEx → PrintTicket → package target → PDF)** — GO.
  `PrintDlgExW` → `DEVMODEW` → `PTConvertDevModeToPrintTicket(kPTJobScope)`
  (тикет 9144 байта) → `CreateDocumentPackageTargetForPrintJob` →
  `CreatePrintControl` (rasterDpi 300, sRGB) → 3×`AddPage` → `Close`.
  PDF валиден (`qpdf --check`), 3 страницы, 612×792 pt, текст векторный
  (`pdftotext` — кириллица и CJK; `pdfimages -list` пуст). props 300 dpi
  vs `nullptr` (150 dpi): PDF по 165 595 байт, текстовый слой идентичен,
  рендеры страниц пиксельно идентичны. Imageable у PDF-принтера — полный
  лист (offset 0,0; 5100×6600 @600 dpi).
- **A2 (длинный job, отмена, копии/диапазон, XPS)** — GO по отмене и
  числам, поведение copies/XPS задокументировано:
  - 100 страниц: `AddPage` p50 3.11 / p95 4.06 / max 12.99 мс, total
    334.76 мс; **`Close` 12 172 мс**; PDF 100 стр., 328 658 байт.
  - Отмена между `AddPage` (после №10): `Cancel()` S_OK 0.50 мс,
    `Close` → `0x8007003F` за 8.7 мс, латентность 9.3 мс; частичный PDF
    0 байт.
  - Watchdog-отмена (M=100 мс, direct): `Cancel()` из MTA-потока вернул
    S_OK (без `RPC_E_WRONG_THREAD` — target in-proc), `AddPage` №21 →
    `0x8007003F`, `Close` → `0x8899002B`, латентность 4.7 мс; PDF 0 байт.
  - `--range 2-3`: диалог вернул `PD_PAGENUMS` и 2–3; напечатано 2 стр.,
    footer `2 / 3`, `3 / 3`.
  - `--copies 2`: Win11-диалог сбросил `copies=1`/`dmCopies=1`, дублей
    нет — копии управляются только через ticket/WinRT-опции.
  - `--xps`: `jobOutputStream` с PDF-принтером получил **PDF** (`%PDF`,
    165 595 байт, 3 стр.), не XPS (XPS-принтера на стенде нет);
    `--xps --cancel-after-page 1`: `Close` `0x8007003F`, сохранение
    потока `0x8000FFFF`, частичного артефакта нет.

## 2. Грабли Win11/API (production-critical)

- Win11 23H2 перенаправляет `PrintDlgEx` в **новый системный диалог**
  (`Printing from Win32 application. - Print`, `ApplicationFrameWindow`
  в explorer.exe); контракт hDevMode/hDevNames/hDC сохраняется.
- `PrintDlgExW` отдаёт **Unicode `DEVMODEW`** (dmSize=220, driverExtra=5200);
  при сборке без `UNICODE` `DEVMODE` — это `DEVMODEA` (156 байт), чтение
  даёт мусор, `PTConvertDevModeToPrintTicket` падает `E_INVALIDARG`.
  В production-обёртке обязателен `DEVMODEW`/UNICODE-сборка.
- `CLSID_PrintDocumentPackageTargetFactory` = `348ef17d-6c81-4982-92b4-
  ee188a43867a` (CLSID кокласса из `DocumentTarget.idl`), регистрация
  in-proc в `XpsDocumentTargetPrint.dll`; `d2959bf7-…` — IID интерфейса
  (ошибка на нём даёт `REGDB_E_CLASSNOTREG`). В SDK-lib CLSID не
  определён — GUID литералом.
- Скрытый owner делает окно печати недоступным в Alt+Tab/taskbar; в пробе
  видимое пустое родительское окно 480×320 (`parent window shown`) —
  диалог открывается поверх него. Frontend A в production всё равно будет
  иметь своё окно/preview.
- Галка «Print to file» переключает порт `PORTPROMPT:` ↔ `FILE:`; оба
  варианта доходят до Save As и дают PDF. Paper size в новом диалоге —
  только в «More settings».
- После отмены job удалён (`Close` → `0x8007003F`, иногда
  `0x8899002B`); частичный PDF — 0 байт, поток после отмены не читается
  (`0x8000FFFF`). Повторно использовать команды/поток нельзя.

## 3. Выводы для production

- **`Close` блокирует** (12.2 с на 100 стр.) — печать обязана идти в
  рабочий поток с прогрессом и отменой; p95 `AddPage` (4 мс) сам по себе
  UI-поток не рвёт, но job целиком — нельзя.
- **Отмена**: между `AddPage` — гарантированный путь (≤10 мс); watchdog
  `Cancel()` из MTA на in-proc target работает, но для WinRT B нужен
  явный контракт потоков (marshal/read-only snapshot, cleanup после
  `Completed`/`Abandoned`).
- **Копии** не управляются через Win11 `PrintDlgEx`/PDF-принтер — задавать
  в print ticket (`PrintTaskOptions`) или DEVMODE.
- **A4-default** задавать до показа системного UI (DEVMODE/ticket); иначе
  пользователь увидит системную бумагу.
- **XPS** через `jobOutputStream` с PDF-принтером не получается (пишется
  PDF); XPS в v1 не продукт. Для тестов — XPS-принтер или отдельный API.
- **Imageable/origin**: у PDF-принтера imageable = полный лист; у
  реального принтера origin — угол физического листа, поля меньше
  hardware minimum будут обрезаны. Проверка — только тестером.

## 4. Контракт и слои (без изменений)

```
core:           brd_print + BrdPrintStyle + BrdPrintPageRange
                  ↓ C (Win32) / Bred4Core bridge (mac)
page painter:   Win32 — command list поверх общего D2D row/glyph engine (A5)
                mac   — CGContext/CoreText поверх RowSource + GridMetrics
                tty   — pager (backlog)
print frontend: WinRT print UI (B) | PrintDlgEx + свой preview (A)
                | NSPrintOperation + NSPrintPanel (mac) | CUPS (tty)
```

- Windows first; Win7-печать нет; GDI/EMF — только аварийный fallback.
- Пользовательских полей/Page Setup нет: content rect = `ImageableRect`
  системы; бумага/ориентация/принтер — системный print UI.
- A4 по умолчанию (сохранённый выбор > системный UI > A4; fallback на
  системный default), B&W default on, номера `N / M` (N абсолютный, M —
  весь документ), стиль (`BrdPrintStyle`) персистентен, job settings — нет.
- Снапшот layout привязан к `content_version`; правка во время задачи —
  отмена + тост (WinRT light-dismiss; `NSPrintPanel` модален).
- Пустой документ — пункты серые; PDF только системными средствами.
- mac: Swift/AppKit, `knowsPageRange:`/`rectForPage:` 1-based, flipped
  координаты, `NSPrintInfo.imageablePageBounds` в points; CoreText — только
  глифы, не page breaks. B&W на mac (accessory/pre-print) — открыт.
- tty/CUPS — backlog, не влияет на core API.

## 5. Открытые вопросы (обновлено)

1. Footer `line_h + 8 DIP` — в A0/A1 визуально на месте; финальное решение
   за автором.
2. A4-default: как задавать в `PrintDlgEx`/`PrintTaskOptions`/`NSPrintInfo`
   (Win11-диалог прячет paper size; входной DEVMODE не проверен).
3. B&W на mac: accessory `NSPrintPanel` или pre-print диалог.
4. `File → Print Preview` при системном preview: алиас или убрать.
5. Sparse Package: допустимая стоимость (timebox B0b).
6. Порог большого документа: 100 стр. — норм по AddPage, но `Close` 12 с;
   точный порог и поведение при смене media/orientation — за планом v3.
7. Тестер с принтером: hardware margins/origin, v3-v4, A4/Letter/landscape.
8. B3 threading-модель: marshal vs read-only snapshot (A2 даёт данные:
   watchdog Cancel работает, но нужен контракт).

## 6. Следующие шаги

1. ~~A3~~ — **выполнена, GO**: Win8+/Win10+-only статических импортов нет,
   `documenttarget` в импортах отсутствует (фабрика через `CoCreateInstance`
   по GUID, `CreateDocumentPackageTargetForPrintJob` — метод интерфейса),
   prntvpt-ординалы 2/4/9 — `PTOpenProvider`/`PTCloseProvider`/
   `PTConvertDevModeToPrintTicket` (Vista+). Win7-safe путь: per-TU
   Win10-дефайны + QI/`CoCreateInstance`-пробы по образцу D3D-бэкенда M8.
   Детали — отчёт, раздел «A3 — импорт-аудит».
2. Финализировать отчёт `print_probe_a_2026-12-01.md` (добавить A3). — **сделано**.
3. Выбор frontend по плану v3 §8: печать переносима на mac без второго
   layout/glyph engine; B — только если B0/B2/B3 и поставка приемлемы.
4. **Probe B** (после отчёта A): B0a unpackaged
   `IPrintManagerInterop::GetForWindow`/`ShowPrintUIForWindowAsync`;
   B0b sparse package (timebox, go/no-go); B1 source/preview
   (`IPrintDocumentSource` + `IPrintDocumentPageSource` +
   `IPrintPreviewPageCollection`, preview target из package target);
   B2 toggles B&W/page numbers + page ranges (Win10 1803+); B3 пагинация
   больших файлов. Threading/lifetime-чек-лист B — план v3 §6.
5. **A5** production-срез: command-list target + print mode на реальном
   D2D row cache/glyph engine, PNG-сверка с экраном, mono/color, без
   UI-слоёв; mac slice симметричен.

## 7. Локально подтверждено / отложено до тестера

Подтверждено: цепочка PrintDlgEx→ticket→package target→PrintControl,
векторный PDF, диапазон, отмена обоими путями, блокирующий `Close`,
поведение copies/XPS, discoverability с видимым owner. Отложено:
физический принтер (нет на стенде) — hardware margins/origin, v3/v4
драйверы, A4/Letter/landscape, реальная очередь.

## 8. Запуск и артефакты

Сборка (из любого cwd; bat сам `cd` в свой каталог):

```
MSYS_NO_PATHCONV=1 cmd /c "E:\cpp\work\print_probe1\build_probe.bat"
```

CLI: `probe.exe --a0` | `--a1 [--nullprops]` |
`--a2 [--pages N] [--copies N] [--range F-L] [--cancel-after-ms M]
[--cancel-after-page N] [--cancel-direct] [--xps] [--nullprops]`.
Defaults: A1 pages=3, A2 pages=100, copies=1, без отмены. Диалог печати и
Save As кликает автор (интерактивно); probe показывает пустое родительское
окно. Артефакты в `out/`: `probe.log`, `a0*.png`, `a1.pdf`,
`a1_nullprops.pdf`, `a1_regression.pdf`, `a1_ticket.xml`, `a2_100.pdf`,
`a2_range.pdf`, `a2_copies.pdf`, `a2_cancel.pdf` (0 байт),
`a2_cancel_direct.pdf` (0), `job.xps`/`job_stream.pdf` (валидный PDF из
XPS-прогона), `a2_ticket.xml`.

## 9. Индекс

- Планы: `plan_print_probes_2026-12-01.md` (v3),
  `plan_print_probe_a_2026-12-01.md`, `plan_print_probe_a2_2026-12-01.md`,
  `plan_print_probe_b_2026-12-01.md` (Probe B — следующий этап).
- Отчёт: `print_probe_a_2026-12-01.md` (A0–A3, финализирован).
- Аудиты: `audit_plan_print_probes_2026-12-01.md` (+дополнение),
  `audit_plan_print_probes_2026-12-01_2.md`.
- Заметки: `win_print.md`, `printing-macos-tty.md`.
- Предыдущий handoff: `handoff_print_2026-12-01.md` (статус A0; заменён
  этим документом в части Probe A).
- Факты: `memo/facts-windows.md` — блок «Print probe A0 — D2D pitfalls»
  (пункты 1–14, включая A1/A2).
- Артефакты пробы: `E:\cpp\work\print_probe1\out\` (вне git).
