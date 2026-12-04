# План: печать на Windows 7 — GDI-бэкенд

Дата: 2026-12-04. **Заменён итоговым планом** `handoff_print_win7_gdi_plan_2026-12-04.md` (аудит принят целиком; этот файл — история ред. 1–2, по нему не реализовывать). Реализация не
начата. Ред. 2: под решения — порядок «превью → диалог», окно в первой
поставке.
Контекст: handoff `handoff_win7_gdi_print_2026-12-04.md` (итоги пробы
`print_probe3`; исходники вне git — `E:\cpp\work\print_probe3\src`), факты
`memo/facts-windows.md` (блок «Печать GDI на printer DC»), REQUIREMENTS Т16,
threading-контракт `design_print_threading_2026-12-01.md`, painter
`win_d2d_print.{h,cpp}`, frontend `win_print.{h,cpp}`.

## 0. Ответы на вопросы автора

**Шим или отдельные методы.** Отдельные методы. Бэкенд Win7 — новые C-модули
со своими функциями (`win_gdi_canvas`, `win_gdi_page`, `win_print_gdi`).
Шима — эмуляции Win8+-интерфейсов под существующий конвейер — не будет (§2.1).
Снаружи вход один: `win_print_show/direct/session_abort/available` сохраняют
имена и сигнатуры, маршрут выбирает диспетчер `win_print.c` (§2.2), поэтому
`win_main.c` и меню не ветвятся по ОС.

**Дополнительные пункты меню на Win7.** Нет. **Прятать на Win10+.** Нечего:
меню одно на всех ОС. Вход тот же — `File → Print...` (Ctrl+P); всё
Win7-специфичное живёт в собственном окне печати, которое открывает этот же
пункт (§2.3).

## 1. Что не работает на Win7 сейчас

- `win_print_available()` → false (нет combase): `IDM_FILE_PRINT` серый,
  `win_print_show` сразу выходит.
- CLI `--print` идёт не через гейт, а через `brd_print_machine_create()`: на
  чистой Win7 (без Platform Update) машина не создаётся (command lists —
  D2D 1.1), тост «Printing needs Direct2D/Direct3D support», exit 1.
- `ID2D1PrintControl` требует `IPrintDocumentPackageTarget` (Win8+), WinRT
  print UI — combase (Win8+). Ни одна из опор Win10+-пути на Win7 нет.

## 2. Решения

### 2.1 Не шим: отдельный бэкенд

- **Эмулировать нечего.** Шим означал бы подменить `IPrintDocumentPackageTarget`
  и `ID2D1PrintControl` (его `AddPage` принимает D2D command list) поверх GDI.
  Command list на Win7 без Platform Update не создать, а replay возможен
  только в D2D-цель, не в GDI.
- **Единицы и метрики другие.** Win10+ считает страницу в DIP (float, 96 dpi)
  и опирается на advances DWrite. GDI — целые пиксели принтера (dpi драйвера),
  и natural advance в GDI непортабелен: те же строки дают 1992/2126/1947 px
  на Win7 и 2285/2267/1724 px на Win11. Раскладка GDI идёт от printer-метрик
  ячейки и `lpDx`, не от natural advance.
- **Общий painter над интерфейсом «Canvas»** (архитектура пробы: `canvas.h` +
  два бэкенда) — правильный конечный вид, но он требует переписать D2D-painter,
  то есть тронуть Win10+. Не в этом слайсе (§9). Сейчас общими становятся
  только части, не зависящие от бэкенда (§2.4).

### 2.2 Диспетчер — один вход (решение D1)

| Публичная функция (`win_print.h`) | WinRT — `win_print.cpp` | GDI — `win_print_gdi.c` |
|---|---|---|
| `win_print_available()` | `win_print_winrt_available()` | всегда доступен |
| `win_print_show(...)` | `win_print_winrt_show(...)` | `win_print_gdi_show(...)` |
| `win_print_direct(...)` | `win_print_winrt_direct(...)` | `win_print_gdi_direct(...)` |
| `win_print_session_abort()` | `win_print_winrt_session_abort()` | `win_print_gdi_session_abort()` |

- Сигнатуры публичных функций не меняются. `font_px` остаётся в DIP: GDI
  восстанавливает кегль (`pt = font_px·72/96`) и считает `lfHeight` от dpi
  принтера.
- Выбор бэкенда — лениво, раз на процесс, с логом (решение D6):
  `BRED4_PRINT_BACKEND=gdi` → GDI; `=winrt` → WinRT; иначе WinRT, если
  `win_print_winrt_available()`, иначе GDI. Побочный плюс: печать появляется
  и там, где WinRT-гейт сломан (сегодня там серое меню).
- `win_print_session_abort()` зовёт оба бэкенда (каждый — no-op в простое).
- Правка WinRT-TU — только переименование четырёх определений и внутреннего
  вызова гейта в начале `win_print_show`; тела, логи и поведение Win10+ не
  меняются.
- `win_main.c`, `win_main_menu.c`, `win_cli`, `win_prefs`, `bred4.rc` не
  меняются: ни новых ID, ни акселераторов, ни ветвления в `build_menus`.
- Отдельного `win_print_gdi_available()` не вводим: бэкенд скомпилирован
  всегда, отсутствие принтеров показывает сам `PrintDlgExW` (штатное
  поведение Win32-приложений).

### 2.3 Меню без ветвления по ОС; окно печати Win7

Принцип тот же, что REQUIREMENTS Т16 закрепил для Win10+: пункт
`Print Preview` удалён, превью и настройки живут в UI печати. На Win7 роль
этого UI выполняет собственное окно, а не меню.

- Black and white / Page numbers — опции сеанса печати; на Win10+ они в
  flyout и пишут `[print]` через `style_changed`. На Win7 их дом — то же
  место в потоке: окно печати, а не меню.
- Меню тестами не покрыто (`build_menus`/`file_menu_update_state` в tests
  не вызываются), а в автоматизации раскрывается только через
  F10 → Right → Down: OS-ветка меню проверялась бы только руками на VM.

Поток на Win7 — превью → диалог (решение D3):

```
Ctrl+P → геометрия принтера по умолчанию (без диалога)
         → brd_print_layout_create (UI-поток; хуки прогресса — как в WinRT)
         → окно печати: превью, «N / M», два флажка, [Print…] [Close]
  [Print…] → PrintDlgExW (владелец — окно; PD_RETURNDC
           | PD_USEDEVMODECOPIESANDCOLLATE | PD_PAGENUMS | PD_NOSELECTION
           | PD_NOCURRENTPAGE, nMaxPageRanges = 1)
    Cancel → возврат в окно
    Print  → сеанс получает HDC, DEVMODEW, диапазон
           → геометрия HDC совпадает с превью → задание сразу
           → отличается (другой принтер, бумага, ориентация)
               → пересчёт раскладки от снапшота сеанса («Preparing…») → задание
  задание → рабочий поток: StartDoc → StartPage… EndPage → EndDoc
         → окно показывает «Printing page n of m», [Print…] → [Cancel]
  итог    → успех: окно закрывается; отмена/ошибка: тост/лог, окно остаётся
```

```
+-- Print -- sample.c ----------------------------------+
| [<<]  Page [ 3 ] of 187  [>>]    [x] Black and white   |
|                                 [x] Page numbers      |
| +----------------------------+                         |
| |                            |  Printer: Microsoft XPS |
| |         page (fit)         |  Document Writer        |
| |                            |                         |
| +----------------------------+                         |
|                              [ Print... ]  [ Close ]   |
+-------------------------------------------------------+
```

- Окно идёт первым — тот же сценарий, что Win10+ (Ctrl+P → превью с опциями
  → Print). «Print…» с многоточием открывает диалог, а «Print» системного
  диалога сразу печатает: одно подтверждающее нажатие. Диалог знает реальное
  число страниц (`nMinPage = 1`, `nMaxPage = min(M, 65535)`), диапазон
  выбирается после просмотра.
- Геометрия для превью: `PrintDlgExW(PD_RETURNDEFAULT)` без диалога отдаёт
  `DEVMODE`/`DEVNAMES` принтера по умолчанию; HDC для замера создаём через
  `CreateDCW` и сразу удаляем — в сеансе живут только числа. Принтера нет —
  номинальный лист A4 @ 600 dpi и ячейка, замеренная на memory DC (в пробе
  printer cell = memory DC cell); окно работает, а отсутствие принтеров
  показывает сам диалог.
- Диалог открывается на принтере по умолчанию, то есть на том, что был в
  превью. Расхождение возникает только при явной смене принтера или его
  настроек: геометрия HDC из диалога сравнивается с превьюной по ключу
  (dpi, страница, printable area, ячейка); при отличии раскладка строится
  заново от замороженного снапшота сеанса (как смена принтера в flyout на
  Win10+), старая освобождается после готовности новой.
- Диапазон резолвится `brd_print_resolve_range` по итоговому числу страниц;
  пустое пересечение (например, после пересчёта) → тост, возврат в окно.
- Окно — владеемое немодальное (owner — главное окно), одно на процесс;
  повторный `Print...` при открытом сеансе активирует его. Редактор остаётся
  доступным: печатается приватный снапшот раскладки (та же политика, что
  Win10+). Замена документа (`print_on_doc_replace`) завершает сеанс.
- Флажки пишутся через `style_changed` при закрытии сеанса — тот же
  `print_style_persist`, те же ключи `[print]`.
- Превью v1: одна страница, вписанная в клиентскую область; кнопки `<<`/`>>`,
  PgUp/PgDn/Home/End, номер страницы; без зума, двух страниц и непрерывной
  прокрутки. Контролы — системные светлые (darkmodelib Win7 отсекает, как и у
  встроенных диалогов).

Паритет с Win10+:

| Win10+ (flyout) | Win7 |
|---|---|
| принтер, copies, collate, диапазон | `PrintDlgExW`; один непрерывный диапазон `A-B` либо все страницы |
| бумага, ориентация, цвет/ч-б драйвера, дуплекс, качество | `PrintDlgExW` → Preferences… → `DocumentPropertiesW` (лист драйвера) |
| Black and white | флажок в окне → `[print] print_monochrome` |
| Page numbers | флажок в окне → `[print] print_page_numbers` |
| превью | окно печати: тот же GDI-painter на экранном DC |
| Cancel | [Cancel] в окне во время задания; очередь печати |
| emoji | `□` (решение 04.12) |

### 2.4 Общее — в core (закрывает открытый вопрос 6 handoff)

Сегодня row→clusters и стили спанов продублированы: static `build_row_slice`/
`apply_span_styles` в `win_d2d_print.cpp` и Swift `applySpanStyles` в
`PrintPainter.swift` (с комментарием «win does the same»). Формула геометрии
— тоже дважды: `build_and_publish` (win_print.cpp) и `PrintGeometry.swift`.
GDI-painter не должен стать третьей копией.

- `src/core/brd_print_row.{h,c}`: `brd_print_row_clusters(l, page, index,
  spans, span_count, out16, cap, out, max)` — `brd_glyphs_build` среза строки
  с применёнными стилями спанов; `brd_print_apply_span_styles(...)`. TU
  кладём в `bred4_glyphs` и `bred4_glyphs_test`: зависимость направлена
  `bred4_glyphs → bred4_core`, не наоборот, поэтому в `brd_print.c` ему места
  нет.
- `brd_print_geom_fit(img_w, img_h, cell_w, line_h, footer_gap, tab_size)` в
  `brd_print.c`: `columns = floor(img_w/cell_w)`,
  `rows_per_page = floor((img_h − line_h − footer_gap)/line_h)`, минимум 1;
  единицы — вызывающего (DIP или пиксели принтера).
- D2D-painter (`brd_print_machine_paint_page`) переходит на core-функцию.
  Диагностический шов `brd_print_build_row` удаляется: его роль — прямой тест
  core-функции под ASan.
- `build_and_publish` и mac `PrintGeometry` переводятся на
  `brd_print_geom_fit` отдельным мелким шагом в конце (для Win7 не обязателен;
  mac — на другой машине).

### 2.5 Canvas — GDI-примитивы (`win_gdi_canvas`)

Перенос `canvas_gdi.c` пробы без восьми стилей шрифта и тестовых режимов:
печать v1 использует один текстовый формат, как D2D-painter.

- `set_font(pt_x10, dpi_y)` на данном DC: `lfHeight =
  -((pt_x10·dpi_y + 360)/720)`, `FIXED_PITCH|FF_MODERN`, `OUT_TT_ONLY_PRECIS`,
  `PROOF_QUALITY`; ячейка (`cell_w`, `line_h`, `ascent`) — `GetTextMetricsW`
  на этом же DC. Гарнитура — первый установленный из `k_base_fonts` (на Win7
  это Consolas); фактическое имя (`GetTextFaceW`) попадает в лог.
- `force_cell(...)` — только для превью: экранная копия принтерных метрик.
- `begin_page`: после `StartPage` заново `SetBkMode(TRANSPARENT)`,
  `SetTextAlign(TA_LEFT|TA_TOP|TA_NOUPDATECP)`, шрифт — драйверы сбрасывают
  состояние по-разному.
- `fill_rect`: только `CreateSolidBrush`/`DeleteObject` с кэшем по COLORREF.
  `DC_BRUSH`/`SetDCBrushColor` запрещены policy-гейтом (§5).
- `draw_run`: `ExtTextOutW` + `lpDx` — всем UTF-16-юнитам кластера, кроме
  последнего, шаг 0, последнему `cells·cell_w`; `ETO_CLIPPED` по строке
  (горизонтального клипа нет: `columns = floor(img_w/cell_w)` гарантирует,
  что последняя клетка влезает).
- Санитайз non-BMP — чистая функция без HDC (тестируется отдельно).
- Один canvas — один поток: превью (UI-поток, экранный DC под
  `MM_ANISOTROPIC`) и печать (рабочий поток, printer HDC) — разные экземпляры.
- Canvas не логирует: diagnostics пишет владелец, не под своим локом.

### 2.6 Painter страницы (`win_gdi_page`)

- `win_gdi_geom_from_caps` — чистая функция от шести `GetDeviceCaps`
  (`LOGPIXELSX/Y`, `PHYSICALWIDTH/HEIGHT`, `PHYSICALOFFSETX/Y`,
  `HORZRES/VERTRES`): `phys <= 0` → `area + 2·off`, отрицательный offset →
  0. Обёртка снимает caps с HDC и добавляет ячейку и `brd_print_geom_fit` с
  зазором футера `round(8·dpi_y/96)` (8 DIP D2D-пути в пикселях принтера).
- `win_gdi_page_paint(hdc, canvas, layout, page, style, colors, spans,
  span_count, geom)` повторяет `brd_print_machine_paint_page`: пустой срез
  не рисуется, ряды — `brd_print_row_clusters`, футер `N / M` у правого края
  в последней `line_h`, абсолютные N и M. Начало координат — левый верхний
  угол printable area, единицы — пиксели принтера; `BrdPrintPage` (DIP) не
  используется.
- `BrdPrintColors` (float) → `COLORREF`; тип берётся из `win_d2d_print.h`
  (только объявление, без вызовов D2D).

### 2.7 Потоки и время жизни

- UI-поток: геометрия принтера по умолчанию и замер ячейки,
  `brd_print_layout_create` с хуками прогресса (те же пороги, что в
  WinRT-пути: тост после 300 мс, лог каждые 200 тыс. строк), окно и превью.
  После диалога — приём HDC, сравнение геометрии и, при отличии, пересчёт
  раскладки тем же вызовом (окно показывает «Preparing…»).
- Рабочий поток живёт только на время задания и единолично владеет printer
  HDC и layout (`brd_print`: use-функции — один поток за раз). Пока идёт
  задание, область превью занята прогрессом — второго читателя layout нет.
- Прогресс и итог — только `PostMessage` на атомарно опубликованный HWND;
  никаких `SendMessage` из рабочего потока.
- Отмена: атомарный флаг + `SetAbortProc` (процедура возвращает FALSE — GDI
  прекращает spooling; между страницами флаг проверяет цикл). Поэтому ожидание
  потока ограничено одной страницей.
- Освобождение HDC, DEVMODE и layout — только на UI-потоке и только после
  `WaitForSingleObject(worker)` в teardown окна.
  `win_print_gdi_session_abort()` не ждёт: ставит флаг и посылает окну
  закрытие; join делает `WM_DESTROY`.
- Лог — с маркером потока (паритет с A24).

### 2.8 Direct (CLI)

`win_print_gdi_direct` — сигнатура `win_print_direct`, выполняется
синхронно в вызывающем потоке (headless CLI без окна и message loop, как
сегодня).

- `OpenPrinterW` → `DocumentPropertiesW(DM_OUT_BUFFER)` →
  `CreateDCW(WINSPOOL, printer, NULL, dm)` — та же цепочка, что `printer_dims`
  WinRT-direct.
- Геометрия → `brd_print_layout_create` → `brd_print_resolve_range` → цикл
  задания (та же функция, что в рабочем потоке, без отмены).
- `--out` → `DOCINFO.lpszOutput`; после `EndDoc` файл проверяется через
  `win_file_io` (fs-policy: `GetFileAttributesW` вне владельцев запрещён).
  Код 0 требует непустой файл (Т16). Поведение драйверов различается —
  открытый вопрос 2 handoff, закрывается в приёмке (§6).

### 2.9 Ч/б и emoji

- Ч/б — только `style.monochrome` (решение D5), правило D2D-пути: синтаксис
  не красится (весь текст ink), dim-кластеры остаются dim. Люминанс-палитру
  пробы (`palette.c`) не переносим: иначе Win7 печатала бы иначе, чем Win10+,
  при тех же настройках. `DEVMODE.dmColor` не читаем: цвет/ч-б драйвера — его
  собственная опция (Preferences…), отдельная от палитры приложения.
- Emoji: на этапе рисования non-BMP → `□` U+25A1 (2 клетки), ZWJ/VS16/
  combining не рисуются; ширина кластера в раскладке не меняется, иначе
  поедут колонки. BMP-символы (`✅❌⚠☢`) остаются текстом.

## 3. Файлы

| Файл | Статус | Содержание |
|---|---|---|
| `src/core/brd_print_row.{h,c}` | новый | `brd_print_row_clusters`, `brd_print_apply_span_styles` |
| `src/core/brd_print.{h,c}` | правка | `brd_print_geom_fit` |
| `src/platform/win32/d2d_com/win_d2d_print.{h,cpp}` | правка | painter на core-функции; шов `brd_print_build_row` удалён |
| `src/platform/win32/win_gdi_canvas.{h,c}` | новый | §2.5 |
| `src/platform/win32/win_gdi_page.{h,c}` | новый | §2.6 |
| `src/platform/win32/win_print_gdi.{h,c}` | новый | сеанс, геометрия по умолчанию, `PrintDlgExW`, задание, рабочий поток, direct |
| `src/platform/win32/win_print_gdi_window.c` | новый | окно печати (превью, флажки, прогресс) |
| `src/platform/win32/win_print.c` | новый | диспетчер (§2.2) |
| `src/platform/win32/win_print.{h,cpp}` | правка | `win_print_winrt_*`, комментарий заголовка |
| `CMakeLists.txt` | правка | `bred4_print_gdi_objs`, `win_print.c` в `bred4_print_fe_objs`, тест, policy-гейт |
| `tests/test_print_gdi_win32.c` | новый | §5 |
| `tests/check_print_gdi_policy.cmake` | новый | §5 |
| `tests/test_brd_print.c`, `tests/test_print_win32.c` | правка | кейсы S0 |

Не меняются: `win_main.c`, `win_main_menu.c`, `win_cli`, `win_prefs`,
`res/bred4.rc`. Имена новых модулей условные, стиль — C ABI; GDI-модули
собираются с базовыми дефайнами проекта (`_WIN32_WINNT=0x0601`), без
Win10-дефайнов и без WinRT-заголовков.

Перенос из пробы: `canvas_gdi.c` → `win_gdi_canvas.c`; `page_geom.c` →
`win_gdi_page.c`; `print_job.c` → `win_print_gdi.c` (+ ожидание потока,
которого в пробе нет); `preview.c` → окно. Не переносятся: `painter.c`
(тестовые страницы), `palette.c` (§2.9), `log.c`, `main.c`.

## 4. Срезы

| Срез | Содержание | Состояние после | Гейт |
|---|---|---|---|
| S0 | общее в core (§2.4) | поведение Win10+ не меняется | fast, gate, `test.bat full Asan` (core) |
| S1 | `win_gdi_canvas` + policy-гейт | — | fast |
| S2 | `win_gdi_page` | сверка с D2D на одном документе | fast, gate |
| S3 | диспетчер + `win_print_gdi_direct` | CLI `--print` работает на Win7; меню на Win7 ещё серое — `show`/`available` подключаются в S4 | fast, gate; Win11: `BRED4_PRINT_BACKEND=gdi` + MS Print to PDF |
| S4 | окно печати (вход по Ctrl+P), `PrintDlgExW` по кнопке, пересчёт после смены принтера, `win_print_gdi_show`, abort, документация | Print на Win7 полностью | gate; `gate.bat release` — по указанию |
| S5 | приёмка | — | §6 |

## 5. Тесты

`test_print_gdi_win32` (метки `fast;win32`; без окон, без принтеров, без
фокуса и пользовательских настроек — правила `test_hermetic`):

- `Geom.*` — `win_gdi_geom_from_caps`: offset 0, ненулевой offset,
  отрицательный → 0, `phys <= 0` → `area + 2·off`, landscape, A4/Letter.
- `Geom.Key*` — ключ геометрии до и после диалога: равные caps → задание без
  пересчёта; изменившийся dpi, printable area или ячейка → пересчёт.
- `Sanitize.*` — non-BMP → `□` на 2 клетки; ZWJ/VS16/combining отброшены;
  BMP-символы остаются; сумма клеток строки не меняется.
- `Canvas.*` — memory DC с DIB-секцией: ячейка для заданного `lfHeight`;
  заливки разными цветами (цвет центра каждой) и рамка; `draw_run` — чернила
  внутри клеток, `lpDx` без дрейфа (110 колонок → правая граница ровно
  `110·cell_w`); кэш кистей (одинаковый COLORREF → тот же `HBRUSH` через
  debug-шов); `GetGuiResources(GR_GDIOBJECTS)` до/после цикла
  create/destroy ×N не растёт.
- `Page.*` — страница на memory DC: полосы чернил соответствуют
  `brd_print_row_at`; пустой ряд не рисуется; футер `N / M` у правого края и
  отсутствует при `page_numbers = false`; в mono только ink/dim.
- `Page.CrossCheckD2D` — тот же документ через `brd_print_machine_paint_page`
  + `replay_page` (кейс пропускается, если D2D-машина недоступна, как
  `test_print_win32`): колонки равны (±1), `rows_per_page` (±2), чернильные
  границы страницы — с допуском масштаба.
- `Job.*` — цикл задания на memory DC через шов
  `win_print_gdi_debug_run_job(hdc, …, cancel_after_page)`: отмена после
  страницы 2 → `CANCELED`, страницы 3+ не рисовались, GDI-объекты на
  базовой линии.

core (`test_brd_print`, под ASan): `RowClustersMatchGlyphsBuild`,
`RowClustersApplySpanStyles` (область действия по строке, при перекрытии
побеждает поздний спан), `GeomFit*` (минимум 1, резерв футера).

policy — `print_gdi_policy` (`fast;policy`): в `win_gdi_*.c` и
`win_print_gdi*.c` запрещены `DC_BRUSH`, `SetDCBrushColor`, `DC_PEN`,
`SetDCPenColor`, включения `d2d1`/`windows.ui`, `RoInitialize`, `combase`.
Причина: баг `DC_BRUSH` на memory DC не воспроизводится (цвет разрешается
сразу), источник — единственное место, где его ловить; вторая половина
списка держит бэкенд грузящимся на Win7 без combase и Platform Update.

ctest: +2 записи (тест и policy).

## 6. Приёмка

- **Win11** (Release, `BRED4_PRINT_BACKEND=gdi`): Ctrl+P → окно → Print… →
  Microsoft Print to PDF — текст, подсветка, ч/б, номера, диапазон, отмена на
  длинном задании; диалог открывается на принтере по умолчанию, `nMaxPage`
  равен числу страниц; смена принтера или ориентации в диалоге →
  «Preparing…», `relayout` в логе, отпечаток по новой раскладке; Cancel в
  диалоге возвращает в окно; колонки/строки/число страниц против WinRT-пути
  на том же документе (лог); CLI `--print … --printer "Microsoft Print to
  PDF" --out x.pdf` → exit 0, непустой файл; `flo exit: 0`; `dumpbin
  /imports` — новых Win8+-импортов нет (все добавленные — Win2000+).
- **Win7 VM ×2** (ReleaseStatic; Debug тянет `ucrtbased.dll`): XPS Document
  Writer — стр. 1 открывается в XPS Viewer (в т.ч. emoji-файл → квадратики),
  A4/Letter, landscape, color/mono, диапазон, copies; отмена; 1000 страниц —
  время/память/спул без роста; `flo exit: 0`; лог содержит принтер, dpi,
  геометрию, фактический шрифт, `emoji_boxes`, страницы, итог.
- **Реальные принтеры** (у автора): лазерный и струйный — `PHYSICALOFFSET`,
  рамка внутри листа, поля, цвет/ч-б, 300/600/1200 dpi без дрейфа,
  copies/collate, дуплекс, отмена из очереди, размер спула; смена принтера в
  диалоге — превью и отпечаток по одному принтеру после пересчёта.

Непроверенное в пробе и обязательное здесь: `SetAbortProc` на printer DC в
рабочем потоке, copies на реальных драйверах, `--out` через `lpszOutput`,
1000 страниц, `PD_RETURNDEFAULT` + свой `CreateDCW` на Win7.

## 7. Документация

- `README.md:60`, `.github/workflows/release.yml:96`,
  `.agents/skills/release-windows-tag/SKILL.md:88` — «печать требует Win10
  1803+; на Win7 пункты отключены» → Win7: окно печати и классический
  диалог, без цветных emoji.
- `docs/REQUIREMENTS.md` Т16 — Win7: пункты активны, GDI-бэкенд; «не в v1:
  GDI/EMF как основной путь» → «GDI — только бэкенд Win7».
- `docs/PLAN.md:681, 738`, `docs/ARCHITECTURE.md:1095, 1131` (+ новые
  модули и диспетчер).
- `memo/facts-windows.md` — блок «Печать Win7 (GDI-бэкенд)».
- `docs/keys.md` — без изменений: новых акселераторов нет.

## 8. Решения автора (04.12)

| # | Вопрос | Решение |
|---|---|---|
| D1 | Диспетчер | facade `win_print.c` за прежними именами `win_print_*`; `win_main.c` не меняется |
| D2 | Меню | снят — вытекает из D4: меню без изменений на всех ОС |
| D3 | Порядок Win7-флоу | превью → диалог (пробуем B): «Print» системного диалога сразу печатает |
| D4 | Окно в первой поставке | да; поэтапный мини-диалог не нужен — не торопимся |
| D5 | Ч/б | только `style.monochrome`, без авто-детекта `dmColor` |
| D6 | Dev-override | `BRED4_PRINT_BACKEND=gdi\|winrt` |
| D7 | 32-bit Win7 | backlog: такие системы уже трудно найти |

Отклонённый вариант D3 — диалог → превью: код проще (один HDC на сеанс), но
«Print» системного диалога ничего не печатает, число страниц диалогу
неизвестно, диапазон выбирается до просмотра. К нему можно вернуться по
итогам приёмки.

## 9. Вне объёма

32-bit Win7 (backlog, D7); реальные принтеры (нужен hardware); встроенный
emoji-шрифт и shaping на Win7; зум, двухстраничный и непрерывный превью;
раскладка в рабочем потоке с прогрессом (v1 — UI-поток + тост, как WinRT);
Page Setup и поля (`PageSetupDlg`) — вне продукта; единый painter над Canvas
для D2D+GDI (backlog-рефакторинг); mac на core-хелперах (другая машина);
Win8/8.1 (остаются на WinRT-пути, как сегодня).

## 10. Ловушки

- Не `SetDCBrushColor` + `DC_BRUSH` — страница выходила красной; только
  настоящие кисти.
- Не отправлять non-BMP в GDI на Win7 — XPS Viewer перестаёт открывать
  страницу; только BMP-заглушки.
- Не строить раскладку на natural advance — он различается между ОС и
  машинами; только `lpDx` и измеренная на printer HDC ячейка.
- Не брать метрики ячейки из превью-DC для бумаги; в превью они принудительно
  равны принтерным. Внешний вид глифов в превью — best effort (на Win7 natural
  50 px против принудительных 46).
- После `StartPage` переустанавливать режим фона, выравнивание и шрифт.
- `PD_RETURNDEFAULT` отдаёт только `DEVMODE`/`DEVNAMES`: HDC для замера
  создаём сами и удаляем сразу; номинал A4 @ 600 — только когда принтера нет.
- После диалога сверять геометрию с превьюной: печать по старой раскладке
  после смены принтера даст не те разрывы страниц.
- Явные `DEVMODEW`/`PRINTDLGEXW`/`DOCINFOW`: без `UNICODE` `DEVMODE` — это
  `DEVMODEA`, чтение даёт мусор (факт пробы A).
- Копии — драйверу (`PD_USEDEVMODECOPIESANDCOLLATE`), приложение печатает
  один раз; на реальных драйверах не проверено.
- Не освобождать HDC, DEVMODE и layout, пока рабочий поток не завершён.
- Не включать Print на Win7 по одному WinRT-гейту: маршрут выбирает
  диспетчер.
- GDI-модули не тянут combase, WinRT и Win10-заголовки: бэкенд обязан
  грузиться на Win7 без combase и Platform Update (держит policy-гейт).
- Для Win7 — только Release/ReleaseStatic; Debug-сборка там не запускается.
- FS-проверки `--out` — только через `win_file_io` (fs-policy).
