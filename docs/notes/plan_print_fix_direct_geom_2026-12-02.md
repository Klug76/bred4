# План шага 6: геометрия direct из принтера; таймаут relayout (A9+A10)

Дата: 2026-12-02. Основание: аудит
`audit_print_win32_2026-12-02.md`, находки **A9** (direct всегда A4) и
**A10** (таймаут relayout отдаёт старую геометрию с S_OK). Шаги 1–5
закрыты.

## 1. A9 — direct-путь и бумага принтера

`win_print_direct` строит layout через `build_and_publish(ctx,
dims_a4())` (`win_print.cpp:1383`), а ticket — из дефолтного DEVMODE
принтера (`brd_print_default_ticket`). Для принтера с Letter/иной
бумагой страницы AddPage и тикет расходятся; драйвер может
отмасштабировать, обрезать или отказать.

Решение: перед созданием layout спросить у принтера его дефолтную
геометрию тем же способом, что и flyout (`GetPageDescription`):

1. `OpenPrinterW` + `DocumentPropertiesW(DM_OUT_BUFFER)` → `DEVMODEW`
   (дефолт драйвера; тот же, из которого `brd_print_default_ticket`
   строит тикет).
2. `CreateDCW(L"WINSPOOL", printer, NULL, dm)` → HDC без диалога.
3. `GetDeviceCaps`: `LOGPIXELSX/Y`, `PHYSICALWIDTH/HEIGHT`,
   `PHYSICALOFFSETX/Y`, `HORZRES/VERTRES` → page rect и imageable rect в
   DIP (96/inch): `x_dip = px * 96 / dpi_x`, imageable = offset + размер.
4. Проверка вырожденного rect (<1 DIP) — полный лист, как в
   `dims_from_desc`.
5. Любой отказ (OpenPrinter/DocumentProperties/CreateDC/нулевые caps) →
   лог WARN и A4-фолбэк, как сейчас.

Почему HDC, а не только `dmPaperSize`: DEVMODE даёт размер листа, но не
поля/печатаемую область; `PHYSICALOFFSETX/Y + HORZRES/VERTRES` — тот же
источник, что у системного flyout (probe A1 использовал HDC
`PrintDlgEx`). `CreateDCW` с готовым DEVMODE не показывает UI.

Порядок в `win_print_direct`: после `build_and_publish`? Нет — dims
нужны **до** layout: сначала `printer_dims`, затем `build_and_publish`.
Тикет строится позже из того же дефолтного DEVMODE, поэтому лист и
тикет согласованы.

## 2. A10 — таймаут relayout

`ensure_layout` (`win_print.cpp:412-463`) после 1500 мс ожидания
возвращает `ctx->current` (возможно, другую геометрию), а `Paginate`
отвечает S_OK. Комментарий функции и план §2.3 обещают ошибку
Paginate.

Решение: при таймауте `ensure_layout` возвращает NULL (с логом);
`Paginate` уже отвечает `E_FAIL` на NULL. Устаревшая геометрия больше
не печатается молча. Комментарий функции привести к поведению.

## 3. Правки

- `src/platform/win32/win_print.cpp`:
  - `#include <winspool.h>`;
  - статический `printer_dims(const WCHAR *, PageDims *)`;
  - в `win_print_direct` — `PageDims dims = dims_a4(); if
    (!printer_dims(printer, &dims)) log WARN;` и
    `build_and_publish(ctx, dims)`;
  - `ensure_layout`: `return NULL` на таймауте (и до чтения `current`),
    обновить комментарий.
- Тесты: frontend/direct без принтера не тестируется автоматически
  (A15); ручная приёмка — PDF/физический принтер с бумагой по умолчанию,
  смена бумаги при занятом UI → Paginate fail/retry.
- Документация: PLAN M8.5 (шаг 6), аудит (A9/A10), фактические примечания.

## 4. Проверки

Полная Debug-сборка, `test_print_win32` 16/16, `test.bat fast` 58/58.
Приёмка: `--out` на MS Print to PDF — размер страниц равен бумаге
принтера по умолчанию (на стенде probe A это Letter; в приёмке
зафиксировать); физический принтер — поля/ориентация.

## 5. Риски

- **Letter vs A4**: direct теперь следует дефолту принтера, а flyout
  стартует с A4. На стенде MS Print to PDF дефолт может быть Letter —
  PDF из CLI станет Letter (раньше A4). Это осознанный выбор
  (согласованность layout/тикет); если нужен фиксированный A4, это
  отдельное требование/флаг.
- **CreateDC на некоторых драйверах** может быть медленным или
  недоступным в сессии → A4-фолбэк с WARN.
- **HORZRES/PHYSICAL\*** у части драйверов нулевые/несовместимые →
  A4-фолбэк.
- **A10 меняет поведение Paginate** при занятом UI: вместо тихой старой
  геометрии — E_FAIL; система может повторить или показать ошибку
  печати. Соответствует плану.

## 7. Статус — СДЕЛАНО 2026-12-02

`printer_dims` (DEVMODE + WINSPOOL DC + caps, clamp, A4-фолбэк) подключён
в direct-путь до `build_and_publish`; таймаут `ensure_layout` → NULL.
Debug, `test_print_win32` 16/16, fast 58/58. Ручная приёмка `--out`/
физический принтер (размер и поля по дефолту принтера, возможный Letter
у MS Print to PDF) — за автором.
