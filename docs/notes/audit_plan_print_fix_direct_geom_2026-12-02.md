# Аудит плана шага 6 (геометрия direct + таймаут relayout) — 2026-12-02

Проверка `plan_print_fix_direct_geom_2026-12-02.md` против кода до
реализации.

## 1. Подтверждено

- **`win_print_direct` строит layout до тикета** (`win_print.cpp:1383` –
  `build_and_publish(ctx, dims_a4())`); `brd_print_default_ticket` читает
  дефолтный DEVMODE (`win_d2d_print.cpp:612-687`). Геометрия и тикет
  сейчас из разных источников — A9 подтверждён.
- **Flyout-путь берёт imageable из `GetPageDescription`** (`Paginate`,
  `win_print.cpp:620-635`); HDC-путь direct даёт тот же смысл
  (page rect + imageable rect), что и probe A1 (`PrintDlgEx` HDC).
- **`CreateDCW(L"WINSPOOL", printer, NULL, dm)`** — штатный способ
  получить DC принтера по DEVMODE без диалога; `PHYSICALWIDTH/HEIGHT`,
  `PHYSICALOFFSETX/Y`, `HORZRES/VERTRES`, `LOGPIXELSX/Y` — Win2000+;
  заголовки `wingdi.h` (через `windows.h`) и `winspool.h`.
- **`ensure_layout` на таймауте возвращает `current`**
  (`win_print.cpp:448-456`); `Paginate` проверяет `!entry` → E_FAIL
  (`636-638`). Возврат NULL на таймауте даёт обещанный план-§2.3
  E_FAIL без дополнительных правок Paginate.
- **A4-фолбэк уже есть**: `dims_a4()`; `dims_from_desc` показывает
  принятое правило вырожденного rect (полный лист).

## 2. Правки плана (внесены до реализации)

1. **`printer_dims` при отказе не трогает `*out`** — вызывающий
   стартует с `dims_a4()` и получает A4-фолбэк.
2. **Порядок ресурсов**: `DeleteDC` → `free(dm)` → `ClosePrinter`;
   `DocumentPropertiesW(DM_OUT_BUFFER) >= 0`.
3. **Кламп imageable к листу**: `img_r = min(page_w, off + HORZRES*s)`,
   `img_b = min(page_h, off + VERTRES*s)` (драйверы иногда дают
   смещения/размеры за границей).
4. **Вырожденный/нулевой imageable** (<1 DIP) → полный лист (как
   `dims_from_desc`).
5. **Нулевые PHYSICALWIDTH/HEIGHT или LOGPIXELS** → отказ (A4), не
   пытаться угадать из `HORZRES`.
6. **`<winspool.h>` добавить явно** в `win_print.cpp` (TU платформенный,
   WinRT-дефайны не мешают).
7. **WARN-лог** при A4-фолбэке: причина (OpenPrinter/DocumentProperties/
   DC/caps) — одной строкой.
8. **A10**: таймаут → `return NULL` до `std::atomic_load(&current)`;
   тест frontend недоступен (A15), поведение — в ручную приёмку.
9. **Тикет и геометрия**: оба читают дефолтный DEVMODE; два отдельных
   чтения не страшны (значения не меняются между вызовами на практике).
   Если принтер поменяет дефолт между ними — редкий race вне scope.

## 3. Вердикт

План согласован; реализация — helper + порядок в direct + NULL на
таймауте. Проверки: полная Debug-сборка, тесты, ручной `--out`/принтер.

## 4. Реализовано (02.12)

Правки §2 внесены; Debug, `test_print_win32` 16/16, `test.bat fast`
58/58. Ручная проверка размеров/полей на принтере и Letter-дефолте
MS Print to PDF — в приёмку.
