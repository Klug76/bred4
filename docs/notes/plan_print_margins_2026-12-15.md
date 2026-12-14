# План: пользовательские поля печати (Windows) — настраиваемые отступы внутрь печатной области

Дата: 2026-12-15. Статус: **план; реализация не начата** (указание автора).

Контекст: тестер проверил печать на реальном принтере под Win7 — печать
корректная, но найти, где задать поля, не удалось. Сейчас на Windows полей
как настройки нет вообще: текст начинается от аппаратной (непечатаемой)
зоны драйвера, снизу всегда зарезервирована подвальная полоса. Требования
прямо относят «пользовательские поля/Page Setup» к «не в v1»
(`docs/REQUIREMENTS.md:41`), а физическая приёмка «margins/origin» висит
открытым пунктом (`docs/PLAN.md:1012`). Решение автора 15.12: делать поля
(вариант 2 из обсуждения), Page Setup по-прежнему не вводить.

## 1. Цель и границы

**Цель.** Дать задавать поля печати в миллиметрах — отдельно left/right и
top/bottom — и применять их как отступ внутрь печатной области принтера, не
расширяя её. Поля доступны из окна печати Win7 (с live-превью), из
настроек Windows и из CLI; значение переживает перезапуск.

**В границах.**

- Win7 GDI-бэкенд: окно печати, превью, job, прямой CLI-путь.
- Win10 WinRT flyout: та же геометрия полей (системный UI не даёт числовых
  контролов — значения берутся из настроек/CLI).
- Windows Settings: новая страница Print (единственный UI на Win10).
- `[print]` в settings.ini; CLI `--margin-x-mm`/`--margin-y-mm`.
- Тесты, доки, физическая приёмка.

**Вне границ.**

- Page Setup как контрол, масштаб, выбор лотка, двусторонняя печать —
  остаются в драйверном UI классического диалога.
- mac: там свои `NSPageLayout`/`NSPrintInfo` и системные поля; отдельный
  этап, если понадобится паритет.
- tty: поля уже есть (20/15 мм, ключи `[print] print_margin_*_mm`) — имена
  ключей берём те же, код не трогаем.
- Печать выделения, номера строк.

**Не меняется.** Ядро пагинации (`brd_print_layout_*`, `brd_print_row_*`,
`brd_print_spans`) — только одна чистая функция clamp добавляется рядом с
`brd_print_geom_fit`. Формат вывода, потоковая модель и снапшот-политика
сеанса не затрагиваются.

## 2. Что уже есть и переиспользуется

**GDI-геометрия.** `win_gdi_geom_from_hdc` снимает `PHYSICALWIDTH/HEIGHT`,
`PHYSICALOFFSETX/Y`, `HORZRES/VERTRES` и нормализует их
(`src/platform/win32/win_gdi_page.c:39`, `:12`). `win_gdi_page_setup`
считает `footer_gap = 8 DIP` и сетку `brd_print_geom_fit(area_w, area_h,
cell_w, line_h, footer_gap, tab)` (`win_gdi_page.c:65`); ядро фитит целыми
клетками: `columns = floor(img_w/cell_w)`,
`rows = floor((img_h - line_h - footer_gap)/line_h)`
(`src/core/brd_print.c:316`). Пейнтер рисует от `(0,0)` печатной области:
строка `y = index*line_h`, `x = (cell - row.start_cell)*cell_w`, футер
`N / M` — в `area_w - len*cell_w`, `area_h - line_h`
(`win_gdi_page.c:227`, `:244`). Превью окна отображает печатную область со
сдвигом `off_x/off_y` на белом листе (`win_print_gdi_window.c:137`).

**Смена геометрии.** `win_gdi_page_setup_changed` сравнивает `page` и
`cell` (`win_gdi_page.c:84`); по нему окно пересобирает layout из
замороженного снапшота (`win_print_gdi_window.c:494`, `:554`), а
`PD_RESULT_APPLY` и печать заново меряют setup с DC, возвращённого
`PrintDlgExW` (`:516`, `:567`, `:827`).

**WinRT-геометрия.** `PageDims` (DIP): лист `w/h`, печатная область
`l/t/r/b` из `GetPageDescription` или из DEVMODE
(`src/platform/win32/win_print.cpp:127`, `:305`, `:323`, `:366`). Кэш
layout'ов ключуется по `dims` с квантом 0.01 DIP (`:421`), layout строится
в `build_and_publish` (`:571`). Пейнтер D2D уже работает от `img_l/img_t`, а
футер прижимает к `img_r/img_b` (`src/platform/win32/d2d_com/win_d2d_print.cpp:250`,
`:302`), белая заливка — по всему листу (`:381`).

**Настройки.** `[print]` уже содержит `print_syntax_colors` и
`print_page_numbers`; у машинерии merge/equal/pending есть шесть мест
сравнения полей (`src/platform/win32/win_prefs.c:620`, `:734`, `:886`,
`:933`, `:993`, `:1039`, `:1074`). Значения вне диапазона в prefs
трактуются как default, а не clamp (пример — `win_font_pt_or_default`,
`win_prefs.h:68`).

**CLI.** `WinCliOptions` + правило «print-опции без `--print` — ошибка»
(`src/platform/win32/win_cli.h:23`, `win_cli.c:229`); флаги
регистронезависимы, последний выигрывает (`test_cli_win32.c:420`, `:434`).

**Тесты.** Пиксельные проверки GDI-пейнтера на memory DC
(`tests/test_print_gdi_win32.c:1005`, `:1036`), геометрия setup
(`:768`), core fit (`tests/test_brd_print.c:1257`), prefs
(`tests/test_prefs_win32.c:698`), CLI (`test_cli_win32.c:60`).

**Ограничение сейчас.** Ни одного контрола полей нет: окно Win7 — превью,
навигация, два флажка (`res/bred4.rc:82`); настройки Windows страницы Print
не имеют (только App/Editor/Type).

## 3. Ключевые решения

### 3.1 Семантика: inset внутрь печатной области

Поля — отступ от края печатной области (imageable rect), а не от края
листа: текст начинается в `(inset_x, inset_y)`, текстовая область —
`area_w - 2*inset_x` × `area_h - 2*inset_y`; подвальная полоса `line_h + 8
DIP` резервируется внутри этой области (как сейчас резервируется внутри
печатной). Печать никогда не выходит за imageable rect, поэтому принтер не
обрежет текст и не появится «второй» край.

Ограничение (обе оси, независимо): `0 ≤ inset_x ≤ (area_w - cell_w)/2`,
`0 ≤ inset_y ≤ (area_h - line_h - footer_gap)/2`, чтобы остались хотя бы
одна клетка в ширину и одна строка в высоту. Запрос вне границы не
ошибка — клампится, фактические inset'ы пишутся в лог.

`0/0` — строго текущее поведение: сетка, число страниц и позиции футера
совпадают с сегодняшними (регресс-тест на равенство).

### 3.2 Единицы и хранение

- UI, prefs, CLI — миллиметры, диапазон `0..50` (как tty,
  `TTY_PRINT_MARGIN_MAX_MM`), default `0/0`.
- GDI: `px = floor(mm * dpi / 25.4 + 0.5)` по каждой оси из
  `setup.page.dpi_x/dpi_y`; inset хранится целыми device-единицами.
- WinRT: `dip = mm * 96 / 25.4` (float), inset вычитается из `l/t/r/b`.
- Ключи ровно как у tty: `[print] print_margin_x_mm`,
  `[print] print_margin_y_mm` (x = left/right, y = top/bottom) — один и тот
  же settings.ini читается консистентно на всех платформах, где ключ
  известен.

### 3.3 Один clamp на обе ветки — чистая функция ядра

Рядом с `brd_print_geom_fit` добавляется

```c
typedef struct { double x, y; } BrdPrintInsets;

BrdPrintInsets brd_print_margins_fit(double img_w, double img_h,
                                     double cell_w, double line_h,
                                     double footer_gap,
                                     double margin_x, double margin_y);
```

Возвращает эффективные inset'ы в единицах вызывающего (DIP или px),
NaN/∞ и отрицательные читаются как 0, клампится по правилу 3.1. Дальше обе
ветки зовут существующий `brd_print_geom_fit(img_w - 2*x, img_h - 2*y, ...)`.
Причина: правило «минимум одна клетка/строка» не должно разъехаться между
GDI и WinRT; ядро остаётся unit-agnostic, как и `geom_fit`.

### 3.4 GDI: inset в составе setup и сдвиг пейнтера

- `WinGdiPageSetup` получает `int inset_x, inset_y` (device px);
  `win_gdi_page_setup` получает `WinGdiMargins { int x_mm, y_mm; }`
  (`{0,0}` — `WIN_GDI_MARGINS_NONE`), конвертирует, клампит, строит grid по
  текстовой области и складывает inset в setup.
- `win_print_gdi_setup_from_hdc` получает те же margins (у него есть DC и
  его dpi).
- `win_gdi_page_setup_changed` сравнивает и inset'ы — иначе смена полей не
  пересоберёт layout (окно и прямой путь уже завязаны на этот предикат).
- `win_gdi_page_paint`: `x = inset_x + cell*cell_w`,
  `y = inset_y + index*line_h`; футер — `inset_x + text_w - len*cell_w`,
  `inset_y + text_h - line_h`. Выход за текстовую область невозможен по
  построению сетки.
- Превью окна не меняет маппинг (он в координатах печатной области):
  inset'ы просто сдвигают текст внутри уже нарисованной области. Опционально
  — тонкая рамка текстовой области, чтобы поля были видны явно.

### 3.5 WinRT: поля применяются к PageDims до кэша

`dims = apply_margins(dims)`: `l += ix`, `r -= ix`, `t += iy`, `b -= iy`;
`page_w/page_h` не меняются (лист и белая заливка прежние). Вызов — там,
где dims появляются: `make_document` (`win_print.cpp:987`), `paginate`
(`:1128`, включая A4-fallback `dims_a4()`), прямой путь (`:2238`), после
`dims_from_options`/`printer_dims`. Ключ кэша (`quant_key`) считается уже
от inset-прямоугольника, поэтому смена полей — промах кэша и честный
relayout; пейнтеру ничего менять не нужно: body/footer уже идут от
`img_l/img_t/img_r/img_b`.

Маргины фиксируются в `PrintJobContext` при открытии сеанса (как стиль):
flyout их не редактирует.

### 3.6 Публичный API: `WinPrintParams` вместо роста списка аргументов

Сейчас шоу-функция уже принимает 8 аргументов, добавляются ещё поля и
второй callback. Вводится общий пакет:

```c
typedef struct { int32_t x_mm, y_mm; } WinPrintMargins;

typedef struct {
    BrdPrintColors colors;
    BrdPrintStyle  style;
    float          font_px;
    WinPrintMargins margins;
} WinPrintParams;

typedef void (*WinPrintChangedFn)(void *ud, const BrdPrintStyle *style,
                                  const WinPrintMargins *margins);
```

`win_print_show/direct`, `win_print_winrt_show/direct`,
`win_print_gdi_show/direct` принимают `const WinPrintParams *` и
`WinPrintChangedFn`; старый `style_changed` заменяется общим (WinRT поля не
меняет — callback несёт текущие значения). Это убирает дублирование
`colors/style/font_px` в четырёх сигнатурах и даёт одно место для будущих
опций. Альтернатива при желании меньшего дифа — добавить два аргумента в
существующие сигнатуры; не рекомендуется.

### 3.7 UI: где поля задаются

- **Окно печати Win7 (главный UI).** Два поля `L/R` и `T/B` (мм, 0..50) в
  свободном месте нижнего левого угла (сейчас занят только ряд навигации,
  `y≈381`, `x 9..191`; геометрия диалога проверяется скриншотом, при
  необходимости высота растёт с 400 до ~412). Применение по `EN_KILLFOCUS`
  и Enter, не по каждой цифре: пересборка идёт из замороженного снапшота и
  может быть дорогой (тост «preparing the layout» уже есть). После
  успешного применения — `margins_changed` для персиста. Во время job поля
  недоступны (как флажки). После relayout страница сбрасывается на 1
  (существующее поведение `apply_setup`).
- **Settings → Print (Windows).** Новая страница с теми же двумя
  значениями — единственный способ задать поля на Win10 и паритет с tty.
  Валидация 0..50, значения вне диапазона из файла → default (политика
  prefs), ввод в UI — clamp.
- **WinRT flyout accessory** не трогаем: числовых полей в системном UI нет.
- **CLI:** `--margin-x-mm N`, `--margin-y-mm N` (0..50). Без флагов —
  значения из prefs (как style-флаги tri-state); флаги только с `--print`
  (print-опции без `--print` — ошибка), последний выигрывает,
  регистронезависимо. Невалидное значение — новый
  `WIN_CLI_ISSUE_BAD_MARGIN`, exit 1 (паритет с tty «bad margin»).

### 3.8 Валидация и наблюдаемость

- Запрос полей никогда не делает печать невозможной: кламп, лог
  `print: margins x=%d y=%d mm, insets %dx%d px, text area %dx%d`.
- prefs: значения вне 0..50 → default `0/0` (как `font_pt`), не clamp.
- Логи сеанса уже печатают area/cell — дополняются inset'ами, чтобы
  физическая приёмка читалась из `bred4_dbg.log`.

## 4. Файлы

| Файл | Что меняется |
|---|---|
| `src/core/brd_print.h`, `.c` | `BrdPrintInsets`, `brd_print_margins_fit` |
| `src/platform/win32/win_gdi_page.h`, `.c` | `WinGdiMargins`, inset в setup, paint, `setup_changed` |
| `src/platform/win32/win_print_gdi.h`, `.c` | margins в `setup_from_hdc`, прямой путь |
| `src/platform/win32/win_print_gdi_window.c` | margins в сеансе, поля UI, relayout, персист |
| `src/platform/win32/win_print.h`, `win_print.c`, `win_print.cpp` | `WinPrintParams`/`WinPrintMargins`, dims inset |
| `src/platform/win32/win_prefs.h`, `.c` | два ключа `[print]`, merge/equal/pending |
| `src/platform/win32/win_dlg_settings.h`, `.c` | страница Print |
| `src/platform/win32/win_cli.h`, `.c` | два флага + `BAD_MARGIN` |
| `src/platform/win32/win_main.c` | сборка `WinPrintParams`, персист полей |
| `res/bred4.rc`, `res/dlg_ids.h` | поля в `IDD_PRINT`, `IDD_SETTINGS_PRINT` |
| `tests/test_brd_print.c` | clamp-тесты |
| `tests/test_print_gdi_win32.c` | setup/changed/painter с полями |
| `tests/test_print_win32.c` | отрисовка при inset imageable rect |
| `tests/test_prefs_win32.c` | roundtrip/валидация/merge, контролы страницы |
| `tests/test_cli_win32.c` | флаги, диапазон, print-only |
| `docs/REQUIREMENTS.md`, `docs/ARCHITECTURE.md`, `docs/PLAN.md` | требования/архитектура/этап |

## 5. Этапы и гейты

Правило: каждый этап заканчивается коммитом; gate — как указано. Release
не собирается без указания автора.

### P1 — чистая кламп-функция ядра + тесты

`brd_print_margins_fit` с контрактом 3.3; тесты в `test_brd_print.c`:
нули = текущий fit; типичные поля уменьшают columns/rows; гигантские поля
клампятся до одной клетки/строки; отрицательные/NaN → 0; футер-полоса
учитывается в y-клампе; дробные единицы. Гейт: `build.bat Debug`,
`test.bat core`.

### P2 — GDI: геометрия и пейнтер

`WinGdiMargins`, inset в setup, `setup_changed`, painter; все вызывающие
пока передают `{0,0}` (поведение не меняется). Тесты: расширение `Geom`
(`test_print_gdi_win32.c:768`) и `Page` (`:1005`, `:1036`) — позиции строк,
футера и границ текстовой области на DIB; `KeyChangedByMargins`. Гейт:
`test.bat win32`.

### P3 — WinRT: inset PageDims

`apply_margins` в трёх точках, margins в контексте (пока `{0,0}` из
wiring); тест отрисовки страницы с inset-прямоугольником: body от
`img_l/img_t`, футер прижат к `img_r/img_b`. Гейт: `test.bat win32`.

### P4 — персист, API, win_main, CLI

Ключи `[print]` во всех шести местах prefs (parse/serialize/equal/changed/
merge/pending) + тесты roundtrip, invalid→default, «чужой инстанс не
перетирает»; рефактор сигнатур на `WinPrintParams` + обновление стабов
бэкендов в тестах; `win_main` собирает пакет из prefs и персистит по
callback; CLI-флаги и `BAD_MARGIN` + тесты. Поля уже реально доходят до
обеих веток (default 0/0 — поведение прежнее). Гейт: `test.bat full`
Debug.

### P5 — окно печати Win7

Поля `L/R`/`T/B` в `IDD_PRINT`, применение по kill focus/Enter, relayout
из снапшота, персист через callback, блокировка во время job, лог
эффективных inset'ов; чистая функция разбора/клампа текста полей (тест без
окна). Опционально — рамка текстовой области в превью. Ручная проверка: в
Win7-окружении тестера/автора открыть окно, поменять поля, увидеть
пересчёт страниц и совпадение печати с превью. Гейт: `test.bat full`.

### P6 — Settings → Print (Windows)

Страница `IDD_SETTINGS_PRINT`, подключение в `win_dlg_settings.c`
(4-я вкладка), сбор/валидация значений, тест контролов по образцу
`DialogIndentControlsCollect` (`tests/test_prefs_win32.c:441`). Гейт:
`test.bat full`.

### P7 — доки и физическая приёмка

Обновить `REQUIREMENTS.md` T16 (поля — в продукте, Page Setup — по-прежнему
нет; default 0/0), `ARCHITECTURE.md` (геометрия с inset, ключи, флаги),
`PLAN.md` (этап/бэклог). Прогнать `gate.bat`. Физическая приёмка на
принтере Win7 — за тестером (закрывает пункт Q10 «margins/origin»).

## 6. Тесты (конкретика)

- **Core** (`fast;core`): `PrintMargins.ZeroKeepsTheFit`,
  `ClampsToOneCellAndRow`, `ReservesTheFooterInside`,
  `NonFiniteReadsAsZero`, `FractionalUnitsRoundDown`.
- **GDI** (`fast;win32`): `Geom.SetupAppliesMargins` (columns/rows по
  текстовой области, inset в setup), `Geom.MarginsClampToOneCell`,
  `Geom.KeyChangedByMargins`, `Page.margins_shift_the_body_and_footer`
  (первый ink — в `[inset_x, inset_x+cell_w)`, первый ряд — от
  `inset_y`, футер — `x1 ≈ area_w - inset_x`, полоса заканчивается на
  `area_h - inset_y`), `Page.zero_margins_match_the_old_picture`
  (попиксельное равенство с прежним setup).
- **WinRT** (`fast;win32`): `print.margins_footer_follows_img_rect` —
  страница с inset `img_l/t/r/b`: body от `img_t`, футер прижат к `img_r`,
  полоса — к `img_b`.
- **Prefs** (`fast;win32`): `PrintMarginsRoundTrip`,
  `InvalidMarginsFallBackToDefault` (‐1, 51, мусор),
  `MarginChangeSurvivesAnotherInstanceField`, расширение
  `PrintStyleRoundTrip`; `DialogPrintControlsCollect`.
- **CLI** (`fast;win32`): `MarginFlags` (значения, default, last-wins,
  регистр), `BadMargins` (51, −1, текст → exit 1), `MarginsWithoutPrint`
  (print-only правило).
- Гигиена: всё без окон и принтеров, на memory DC и tmp-ini, без чтения
  пользовательских настроек — новые тесты обязаны проходить `test_hermetic`.

## 7. Ручная приёмка

1. **Win7 + реальный принтер (тестер).** `0/0` — страница идентична
   предыдущей сборке. `20/15` — текст заметно отступает от края, футер `N /
   M` стоит в правом нижнем углу текстовой области; превью = отпечаток.
   `50/50` — клампится, печать не падает, в логе эффективные inset'ы.
   Перезапуск — значения сохранились; отмена job не изменилась.
2. **Win10 + MS Print to PDF.** Поля из Settings применяются в flyout и в
   `--print --out`: в PDF текст сдвинут на `mm + аппаратное поле`, число
   страниц совпадает с превью.
3. **CLI.** `--print f --printer "…" --out p.pdf --margin-x-mm 20
   --margin-y-mm 15` → exit 0; `51` → exit 1; флаг без `--print` → exit 1.
4. **Регрессия.** Полный Debug-набор и `gate.bat`; Asan — отдельным
   прогоном (`build.bat DebugAsan`, `test.bat full Asan`), известный флейк
   `sample_minified_h_scroll_frames` не считается регрессом.

## 8. Риски и ловушки

- **Забыть inset в `setup_changed`** — превью и layout не пересоберутся,
  печать уйдёт по старым полям.
- **Округление и кламп в разных единицах** — GDI клампит и округляет в
  целых px (иначе текстовая область может стать уже клетки); WinRT — во
  float DIP. Общее правило живёт в `brd_print_margins_fit`, но конверсия
  mm→единицы остаётся в бэкенде.
- **Windows-драйвер меняет dpi/область в PrintDlgEx** — поля применяются
  после повторного измерения DC (`setup_from_hdc`), не к старым caps.
- **WinRT: inset после `quant_key`** — кэш сочтёт геометрию прежней; места
  правки перечислены в 3.5, все до ключа.
- **Prefs merge** — пропуск любого из шести мест сравнения даст «чужой
  инстанс перетёр поля»; тест на это обязателен.
- **Подвальная полоса резервируется всегда** — при больших `T/B` внизу
  может остаться одна строка; это допустимо, но должно быть видно в логе.
- **Превью Win7** — маппинг остаётся в координатах печатной области; если
  попытаться «сжать лист», поедет аппаратный отступ.
- **Не расширять imageable rect** — поля только внутрь, иначе принтер
  обрежет край.
- **UI-поля и relayout по каждой цифре** — дорогая пересборка на больших
  документах; применять по kill focus/Enter.

## 9. Открытые вопросы (рекомендации)

1. **Default полей** — рекомендую `0/0`: сохраняет сегодняшнюю пагинацию и
   вид отпечатка (тестер оценил печать как хорошую); `20/15` как tty
   изменит число страниц у всех. Значение всегда видно в UI и правится
   одним полем.
2. **Settings → Print на Windows** — рекомендую да (единственный UI на
   Win10); если нужен минимальный диф — можно отложить, оставив окно Win7
   и CLI.
3. **Форма API** — рекомендую `WinPrintParams` (3.6); альтернатива — два
   новых аргумента.
4. **mac-паритет** — вне этого этапа; при необходимости отдельный план,
   чтобы не конфликтовать с `NSPageLayout`.

## 10. Критерий готовности

- Ответ тестеру на вопрос «где задать поля»: Settings → Print, окно печати
  Win7 (live-превью) и CLI; диапазон 0..50 мм, default 0/0; Page Setup
  по-прежнему отсутствует как отдельный контрол.
- Тесты зелёные на всех затронутых целях, `gate.bat` пройден.
- Физическая приёмка Win7 (в т.ч. пункт «margins/origin»), сверка PDF на
  Win10, доки и `memo/` обновлены.
