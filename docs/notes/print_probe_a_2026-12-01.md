# Отчёт Probe A: D2D-печать на Microsoft Print to PDF

Дата: 2026-12-01. Стадии A0–A3, все GO. Стенд: Windows 11 23H2 (22631), VS 18 Community, Microsoft Print to PDF
(порты `PORTPROMPT:`/`FILE:`), Adobe PDF — принтер по умолчанию. Проба —
`E:\cpp\work\print_probe1` (вне git). Планы:
`plan_print_probe_a_2026-12-01.md`, `plan_print_probe_a2_2026-12-01.md`.

## Матрица проверок

| Проверка | Результат | Вывод |
|---|---|---|
| A0: D3D11+D2D1.1 → command list → PNG | GO: replay @96 2.02/0.25 мс, 2x 0.39 мс, PNG 18–67 мс, два replay байт-в-байт (3 566 648 байт) | базовый D2D-пайплайн пригоден |
| A1: `PrintDlgExW` → `DEVMODEW` → ticket → package target → `CreatePrintControl` → PDF | GO: 3 стр., 612×792 pt (Letter), portrait, текст векторный, footer `N / 3` | базовая цепочка печати работает |
| A1: props 300 dpi vs `nullptr` (150 dpi) | PDF по 165 595 байт; текстовый слой идентичен; рендеры 3 страниц пиксельно идентичны | rasterDpi влияет только на растр, у чистого вектора разницы нет |
| A2: 100 страниц | GO: p50 `AddPage` 3.11 мс, p95 4.06 мс, max 12.99 мс; total 334.76 мс; **`Close` 12 172 мс**; PDF 100 стр., 328 658 байт | p95 ≤ 250 мс; `Close` > 5 с — блокирующий, должен идти вне UI-потока |
| A2: отмена между страницами (b), после №10 | GO: `Cancel()` S_OK 0.50 мс; `Close` 8.70 мс → `0x8007003F`; латентность 9.29 мс; частичный PDF 0 байт | гарантированный production-путь; отмена быстрая |
| A2: отмена watchdog-потоком (a), M=100 мс, direct | GO: `Cancel()` S_OK из MTA-потока (без `RPC_E_WRONG_THREAD`); `AddPage` №21 → `0x8007003F`; `Close` → `0x8899002B`; латентность 4.71 мс; PDF 0 байт | на in-proc target прямой вызов работает; путь (b) остаётся основным |
| A2: `--range 2-3` | GO: диалог вернул `PD_PAGENUMS`, range 2–3; напечатано 2 стр., footer `2 / 3`, `3 / 3` | диапазон работает, M — весь документ |
| A2: `--copies 2 --range 2-3` | диалог вернул `copies=1`, `dmCopies=1`; PDF 2 стр. без дублей | Win11-диалог/PDF-принтер игнорируют входной `nCopies`; копии — через ticket/WinRT-опции |
| A2: `--xps` (jobOutputStream) | в поток записан **PDF** (`%PDF`, 165 595 байт, 3 стр.), не XPS | с Microsoft Print to PDF поток отдаёт выход драйвера; XPS-принтера на стенде нет |
| A2: `--xps --cancel-after-page 1` | `Close` → `0x8007003F`; сохранение потока → `0x8000FFFF`; частичного артефакта нет | после отмены поток недоступен для чтения |
| A3: импорт-аудит `probe.exe` (`dumpbin /imports`) | Win8+/Win10+-only статических импортов **нет**; `documenttarget.dll`/`XpsDocumentTargetPrint.dll` в таблице отсутствуют; dxgi.dll нет | bred4 загружается на Win7 при любом состоянии печати (см. «A3 — импорт-аудит») |

## Тайминги

| Сценарий | `AddPage` p50 / p95 / max | `Close` | Прочее |
|---|---|---|---|
| 3 страницы (A1, props) | 3.2–3.5 / 3.2–3.5 / 13.5 мс | 653–671 мс | package target 9.6–27.2 с (внутри Save As) |
| 3 страницы (`--nullprops`) | — | 655 мс | `CreatePrintControl` 48 мс (vs 156 мс props) |
| 100 страниц | 3.11 / 4.06 / 12.99 мс | 12 172 мс | `AddPage` total 334.76 мс |
| отмена b (10 стр.) | 2.97 / 3.23 / 12.73 мс | 8.7 мс (ошибка) | латентность отмены 9.29 мс |
| отмена a (watchdog) | 3.44 / 5.47 / 14.08 мс | 0 мс (ошибка) | латентность 4.71 мс |

## Грабли, подтверждённые на стенде

- Win11 23H2 перенаправляет `PrintDlgEx` в новый системный диалог
  (`Printing from Win32 application. - Print`, `ApplicationFrameWindow` в
  explorer.exe); контракт hDevMode/hDevNames/hDC сохраняется.
- `PrintDlgExW` возвращает Unicode `DEVMODEW` (dmSize=220, driverExtra=5200);
  без `UNICODE` `DEVMODE` — `DEVMODEA` (156 байт), тикет падает
  `E_INVALIDARG`. Нужен явный `DEVMODEW` (и `/DUNICODE`).
- CLSID фабрики — `348ef17d-6c81-4982-92b4-ee188a43867a` (IID интерфейса —
  `d2959bf7-…`), in-proc `XpsDocumentTargetPrint.dll`; в SDK-lib CLSID не
  определён.
- Скрытый owner делает окно печати недоступным в Alt+Tab/taskbar; видимое
  пустое родительское окно решает discoverability.
- Paper size в новом диалоге спрятан в «More settings»; для пробы бумага
  осталась системной Letter. A4-default — задача production-кода.
- Галка «Print to file» переключает порт `PORTPROMPT:` ↔ `FILE:`; оба
  варианта дают PDF через Save As.

## A3 — импорт-аудит

`dumpbin /imports probe.exe` (проба собрана с `_WIN32_WINNT=0x0A00`,
линк: d2d1 dwrite d3d11 dxgi windowscodecs ole32 uuid prntvpt comdlg32
user32 gdi32):

| DLL | Импорт | Доступно с |
|---|---|---|
| d2d1.dll | ordinal 1 = `D2D1CreateFactory` | Vista; D2D1.1-интерфейсы — через QI (Win7 SP1 + Platform Update KB2670838) |
| DWrite.dll | `DWriteCreateFactory` | Win7; фабрики 2–4 — через QI |
| d3d11.dll | `D3D11CreateDevice` | Win7 |
| ole32.dll | `CoInitializeEx`, `CoUninitialize`, `CoCreateInstance`, `CreateStreamOnHGlobal` | 2000 |
| prntvpt.dll | ord 2 `PTOpenProvider`, ord 4 `PTCloseProvider`, ord 9 `PTConvertDevModeToPrintTicket` | Vista in-box |
| COMDLG32.dll | `PrintDlgExW` | 2000 |
| USER32.dll | оконный API (`CreateWindowExW`, `RegisterClassW`, …) | 2000 |
| GDI32.dll | `DeleteDC`, `GetDeviceCaps` | 2000 |
| UCRT / VC | api-ms-win-crt-*, MSVCP140, VCRUNTIME140, VCRUNTIME140_1 | Win10 in-box; Win7/8.1 — VC redist (у bred4 уже так) |

- Win8+-only и Win10+-only статических импортов нет; `dxgi.dll` в таблице
  нет (`IDXGIDevice` — QI от d3d11-девайса), ординал 1 d2d1.dll
  подтверждён по `dumpbin /exports` — `D2D1CreateFactory`.
- `documenttarget.dll`/`XpsDocumentTargetPrint.dll` в импортах нет:
  `CreateDocumentPackageTargetForPrintJob` — метод
  `IPrintDocumentPackageTargetFactory`, фабрика создаётся
  `CoCreateInstance` по GUID-литералу `348ef17d-…`; DLL грузится in-proc
  в момент активации.
- Всё, что появилось после Win7, доходит через runtime-пробы: QI
  (`ID2D1Factory1`/`IDWriteFactory2+`/command list) и `CoCreateInstance`
  (package target). На RTM Win7 без Platform Update QI `ID2D1Factory1`
  падает → откат на HwndRT (уже реализовано в M8); на Win7 без
  `XpsDocumentTargetPrint.dll` `CoCreateInstance` даёт
  `REGDB_E_CLASSNOTREG` → печать гейтится на этапе инициализации,
  загрузка exe не страдает.

**Win7-safe путь для bred4**: печатный TU — per-TU Win10-дефайны
(`_WIN32_WINNT=0x0A00`, `NTDDI_VERSION=NTDDI_WIN10_RS2`) по образцу
`win_d2d_wrap.cpp`; статические импорты оставляем как у пробы (все
Win7-safe), Win8+/Win10+-функциональность — только QI/`CoCreateInstance`.
`prntvpt` линкуем статически (Vista+, LoadLibrary не нужен). На Win7 без
Platform Update печать недоступна — аварийный fallback GDI/EMF или серый
пункт меню (решение в плане v3 §8). Go A3: список Win8+-импортов пуст и
объяснён, ломающих загрузку статических импортов нет.



Подтверждено: цепочка PrintDlgEx→ticket→package target→PrintControl,
векторный PDF, диапазон, отмена обоими путями, блокирующий `Close`,
поведение copies/XPS. Отложено: физический принтер (нет на стенде) —
hardware margins/origin, поведение v3/v4-драйверов, A4/Letter/landscape,
печать в реальную очередь.

## Выводы для production

- `Close` для больших job (12 с на 100 стр.) нельзя держать на UI-потоке:
  печать — в рабочий поток с прогрессом и отменой между `AddPage`.
- Отмена между страницами — основной путь (≤ 10 мс на стенде); watchdog
  `Cancel()` из MTA на in-proc target работает, но для WinRT B нужен
  marshal/контракт потоков.
- Копии не управляются через Win11 `PrintDlgEx`/PDF-принтер — задавать
  в print ticket (`PrintTaskOptions`/`PageRangeOptions`) или DEVMODE.
- `jobOutputStream` с PDF-принтером пишет PDF, не XPS; для XPS нужен
  XPS-принтер или отдельный API — в v1 XPS не продукт.
- A4-default задавать до показа системного UI (DEVMODE/ticket); иначе
  пользователь увидит системную Letter.
- Печатный TU — per-TU Win10-дефайны; статические импорты пробы все
  Win7-safe (prntvpt Vista+, остальное 2000+/Vista+/Win7+); package target
  и новые интерфейсы — только `CoCreateInstance` по GUID/QI, на Win7 —
  runtime-гейт печати без риска для загрузки (см. «A3 — импорт-аудит»).

## Дальше

Отчёт финализирован (A0–A3). Следующие шаги: выбор frontend (A/B) по
плану v3 §8; Probe B (B0a/B0b/B1/B2/B3) после отчёта A; A5 production-срез
(command-list target + print mode на реальном D2D row/glyph engine).
