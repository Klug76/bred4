# Handoff: Win7 GDI-печать по результатам print_probe3 (2026-12-04)

**Статус**: проба закрыта, интеграция в bred4 не начата. Решение автора:
Win7 — отдельный GDI-бэкенд на printer HDC; Win10+ оставить на текущем
D2D/`ID2D1PrintControl` + WinRT print UI. XPS OM не нужен. Emoji на Win7 —
BMP-заглушки `□`; встроенный emoji-шрифт — backlog.

Проба и её отчётность лежат вне git: `E:\cpp\work\print_probe3`.
План и чек-лист — `PLAN_print_win7_gdi.md`; исходники — `src/`;
прогоны — `win7_report/`. Этот файл — вход в следующий слайс.

## 0. Что доказано

- GDI на printer HDC печатает цветной моноширинный текст с точной сеткой:
  `ExtTextOutW` + `lpDx`, шаг ячейки `cell_w` в пикселях принтера. Дрейфа нет
  ни на 600 dpi, ни на 143 колонках landscape, ни между машинами.
- Метрики printer DC и memory DC совпали: `cell 46x97`, `ascent 76` при
  10 pt/600 dpi. Раскладка на фиксированной сетке; natural advance GDI
  различается по OS/шрифтам (Win7: 1992/2126/1947, Win11: 2285/2267/1724
  для foo4 L06/L12/L18) — на него опираться нельзя.
- Виртуальные принтеры прошли: Microsoft Print to PDF (Win11) и
  Microsoft XPS Document Writer (две Win7). Letter и A4, portrait и
  landscape, color и mono, range. 23 страницы: PDF ≈282 КБ, XPS 302/329 КБ.
- Цвета и рамка верные; ч/б палитра читается; CJK и псевдографика на Win7
  работают (PMingLiU, Gulim, MS UI Gothic, Consolas).
- Release со static CRT запускается на чистой Win7; импорты только
  KERNEL32/USER32/GDI32/COMDLG32/ole32. Debug для Win7 не годится
  (`ucrtbased.dll`, `VCRUNTIME140D.dll`).

## 1. Находки, которые нельзя потерять

1. **`SetDCBrushColor` + `FillRect(DC_BRUSH)` запрещён на printer DC.**
   Microsoft Print to PDF разрешает цвет кисти поздно: на странице сетки
   рамка и все фоны вышли красными — цвет последней риски. Лечение:
   `CreateSolidBrush`/`DeleteObject` с кэшем по `Rgb`. Это уже исправлено в
   пробе; в production-код переносить только вариант с настоящей кистью.
2. **Non-BMP emoji нельзя отдавать в GDI на Win7.** Raw surrogate pairs
   создают `Glyphs` с non-BMP, и штатный XPS Viewer 7 не открывает страницу
   целиком: «This page cannot be displayed» (страница 2 с одним Consolas
   открывается). Диагностика: варианты `probe2_noemoji.xps` и
   `probe2_consolas.xps` открываются и рендерятся; оригинал — нет.
   Fallback `emoji-boxes`: каждый non-BMP codepoint → BMP `□` U+25A1
   (2 ячейки), ZWJ/VS/combining выбрасываются. После этого `probe3.xps`
   открывается, non-BMP ранов 0. BMP-символы `✅❌⚠☢` остаются настоящими.
3. **Emoji-шрифт — это спул.** Одна страница с raw emoji в PDF на Win11 —
   4,18 МБ: драйвер встраивает весь Segoe UI Emoji (7,8 МБ, 62 213 глифов,
   COLR/CPAL). На Win7 Segoe UI Emoji нет: GDI подставляет Microsoft Sans
   Serif, в котором нет ни одного emoji codepoint → тофу/`.notdef`.
   XPS вкладывает шрифты целиком; если поставить большой emoji-шрифт на
   Win7, спул тоже вырастет на несколько МБ. Поэтому для Win7 — заглушки,
   не шрифт.
4. **Natural-метрики экрана и принтера расходятся.** На Win7 превью под
   `MM_ANISOTROPIC` дало natural 50 px при forced 46 (на Win11 — 44).
   На экране возможен лёгкий зазор/перекрытие глифов; на бумаге ровно 46.
   Раскладка и переносы должны идти от printer-метрик/фиксированной сетки,
   внешний вид глифов в превью — best effort.
5. **Рамка = граница printable area.** PDF/XPS-writer отдают `off=0`,
   `phys=area`, поэтому рамка лежит на краю листа. На реальном принтере
   нужны `PHYSICALOFFSETX/Y` и `HORZRES/VERTRES`; это ещё не проверено.
6. **Отмена/жизненный цикл.** В пробе `AbortDoc` в рабочем потоке и флаг
   `g_cancel`; `EndPage` при отмене даёт `PRINT_RESULT_CANCELED`. Для
   production нужно **дождаться** рабочего потока перед освобождением
   документа/лога/DC (в пробе этого ожидания нет — известное упрощение).

## 2. Свидетельства и артефакты

| Прогон | Что | Результат |
|---|---|---|
| Win11, PDF | 23 стр., Letter 600 dpi | 282 КБ, color/mono корректны, grid 110x68 |
| Win11, PDF | landscape + range 1–3 | 6600x5100, grid 143x52, 3/3 |
| Win11, PDF | raw emoji, 1 стр. | 4,18 МБ; GDI не шейпит, флаги/семья разваливаются |
| Win7 #1, XPS | 23 стр., Letter | 302 КБ; стр. 2: 34×`#969696`, рамка, риски `#FF0000` |
| Win7 #1, XPS | raw, landscape/mono, 1–2 | стр. 1 не открывается XPS Viewer; стр. 2 ок |
| Win7 #1, XPS | boxes, range 1–2 | `probe3.xps` 216 КБ, non-BMP 0, стр. 1 открывается |
| Win7 #2, XPS | 23 стр., A4 | 329 КБ, grid 107x72, стр. 1 открывается, boxes |

Ключевые файлы:

- `E:\cpp\work\print_probe3\PLAN_print_win7_gdi.md` — план/чек-лист и
  локальные результаты.
- `src\canvas_gdi.c` — GDI Canvas: шрифты, `lpDx`, настоящие кисти, лог
  кластеров, `emoji_boxes`.
- `src\print_job.c` — `PrintDlgExW`, рабочий поток, `StartDoc`/`EndPage`,
  отмена, прогресс.
- `src\page_geom.c` — `GetDeviceCaps` и фолбэк геометрии.
- `src\painter.c` — тестовые страницы (только проба, не для production).
- `src\preview.c` — превью на `MM_ANISOTROPIC` с форсированной сеткой.
- `win7_report\3\probe3.xps`, `win7_report\4\rrrr.xps` — boxes;
  `win7_report\diag\probe2_noemoji.xps` / `probe2_consolas.xps` — диагностика.

## 3. Как устроена печать в bred4 сейчас

- Core: `src/core/brd_print.{h,c}` — `BrdPrintLayout` (снимок документа,
  wrap, `rows_per_page`, `BrdPrintGeom`), `brd_print_page_count`,
  `brd_print_resolve_range`, `brd_print_row_at`, `brd_print_layout_line_bytes`.
- D2D painter: `src/platform/win32/d2d_com/win_d2d_print.h/.cpp` —
  `BrdPrintMachine`, `BrdPrintPage` в DIP (96 dpi), command lists; общий
  глифовый рендер `brd_glyphs`/`brd_dw_draw_grid_text`.
- Frontend: `src/platform/win32/win_print.cpp` — WinRT print UI
  (`PrintManager`), системный flyout, preview, `ID2D1PrintControl`;
  `win_print.h` — C ABI. На Win7 `win_print_available()` возвращает false
  (нет combase), поэтому пункт Print серый.
- Точки подключения:
  - `win_main_menu.c:379` (`file_menu_update_state`) — гейт `IDM_FILE_PRINT`;
  - `win_main.c:345` (`print_flow`) — `win_print_show`;
  - `win_main.c:425` (`cli_print_direct`) — `win_print_direct`;
  - `print_on_doc_replace` — `win_print_session_abort`;
  - гейт `win_print_available` (`win_print.cpp:1399`).

Win10+ путь не трогать. GDI-слайс должен быть отдельным бэкендом и
включаться только когда WinRT недоступен (Win7).

## 4. Целевая архитектура Win7 GDI

```
win_main / menu / CLI
        │  dispatch: win_print_available() ? WinRT : GDI
        ▼
win_print_gdi.{h,c}        PrintDlgEx → printer HDC, геометрия, рабочий поток,
        │                  StartDoc/StartPage/EndPage/EndDoc, прогресс, cancel
        ├── win_gdi_page.{h,c}   BrdPrintLayout + spans + style → Canvas
        └── win_gdi_canvas.{h,c} ExtTextOutW + lpDx, real brush, font cache
                                   (в прбе: canvas_gdi.c + painter.c)
```

Рекомендуемые новые модули (имена условные, стиль проекта — C ABI):

- `win_gdi_canvas.{h,c}` — перенос `canvas_gdi.c`: `set_font` (8 стилей),
  `begin_page`/`end_page`, `fill_rect` (только `CreateSolidBrush`),
  `draw_run` (`lpDx`), fallback non-BMP, кэш кисти, фолбэк физической
  геометрии.
- `win_gdi_page.{h,c}` — production-адаптер: `BrdPrintLayout`/`BrdPrintPage`
  → вызовы Canvas. Не переносить `painter.c` (там тестовые страницы).
  Нужны строки через `brd_print_row_at`/`line_bytes`, табы/кластеры,
  спаны `brd_print_spans`, цвета `BrdPrintColors`, footer/page numbers,
  B&W. Если удастся — вынести общий row→runs маппинг из
  `win_d2d_print.cpp` и использовать его в обоих painter'ах; дублировать
  только GDI-примитивы.
- `win_print_gdi.{h,c}` — классический frontend: `PrintDlgExW`
  (`PD_RETURNDC | PD_USEDEVMODECOPIESANDCOLLATE`), `DEVMODE.dmColor`,
  геометрия из HDC, рабочий поток с HDC, отмена флагом + `AbortDoc`,
  прогресс/итог сообщениями. Дождаться потока при teardown.
- `win_print.h` — добавить `bool win_print_gdi_available(void)`,
  `win_print_gdi_show(...)`, `win_print_gdi_direct(...)`,
  `win_print_gdi_abort(void)`; `win_print_any_available()` = WinRT || GDI.
- `win_main_menu.c` — гейт по `win_print_any_available()`.
- `win_main.c` — `print_flow`: WinRT если доступен, иначе GDI;
  `cli_print_direct`: тот же выбор; `print_on_doc_replace` — abort обоих.
- Превью Win7: отдельное окно с тем же GDI painter на экранном DC и
  `MM_ANISOTROPIC` (прототип — `src/preview.c`), либо первый слайс без
  превью, только `PrintDlgEx`. Рекомендация: перенести превью, иначе
  Win7 выпадает из UX Win10+.
- Page setup: на первом слайсе не нужен; бумага/orientation — из
  `PrintDlgEx`/`DocumentProperties`. `PageSetupDlg` — следующий этап.

## 5. Геометрия, шрифт, рисование

- Геометрия: `GetDeviceCaps(LOGPIXELSX/Y, PHYSICALWIDTH/HEIGHT,
  PHYSICALOFFSETX/Y, HORZRES/VERTRES)`. `phys <= 0` → фолбэк
  `area + 2*off`; отрицательный offset → 0. Printable origin = (0,0)
  printer DC. `columns = area_w / cell_w`, `rows_per_page` — с резервом
  footer-полосы (как в D2D-пути: `line_h + 8 DIP` перед `img_b`).
  Единицы GDI — пиксели принтера; не смешивать с DIP из `BrdPrintPage`.
- Шрифт: `lfHeight = -((pt_x10*dpi_y + 360)/720)`, `OUT_TT_ONLY_PRECIS`,
  `FIXED_PITCH|FF_MODERN`, `PROOF_QUALITY`; логировать фактическое имя
  (`GetTextFaceW`). Метрики ячейки — с printer DC, `lpDx` — произведение
  `cell_w` на span (1/2/0). Natural advance не использовать.
- После `StartPage` переустанавливать `SetBkMode(TRANSPARENT)`,
  `SetTextAlign(TA_LEFT|TA_TOP|TA_NOUPDATECP)`, шрифт — драйверы разные.
- `fill_rect` — только `CreateSolidBrush`/`DeleteObject`; `DC_BRUSH`
  повторять нельзя.
- Emoji: в GDI-бэкенде **всегда** sanitize non-BMP → `□` U+25A1 (2 клетки),
  ZWJ/VS/combining — пропускать. Санитайз только на этапе рисования:
  ширина кластера в раскладке остаётся 2 клетки, иначе поедут колонки.
- CJK: font linking на Win7 работает; ячейка 2 клетки; псевдографика
  непрерывна; проверять на целевом принтере. BMP-символы `✅❌⚠☢`
  остаются текстом.
- B&W: `DEVMODE.dmColor` (если поле есть), иначе
  `NUMCOLORS/BITSPIXEL`; пользовательский `style.monochrome` сильнее.
  Копии — на драйвер (`PD_USEDEVMODECOPIESANDCOLLATE`), приложение печатает
  один раз; копии/дуплекс ещё не проверены.

## 6. Тесты и приёмка

- Unit/win32 без окон: палитра, sanitize non-BMP (2 клетки, ZWJ/VS),
  геометрия (0/offset/landscape/A4/Letter), row→runs, canvas на memory DC
  с 600 dpi DIB (рамка, сетка, цвета; регрессия «не DC_BRUSH»).
- `test_print_win32` сейчас про D2D/WinRT; новый GDI-тест не должен
  требовать реального принтера. Печать в XPS/PDF и реальные принтеры —
  ручная приёмка.
- Гейты: `build.bat Debug`, `test.bat fast`, `gate.bat`; ReleaseStatic —
  по указанию автора. Win7 VM: XPS Viewer открывает стр. 1 после boxes,
  стр. 2, A4/Letter, landscape, mono/color, range; реальные лазерный и
  струйный — рамка внутри листа, поля, цвет/ч-б; cancel и copies; 32-bit.

## 7. Открытые вопросы

1. Превью Win7: отдельное окно или только `PrintDlgEx` в первом слайсе.
2. Копии/дуплекс на реальных драйверах; `--out` для GDI-direct
   (`DOCINFO.lpszOutput` ведёт себя по-разному).
3. 32-битная Win7: нужна отдельная Win32-сборка; x64-проба этого не
   проверяет.
4. Реальные принтеры: `PHYSICALOFFSET`, рамка/поля, цвет, разрешение,
   спул; XPS/PDF-writer этого не заменяет.
5. Emoji: встроенный шрифт + shaping/raster остаются backlog; на Win7
   приняты `□`. Для Win8+ D2D-путь можно развивать отдельно.
6. Стоит ли выносить row→runs в общий модуль (D2D/GDI), а не дублировать
   в `win_gdi_page.c`.

## 8. Порядок следующего слайса

1. `win_gdi_canvas` + тесты (memory DC): шрифт, `lpDx`, кисти, санитайз.
2. `win_gdi_page` от `BrdPrintLayout`/`BrdPrintPage`; сверить с D2D на
   одном документе: колонки, строки, page count, цвета, footer.
3. `win_print_gdi` (PrintDlgEx + worker + cancel) и диспетчеризация
   menu/CLI; Win10+ не менять.
4. Превью Win7 (перенос прототипа) + B&W/page numbers; бумага/orientation
   из `PrintDlgEx`.
5. Логи: геометрия, фактический шрифт, `emoji_boxes`, страницы, отмена,
   итог; не логировать под собственным локом.
6. Гейты Debug/fast/gate; ReleaseStatic; Win7 VM (XPS Viewer) и реальные
   принтеры; затем 32-bit.

## 9. Ловушки

- Не использовать `SetDCBrushColor` + `DC_BRUSH` — это уже стоило красной
  страницы.
- Не отправлять non-BMP в GDI/XPS на Win7 — страница перестаёт
  открываться; только BMP-заглушки.
- Не строить раскладку на natural advance — он различается между OS и
  машинами; только `lpDx` + измеренная `cell_w`.
- Не брать метрики ячейки из превью-DC для бумаги; мерить на printer DC,
  в превью форсировать printer-метрики.
- Не освобождать HDC/документ/лог, пока рабочий поток печати не завершён.
- Не включать Print на Win7 по одному `win_print_available()`; нужен
  диспетчер WinRT/GDI.
- Не тянуть `comdlg32`/`gdi32` через WinRT-гейт: GDI-бэкенд должен
  загружаться и на Win7 без combase.
