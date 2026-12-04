# Handoff: печать на Windows 7 — итоговый план (GDI-бэкенд)

Дата: 2026-12-04. Статус: решения автора получены по всем вопросам, аудит
принят полностью. Реализация: S0–S4 сделаны 04.12 (`cdfdc9b`, `08c2c59`,
`13f88f7`, `14f0e86`, `7a3d553`, `3b73649`); 05.12 — S5, Win11-часть приёмки §8
(окно печати: тема, размер, `|<`/`>|`, fallback геометрии по умолчанию —
`PrintDlgExW(PD_RETURNDEFAULT)` отдаёт E_HANDLE); автоматические гейты зелёные,
ожидается прогон на mac-машине; остаются Win7 VM ×2, реальные принтеры и
`gate.bat release` (по указанию); ход работ —
`memo/log-windows.md`. Этот
файл — вход в слайс и единственный источник плана. Он заменяет `plan_print_win7_gdi_2026-12-04.md`
(ред. 2, до аудита — оставить как историю, по нему не реализовывать).

## 0. Как пользоваться

- **Читать перед стартом:** этот файл; находки пробы —
  `handoff_win7_gdi_print_2026-12-04.md`; аудит с доказательствами —
  `audit_plan_print_win7_gdi_2026-12-04.md`; правила — `AGENTS.md`,
  `memo/facts-windows.md` (блок «Печать GDI на printer DC»); threading-контракт
  Win10+-пути — `design_print_threading_2026-12-01.md`.
- **Исходники пробы** (вне git): `E:\cpp\work\print_probe3\src` —
  `canvas_gdi.c`, `page_geom.c`, `print_job.c`, `preview.c`.
- **Начинать с S0** (§6). Каждый срез — `build.bat Debug` + `test.bat fast`;
  конец среза — `gate.bat`; S0 (core) — ещё `test.bat full Asan`; Release и
  ReleaseStatic — только по указанию автора.
- **Запуск `bred4.exe`** для ручной проверки — только с разрешения автора
  (правило AGENTS.md), в том числе в Autonomous mode.
- **Независимый аудит не состоялся:** проходы суб-агентами упали по
  «модель занята», аудит делал автор плана первым лицом. Код S3 и S4
  (жизненный цикл, отмена) полезно показать второму смотрящему.
- **Что не проверено даже в пробе:** отмена внутри `EndPage` через
  `SetAbortProc`, copies на реальных драйверах, `--out` через `lpszOutput`,
  1000 страниц, `PD_RETURNDEFAULT` + свой `CreateDCW` на Win7. Всё вынесено
  в приёмку (§8).

## 1. Решения автора (04.12)

| # | Вопрос | Решение |
|---|---|---|
| D1 | Диспетчер | facade `win_print.c` за прежними именами `win_print_*` |
| D2 | Меню | снят — вытекает из D4: меню без изменений на всех ОС |
| D3 | Порядок Win7-флоу | превью → диалог (пробуем); «Print» системного диалога сразу печатает |
| D4 | Окно в первой поставке | да; поэтапный мини-диалог не нужен — не торопимся |
| D5 | Ч/б | только `style.monochrome`, без авто-детекта `dmColor` |
| D6 | Dev-override | `BRED4_PRINT_BACKEND=gdi\|winrt` |
| D7 | 32-bit Win7 | backlog: такие системы уже трудно найти |
| D8 | Аудит | все 29 находок приняты |
| D9 | «Print to file» | скрыть флажок (`PD_HIDEPRINTTOFILE`) |

## 2. Ответы на исходные вопросы

- **Шим или отдельные методы.** Отдельные методы: на чистой Win7 нет combase,
  `IPrintDocumentPackageTarget` и D2D 1.1 command lists без Platform Update
  (`brd_print_machine_create` → NULL) — эмулировать нечего. Снаружи вход один:
  публичные `win_print_*` сохраняют имена, маршрут выбирает диспетчер.
- **Дополнительные пункты меню на Win7.** Нет; на Win10+ прятать нечего. Вход
  тот же — `File → Print...` (Ctrl+P). Всё Win7-специфичное живёт в
  собственном окне печати.
- **Порядок «превью → диалог».** Одно подтверждающее нажатие, диалог знает
  реальное число страниц, диапазон выбирается после просмотра — как превью
  браузеров на Win7. Отклонённый порядок «диалог → превью» проще по коду, но
  там «Print» системного диалога ничего не печатает; к нему можно вернуться по
  итогам приёмки.

## 3. Что не работает на Win7 сейчас

- `win_print_available()` → false (нет combase): `IDM_FILE_PRINT` серый.
- CLI `--print` падает на `brd_print_machine_create` (начало
  `win_print_direct`), не по гейту: тост «Printing needs Direct2D/Direct3D
  support», exit 1.

## 4. Архитектура

### 4.1 Модули

```
win_main.c / win_main_menu.c        вызовы win_print_* — без изменений
        │                           (+ одна строка в цикле сообщений, §4.2)
        ▼
win_print.c                        диспетчер за прежними именами
        ├── win_print.cpp          WinRT, как сегодня (точки переименованы)
        └── win_print_gdi.c        сеанс GDI: COM, PrintDlgExW, задание, поток, direct
                ├── win_print_gdi_window.c   окно печати (диалог по шаблону)
                ├── win_gdi_page.c           BrdPrintLayout → вызовы canvas
                └── win_gdi_canvas.c         ExtTextOutW + lpDx, кисти, шрифт

core (общее для D2D, GDI и позже mac):
  brd_print_row.{h,c}   row → clusters + стили спанов
  brd_print.{h,c}       + brd_print_geom_fit
```

GDI-модули — C, собираются с базовыми дефайнами проекта (`_WIN32_WINNT=0x0601`),
без Win10-дефайнов, WinRT- и D2D-заголовков (кроме типа `BrdPrintColors` из
`win_d2d_print.h` — заголовок включается из C, это уже делает `win_main.c`).

### 4.2 Диспетчер

| Публичная функция (`win_print.h`) | WinRT — `win_print.cpp` | GDI |
|---|---|---|
| `win_print_available()` | `win_print_winrt_available()` | всегда доступен |
| `win_print_show(...)` | `win_print_winrt_show(...)` | `win_print_gdi_show(...)` |
| `win_print_direct(...)` | `win_print_winrt_direct(...)` | `win_print_gdi_direct(...)` |
| `win_print_session_abort()` | `win_print_winrt_session_abort()` | `win_print_gdi_session_abort()` |
| `win_print_dialog_message(MSG *)` | всегда `false` | `IsDialogMessageW` при фокусе в окне печати |

- Сигнатуры прежних четырёх функций не меняются; `font_px` остаётся в DIP
  (GDI: `pt = font_px·72/96`).
- Выбор бэкенда — лениво, раз на процесс, с логом: `BRED4_PRINT_BACKEND=gdi`
  → GDI; `=winrt` → WinRT; иначе WinRT, если `win_print_winrt_available()`,
  иначе GDI.
- `win_print_session_abort()` зовёт оба бэкенда (каждый — no-op в простое).
- Правка WinRT-TU — только переименование четырёх определений и внутреннего
  вызова гейта в начале `win_print_show` (`win_print.cpp:1462`); тела и
  поведение Win10+ не меняются.
- Пятая функция нужна для клавиатуры: в главном цикле (`win_main.c:1908`)
  `IsDialogMessageW` есть только для виджета поиска. В `wWinMain` — одна
  строка перед `win_find_dialog_message`.
- Точки вызова: `win_main.c:331, 345, 425`, `win_main_menu.c:379` — не
  меняются. Отдельного `win_print_gdi_available()` нет: бэкенд скомпилирован
  всегда.

### 4.3 Общее в core

Сегодня row→clusters и стили спанов продублированы (static в
`win_d2d_print.cpp`, Swift в mac-painter), формула геометрии — тоже
(`build_and_publish`, `PrintGeometry.swift`).

- `src/core/brd_print_row.{h,c}`: `brd_print_row_clusters(l, page, index,
  spans, span_count, out16, cap, out, max)` и `brd_print_apply_span_styles`.
  TU кладём в `bred4_glyphs` и `bred4_glyphs_test`: зависимость направлена
  `bred4_glyphs → bred4_core`. **Эти библиотеки линкуются и в mac-приложение**
  (`CMakeLists.txt:395, 465`) — TU портативный, после S0 нужен прогон на
  mac-машине.
- `brd_print_geom_fit(img_w, img_h, cell_w, line_h, footer_gap, tab_size)` в
  `brd_print.c`: `columns = floor(img_w/cell_w)`,
  `rows_per_page = floor((img_h − line_h − footer_gap)/line_h)`, минимум 1;
  единицы — вызывающего.
- D2D-painter переходит на core-функцию. Шов `brd_print_build_row`
  удаляется: в `tests/test_print_win32.c` он зовётся в шести местах
  (`:242`, `:280–283`, `:311`, `:679–680`) — проверки границ переносятся в
  core-тест. `test_brd_print` линкует только `bred4_core_test`
  (`CMakeLists.txt:699–707`) — добавить `bred4_glyphs_test`.
- `build_and_publish` и mac `PrintGeometry` переводятся на
  `brd_print_geom_fit` отдельным мелким шагом в конце (для Win7 не обязателен).

### 4.4 Canvas — GDI-примитивы (`win_gdi_canvas`)

Перенос `canvas_gdi.c` пробы без восьми стилей шрифта (печать v1 — один
текстовый формат, как D2D-painter).

- **Шрифт:** `lfHeight = -((pt_x10·dpi_y + 360)/720)`, `FIXED_PITCH|FF_MODERN`,
  `OUT_TT_ONLY_PRECIS`, `PROOF_QUALITY`, `DEFAULT_CHARSET`; гарнитура —
  первый установленный из `k_base_fonts` (на Win7 это Consolas), фактическое
  имя (`GetTextFaceW`) пишет в лог владелец.
- **Ячейка — формула пробы дословно** (`canvas_gdi.c:85–100`): `cell_w` —
  округлённая ширина 64 символов «M», `cell_w = (GetTextExtentPoint32W(M×64).cx
  + 32) / 64`; `line_h = tmHeight + tmExternalLeading`; `ascent = tmAscent`.
  Не `tmAveCharWidth`/`tmHeight` — это другая сетка и другие `columns`.
- `force_cell` — только для превью: экранная копия принтерных метрик.
- `begin_page` переустанавливает `SetBkMode(TRANSPARENT)`,
  `SetTextAlign(TA_LEFT|TA_TOP|TA_NOUPDATECP)` и шрифт. По документации
  `StartPage` атрибуты DC не сбрасывает («doing so will produce the same
  results and reduce code differences between versions of Windows») —
  переустановка остаётся как страховка от различий версий.
- `fill_rect` — только `CreateSolidBrush`/`DeleteObject` с кэшем по COLORREF;
  `DC_BRUSH` запрещён policy-гейтом (§7).
- `draw_run` — как в пробе (`canvas_gdi.c:218`):
  `ExtTextOutW(hdc, x, y, 0, NULL, text, len, dx)`, **без `ETO_CLIPPED`**:
  клипа в проверенном коде не было, при `TA_TOP` и `line_h ≥ tmHeight` глифы
  за полосу строки не выходят. `lpDx`: всем UTF-16-юнитам кластера, кроме
  последнего, шаг 0, последнему — `cells·cell_w`. `len ≤ 8192` (предел
  `ExtTextOutW`; строка печати короче на порядки).
- **Санитайз — чистая функция без HDC:** non-BMP-кластер → `□` U+25A1,
  `cells` кластера сохраняются; ZWJ/ZWNJ (U+200C/D) и селекторы вариаций
  (U+FE00–FE0F) не рисуются; остальные кластеры нулевой ширины (combining)
  рисуются с шагом 0 поверх базового — иначе пропадут разложенные диакритики
  вроде `e + U+0301`. Суррогатные пары в `ExtTextOutW` не попадают никогда.
- Один canvas — один поток: превью (UI-поток, экранный DC под
  `MM_ANISOTROPIC`) и печать (рабочий поток, printer HDC) — разные экземпляры.
  Canvas не логирует.

### 4.5 Геометрия и painter страницы (`win_gdi_page`)

- `win_gdi_geom_from_caps` — чистая функция от `GetDeviceCaps`
  (`LOGPIXELSX/Y`, `PHYSICALWIDTH/HEIGHT`, `PHYSICALOFFSETX/Y`,
  `HORZRES/VERTRES`), правила пробы (`page_geom.c:14–23`): отрицательный
  offset → 0; `phys <= 0` → `area + 2·off`; `phys >= area + off`; геометрия
  валидна при `dpi > 0` и `area > 0`. Обёртка снимает caps с HDC.
- Раскладка: ячейка + `brd_print_geom_fit` с зазором футера
  `round(8·dpi_y/96)` (8 DIP D2D-пути в пикселях принтера); `tab_size` — из
  документа (`doc->tab_size > 0 ? doc->tab_size : 4`, как в
  `win_print_show`).
- **Ключ геометрии** — `(dpi_x, dpi_y, phys_w, phys_h, off_x, off_y, area_w,
  area_h, cell_w, line_h, ascent)`; чистая функция сравнения для теста.
- `win_gdi_page_paint(hdc, canvas, layout, page, style, colors, spans,
  span_count, geom)` повторяет `brd_print_machine_paint_page`: пустой срез не
  рисуется, ряды — `brd_print_row_clusters`, футер `N / M` у правого края в
  последней `line_h`, абсолютные N и M. Начало координат — левый верхний угол
  printable area, единицы — пиксели принтера.
- `BrdPrintColors` (float) → `COLORREF`.

### 4.6 Окно печати и поток

**Окно — немодальный диалог по шаблону**, как остальные диалоги приложения
(`bred4.rc:40–42`, `:70–73`): `IDD_PRINT` в `res/bred4.rc`, ID — свободный
блок в `res/dlg_ids.h` после `IDD_GOTO_LINE` (2170); `DS_SETFONT | WS_POPUP |
WS_CAPTION | WS_SYSMENU`, `FONT 8, "MS Shell Dlg", 400, 0, 0x1`. Фиксированный
размер, владелец — главное окно (`CreateDialogParamW`). Контролы:

- область превью — дочерний класс `Bred4PrintPreview` (свой класс в шаблоне —
  прецедент `CONTROL "",IDC_PREVIEW,"Bred4EditCtrl"`, `bred4.rc:51`);
- `<<`, поле номера страницы, «of M», `>>`; PgUp/PgDn/Home/End;
- флажки `Black and white`, `Page numbers`;
- `IDOK` = «Print...», `IDCANCEL` = «Close». Tab, Alt-мнемоники, Enter и Esc
  даёт `IsDialogMessage` (§4.2).

Превью v1: одна страница, вписанная в область превью; масштабируется
printable area (`preview.c:55–61`), лист белый на сером; без зума и
прокрутки.

```
Ctrl+P → CoInitializeEx (STA; S_FALSE — успех, RPC_E_CHANGED_MODE — отказ)
       → PrintDlgExW(PD_RETURNDEFAULT): DEVMODE/DEVNAMES принтера по умолчанию
         → CreateDCW → геометрия + ячейка → DeleteDC, GlobalFree
         (принтера нет → номинал A4 @ 600 dpi, ячейка с memory DC)
       → brd_print_layout_create (UI-поток; хуки прогресса) — снапшот сеанса
       → page_count == 0 → тост «Nothing to print», сеанс не начинается
       → окно печати: превью страницы 1, «N / M», флажки, Print..., Close
  [Print...] → PrintDlgExW: владелец — ГЛАВНОЕ окно;
             PD_RETURNDC | PD_USEDEVMODECOPIESANDCOLLATE | PD_NOSELECTION
             | PD_NOCURRENTPAGE | PD_HIDEPRINTTOFILE;
             nMaxPageRanges = 1, lpPageRanges = {1, M}, nMinPage = 1, nMaxPage = M
    Cancel / Apply → возврат в окно
    Print  → abort-флаг уже стоит → HDC/DEVMODE освободить, не печатать
           → ключ геометрии HDC равен превьюному → задание сразу
             отличается → пересчёт от снапшота («Preparing...») → задание
           → диапазон: (Flags & PD_PAGENUMS) ? lpPageRanges[0] : все;
             brd_print_resolve_range; пусто → тост, возврат в окно
  задание → рабочий поток; окно: «Printing page n of m», IDOK = «Cancel»
  итог    → успех: окно закрывается
           отмена / ошибка: HDC освобождён, тост/лог, окно остаётся в превью
```

- **COM:** `ensure_ole` ленивый (`win_dlg_system.cpp:50–64`) — до первого
  `PrintDlgExW` квартира не гарантирована. Инициализация — как в начале
  `win_print_direct`: `CoInitializeEx(NULL, COINIT_APARTMENTTHREADED |
  COINIT_DISABLE_OLE1DDE)`; `CoUninitialize` не зовём.
- **Владелец диалога — главное окно:** обычная модальность для приложения.
  Хук замены документа (`session_release`, `win_session.c:286–298`) ставит
  флаг; проверка флага после возврата из диалога закрывает гонку.
- `nMinPage`/`nMaxPage` в `PRINTDLGEXW` — `DWORD`, зажим не нужен.
  `PD_PAGENUMS` на входе не ставится (проверено в пробе без него); на выходе
  флаг означает заданный диапазон. `PD_RESULT_APPLY` — как Cancel.
- «Print to file» скрыт: иначе `DEVNAMES` вернул бы `FILE:` и `lpszOutput`
  пришлось бы выставлять отдельно. На Win7 файловый вывод дают XPS Document
  Writer и PDF-принтеры.
- Повторный `Print...` при открытом сеансе активирует окно (лог, `false`).
  Редактор остаётся доступным: печатается приватный снапшот (политика Win10+).
  Замена документа завершает сеанс.
- `style_changed` звать на каждый клик флажка: конец сессии Windows
  (`WM_ENDSESSION`, `win_main.c:1326–1335`) не приносит окну `WM_DESTROY`.
- **DPI:** в манифесте только `dpiAwareness PerMonitorV2`
  (`res/app.manifest:29–33`), Win7 этот элемент не знает — процесс там
  DPI-unaware, окно масштабирует систему, ручное масштабирование не нужно.
  На Win10+ с override окно остаётся светлым и системного размера.
  `win_modal_enter/leave` не нужны: счётчик читается только в
  `win_main_mru.c:195`.

### 4.7 Потоки, отмена, время жизни

- **UI-поток:** COM, геометрия принтера по умолчанию, обе раскладки (хуки
  прогресса со своими порогами — 300 мс / 200 тыс. строк: в WinRT хук static
  в анонимном namespace и из C недоступен), окно, `PrintDlgExW`, приём HDC,
  join.
- **Рабочий поток живёт только на время задания** и единолично владеет
  printer HDC и layout. Прогресс и итог — только `PostMessage`.
- **Цикл задания не знает GDI** — он параметризуется операциями:

```c
typedef struct {
    bool (*start_doc)(void *ud, const WCHAR *doc_name, const WCHAR *output);
    bool (*start_page)(void *ud);
    bool (*end_page)(void *ud);
    bool (*end_doc)(void *ud);
    void (*abort_doc)(void *ud);
} WinPrintJobOps;
```

  Production подставляет `StartDocW`/`StartPage`/`EndPage`/`EndDocW`/
  `AbortDoc`, тест — счётчики: `StartDoc` на memory DC документацией не
  обещан.
- **После `StartDoc` любой исход, кроме полного успеха, — только `AbortDoc`**
  (ровно один раз): флаг отмены между страницами, `EndPage`/`EndDoc` вернули
  `≤ 0`, ошибка рисования. `EndDoc` — только после успешной последней
  `EndPage`. Иначе отменённое задание уйдёт в принтер частично и будет
  отмечено успехом. Проба делала так же (`print_job.c:91, 99, 110`).
- **Отмена:** атомарный флаг + `SetAbortProc` на рабочем потоке (процедура
  возвращает `!cancel`; при `SP_OUTOFDISK` — `FALSE`; перекачка сообщений
  нужна только в этом случае). `StartPage/EndPage/EndDoc/AbortDoc` —
  блокирующие, время зависит от драйвера и сети.
- **Освобождение HDC, DEVMODE и layout — только на UI-потоке после
  `WaitForSingleObject(worker)`** в teardown окна; ожидание дольше 2 с
  логировать.
- `win_print_gdi_session_abort()` не ждёт: ставит флаг и посылает окну
  закрытие.
- **Во время задания:** `IDOK` = «Cancel» (отменяет, окно остаётся);
  Close/Esc/крестик — отменить и закрыть после остановки задания; флажки и
  навигация недоступны.
- **HDC освобождается после каждого задания** (успех, отмена, ошибка);
  повторная печать — всегда через новый диалог.
- **Закрытие главного окна:** owned-диалог разрушается в
  `DestroyWindow(g_main)` (`app_shutdown`, `win_main.c:1598–1624`) раньше
  отчёта `flo exit` и `win_log_shutdown` — cancel + join на UI-потоке.
- **Конец сессии Windows:** ничего специально не делать — процесс завершает
  система, как у любого GDI-приложения.
- Лог — с маркером потока, не под своим локом (`win_log` под критической
  секцией, `win_log.c:20, 35`).

### 4.8 Direct (CLI)

`win_print_gdi_direct` — сигнатура `win_print_direct`, синхронно в вызывающем
потоке (headless CLI без окна и message loop).

- `OpenPrinterW` → `DocumentPropertiesW(DM_OUT_BUFFER)` →
  `CreateDCW(WINSPOOL, printer, NULL, dm)` — цепочка `printer_dims`
  WinRT-direct.
- Геометрия → `brd_print_layout_create` → `brd_print_resolve_range` → цикл
  задания (§4.7) без отмены; COM не нужен.
- `--out` → `DOCINFO.lpszOutput`; после `EndDoc` файл проверяется через
  `win_file_stat` (`win_file_io.h:81`; `GetFileAttributesW` вне владельцев
  запрещён fs-policy). Код 0 требует непустой файл (Т16). Что пишет драйвер
  в файл — не документировано, закрывается в приёмке.

### 4.9 Ч/б и emoji

- Ч/б — только `style.monochrome`, правило D2D: синтаксис не красится, весь
  текст ink, dim-кластеры dim. Люминанс-палитру пробы (`palette.c`) не
  переносим. `DEVMODE.dmColor` не читаем.
- Emoji — санитайз на этапе рисования (§4.4); ширина кластера в раскладке не
  меняется. BMP-символы `✅❌⚠` остаются текстом.

## 5. Файлы

| Файл | Статус | Содержание |
|---|---|---|
| `src/core/brd_print_row.{h,c}` | новый | §4.3 |
| `src/core/brd_print.{h,c}` | правка | `brd_print_geom_fit` |
| `src/platform/win32/d2d_com/win_d2d_print.{h,cpp}` | правка | painter на core-функции; шов удалён |
| `src/platform/win32/win_gdi_canvas.{h,c}` | новый | §4.4 |
| `src/platform/win32/win_gdi_page.{h,c}` | новый | §4.5 |
| `src/platform/win32/win_print_gdi.{h,c}` | новый | сеанс, задание, поток, direct |
| `src/platform/win32/win_print_gdi_window.c` | новый | окно печати |
| `src/platform/win32/win_print.c` | новый | диспетчер |
| `src/platform/win32/win_print.{h,cpp}` | правка | `win_print_winrt_*`, `win_print_dialog_message`, комментарий заголовка |
| `src/platform/win32/win_main.c` | правка | одна строка в цикле `wWinMain` |
| `res/bred4.rc`, `res/dlg_ids.h` | правка | `IDD_PRINT` и ID контролов |
| `CMakeLists.txt` | правка | `bred4_print_gdi_objs`, `win_print.c` в `bred4_print_fe_objs`, тест, policy-гейт, `test_brd_print` += `bred4_glyphs_test` |
| `tests/test_print_gdi_win32.c` | новый | §7 |
| `tests/check_print_gdi_policy.cmake` | новый | §7 |
| `tests/test_brd_print.c`, `tests/test_print_win32.c` | правка | кейсы S0 |

Не меняются: `win_main_menu.c`, `win_cli`, `win_prefs`. Имена модулей
условные, стиль — C ABI.

Перенос из пробы: `canvas_gdi.c` → `win_gdi_canvas.c`; `page_geom.c` →
`win_gdi_page.c`; `print_job.c` → `win_print_gdi.c` (плюс `AbortDoc`-политика
уже была, join — новый); `preview.c` → окно. Не переносятся: `painter.c`
(тестовые страницы), `palette.c`, `log.c`, `main.c`.

## 6. Срезы

| Срез | Содержание | Состояние после | Гейт |
|---|---|---|---|
| S0 | общее в core (§4.3) | поведение Win10+ и mac не меняется | fast, gate, `test.bat full Asan`; прогон на mac-машине |
| S1 | `win_gdi_canvas` + policy-гейт | — | fast |
| S2 | `win_gdi_page` | сверка с D2D на одном документе | fast, gate |
| S3 | диспетчер + `win_print_gdi_direct` + цикл задания с ops-швом | CLI `--print` работает на Win7; меню на Win7 ещё серое — `show`/`available` подключаются в S4 | fast, gate; Win11: `BRED4_PRINT_BACKEND=gdi` + MS Print to PDF |
| S4 | окно печати, `win_print_gdi_show`, `win_print_dialog_message`, строка в цикле, `IDD_PRINT`, abort, документация | Print на Win7 полностью | gate; `gate.bat release` — по указанию |
| S5 | приёмка | — | §8 |

## 7. Тесты

`test_print_gdi_win32` (метки `fast;win32`; без окон, принтеров, фокуса и
пользовательских настроек):

- `Geom.*` — `win_gdi_geom_from_caps`: offset 0, отрицательный → 0,
  `phys <= 0`, `phys < area + off`, landscape, A4/Letter, невалидные caps.
- `Geom.Key*` — ключ геометрии до и после диалога: равные caps → без
  пересчёта; другой dpi, printable area или ячейка → пересчёт.
- `Sanitize.*` — non-BMP → `□` с прежними `cells`; ZWJ и селекторы вариаций
  убраны; combining остался с шагом 0; BMP-символы на месте; сумма клеток
  строки не меняется.
- `Canvas.*` — memory DC с маленькой DIB-секцией: ячейка совпадает с формулой
  замера на том же DC; заливки разными цветами и рамка; `draw_run` — чернила
  внутри клеток, `lpDx` без дрейфа (110 колонок → правая граница ровно
  `110·cell_w`); кэш кистей (одинаковый COLORREF → тот же `HBRUSH` через
  debug-шов); после destroy счётчики GDI canvas нулевые; `GetGuiResources`
  — только мягкая проверка. Без абсолютных пиксельных констант: метрики
  шрифта зависят от версии Windows.
- `Page.*` — страница на memory DC: полосы чернил соответствуют
  `brd_print_row_at`; пустой ряд не рисуется; футер `N / M` у правого края и
  отсутствует при `page_numbers = false`; в mono только ink/dim.
- `Page.CrossCheckD2D` — тот же документ через `brd_print_machine_paint_page`
  + `replay_page` (кейс пропускается без D2D-машины, как `test_print_win32`):
  колонки ±1, `rows_per_page` ±2, чернильные границы — с допуском масштаба.
- `Job.*` — цикл задания на счётчиках ops: отмена после страницы 2 →
  `abort_doc` ровно один раз, `end_doc` не зван, страницы 3+ не рисовались;
  успех → `end_page` ×N и `end_doc`; ошибка `end_page` → `abort_doc`.

core (`test_brd_print`, под ASan): `RowClustersMatchGlyphsBuild`,
`RowClustersApplySpanStyles` (область по строке, перекрытие), `GeomFit*`
(минимум 1, резерв футера), границы (past-end, NULL).

policy — `print_gdi_policy` (`fast;policy`): в `win_gdi_*.c` и
`win_print_gdi*.c` запрещены `DC_BRUSH`, `SetDCBrushColor`, `DC_PEN`,
`SetDCPenColor`, включения `d2d1`/`windows.ui`, `RoInitialize`, `combase`.
Баг `DC_BRUSH` на memory DC не воспроизводится — источник единственное место,
где его ловить; вторая половина списка держит бэкенд грузящимся на Win7.

ctest: +2 записи.

## 8. Приёмка

- **Win11** (Release, `BRED4_PRINT_BACKEND=gdi`): Ctrl+P → окно → Print... →
  Microsoft Print to PDF — текст, подсветка, ч/б, номера, диапазон, отмена на
  длинном задании; Tab/Enter/Esc в окне; диалог открывается на принтере по
  умолчанию с `nMaxPage` = числу страниц, флажка «Print to file» нет; смена
  принтера или ориентации → «Preparing...», `relayout` в логе, отпечаток по
  новой раскладке; Cancel в диалоге возвращает в окно; колонки/строки/число
  страниц против WinRT-пути на том же документе; CLI `--print … --printer
  "Microsoft Print to PDF" --out x.pdf` → exit 0, непустой файл; Ctrl+P →
  закрыть главное окно → `flo exit: 0`; `dumpbin /imports` — новых Win8+-
  импортов нет.
- **Win7 VM ×2** (ReleaseStatic; Debug тянет `ucrtbased.dll`): XPS Document
  Writer — стр. 1 открывается в XPS Viewer (в т.ч. emoji-файл → квадратики),
  A4/Letter, landscape, color/mono, диапазон, copies; отмена внутри длинной
  страницы; текст с `e + U+0301` и `⚠ + U+FE0F` — без тофу и без пропавших
  диакритиков; печать со снятым «Black and white» на моно-принтере; 1000
  страниц — время/память/спул без роста; `flo exit: 0`; лог содержит
  принтер, dpi, геометрию, фактический шрифт, `emoji_boxes`, страницы, итог.
- **Реальные принтеры** (у автора): лазерный и струйный — `PHYSICALOFFSET`,
  рамка внутри листа, поля, цвет/ч-б, 300/600/1200 dpi без дрейфа,
  copies/collate, дуплекс, отмена из очереди, размер спула.

## 9. Документация

- `README.md:60`, `.github/workflows/release.yml:96`,
  `.agents/skills/release-windows-tag/SKILL.md:88` — «печать требует Win10
  1803+; на Win7 пункты отключены» → Win7: окно печати и классический диалог,
  без цветных emoji.
- `docs/REQUIREMENTS.md` Т16 — Win7: пункты активны, GDI-бэкенд; «не в v1:
  GDI/EMF как основной путь» → «GDI — только бэкенд Win7».
- `docs/PLAN.md:681, 738`, `docs/ARCHITECTURE.md:1095, 1131` (+ модули и
  диспетчер).
- `res/app.manifest:31` — комментарий «Degrades to system DPI on Windows 7»
  неточен (процесс там DPI-unaware); поправить текст, поведение не менять.
- `memo/facts-windows.md` — блок «Печать Win7 (GDI-бэкенд)».
- `docs/keys.md` — без изменений.

## 10. Вне объёма и backlog

32-bit Win7 (D7); реальные принтеры без hardware; встроенный emoji-шрифт и
shaping; зум и прокрутка превью; раскладка в рабочем потоке с прогрессом (v1 —
UI-поток + тост); Page Setup и поля — вне продукта; единый painter над Canvas
для D2D+GDI; mac на core-хелперах; Win8/8.1 (остаются на WinRT-пути).

Кандидат на будущее, решения не требует: элемент манифеста
`printerDriverIsolation` (Win7+) изолирует драйвер принтера в отдельном
процессе — сбой драйвера не роняет приложение. Влияет на всё приложение и на
печать Win10+ тоже, поэтому в план не входит.

## 11. Ловушки

- После `StartDoc` неуспех завершать только `AbortDoc`; `EndDoc` фиксирует
  частичную печать.
- Не `SetDCBrushColor` + `DC_BRUSH` — страница выходила красной.
- Не отправлять non-BMP в GDI на Win7 — XPS Viewer перестаёт открывать
  страницу.
- Не строить раскладку на natural advance — он различается между ОС и
  машинами; только `lpDx` и ячейка, измеренная на printer HDC.
- Не брать метрики ячейки для бумаги из превью-DC; в превью они принудительно
  равны принтерным. Внешний вид глифов в превью — best effort.
- Замер ячейки — формула пробы (64 «M», external leading), без `ETO_CLIPPED`:
  оба отклонения от проверенного кода дают непроверенное поведение.
- `PD_RETURNDEFAULT` отдаёт только `DEVMODE`/`DEVNAMES`; HDC для замера
  создаём сами и удаляем сразу.
- После диалога сверять ключ геометрии с превьюным.
- Явные `DEVMODEW`/`PRINTDLGEXW`/`DOCINFOW`: без `UNICODE` `DEVMODE` — это
  `DEVMODEA`.
- Копии — драйверу (`PD_USEDEVMODECOPIESANDCOLLATE`), приложение печатает
  один раз; на реальных драйверах не проверено.
- Не освобождать HDC, DEVMODE и layout, пока рабочий поток не завершён
  (доступ к GDI-объектам не сериализуется).
- COM перед `PrintDlgExW` инициализировать явно — `ensure_ole` ленивый.
- Для Win7 — только Release/ReleaseStatic.
- FS-проверки `--out` — только через `win_file_io`.

## 12. Соответствие аудиту

| № | Находка | Где учтено |
|---|---|---|
| 1 | `AbortDoc` после `StartDoc` | §4.7, §11 |
| 2 | `IsDialogMessage` в цикле, пятая точка фасада | §4.2, §4.6, §5 |
| 3 | явная инициализация COM | §4.6, §11 |
| 4 | окно — диалоговый шаблон, `bred4.rc` меняется | §4.6, §5 |
| 5 | `PD_PRINTTOFILE` | §4.6 (D9) |
| 6 | владелец диалога — главное окно; abort-флаг после диалога | §4.6 |
| 7 | ops-шов цикла задания | §4.7, §7 |
| 8 | формула замера ячейки | §4.4 |
| 9 | без `ETO_CLIPPED` | §4.4 |
| 10 | санитайз и BMP-диакритики | §4.4, §7, §8 |
| 11 | guard `page_count == 0` | §4.6 |
| 12 | ожидание потока, освобождение HDC | §4.7 |
| 13 | `tab_size` из документа | §4.5 |
| 14 | `brd_print_row.c` в mac-сборке | §4.3, §6 |
| 15 | `nMaxPage` — `DWORD` | §4.6 |
| 16 | `PD_RESULT_APPLY` | §4.6 |
| 17 | `StartPage` не сбрасывает DC | §4.4 |
| 18 | `SP_OUTOFDISK` | §4.7 |
| 19 | `phys >= area + off` | §4.5 |
| 20 | `ExtTextOutW` ≤ 8192, без суррогатов | §4.4 |
| 21 | `PD_PAGENUMS` на входе | §4.6 |
| 22 | `style_changed` на клик | §4.6 |
| 23 | `win_modal_enter/leave` не нужны | §4.6 |
| 24 | шесть вызовов шова | §4.3 |
| 25 | `test_brd_print` += `bred4_glyphs_test` | §4.3, §5 |
| 26 | тесты без абсолютных констант, маленький DIB, счётчики canvas | §7 |
| 27 | DPI на Win7 | §4.6, §9 |
| 28 | свой хук прогресса | §4.7 |
| 29 | дополнения приёмки | §8 |

Уточнение к находке 10: combining-кластеры рисуются с шагом 0 (диакритики
сохраняются), а ZWJ и селекторы вариаций не рисуются — по решению пробы
(`handoff_win7_gdi_print_2026-12-04.md`, §1.2) и чтобы не полагаться на
поведение Win7-фолбэка для `U+FE0F`; в приёмке это отдельный пункт.
