# Отчёт Probe A: D2D-печать на Microsoft Print to PDF

Дата: 2026-12-01. Стадии A0–A2; A3 (импорт-аудит) ещё не выполнена.
Стенд: Windows 11 23H2 (22631), VS 18 Community, Microsoft Print to PDF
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

## Локально подтверждено / отложено до тестера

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

## Дальше

A3: `dumpbin //imports probe.exe`, список Win8+-импортов и Win7-safe путь
для bred4; затем финализация отчёта и выбор frontend (A/B) по плану v3 §8.
