# План: пользовательские поля печати (Windows) — отступы внутрь печатной области

Дата: 2026-12-15. Версия: **v3** — уточнена решениями автора 15.12 (default
`20/15`, страница Settings → Print обязательна, API `WinPrintParams`,
семантика «аппаратное поле + заданное») и двумя аудитами:
`docs/notes/audit_plan_print_margins_2026-12-15.md` (полный) и
`docs/notes/audit_plan_print_margins_2026-12-15_2.md` (дельта по семантике).
Статус: **реализовано 15.12 (P1–P7, gate 76/76 + 6/6 perf)**; остались
физическая приёмка Win7 за тестером и локальная GUI-проверка по разрешению
автора.

Контекст: тестер проверил печать на реальном принтере под Win7 — печать
корректная, но найти, где задать поля, не удалось. Сейчас на Windows полей
как настройки нет вообще: текст начинается от аппаратной (непечатаемой)
зоны драйвера, снизу всегда зарезервирована подвальная полоса. Требования
относят «пользовательские поля/Page Setup» к «не в v1»
(`docs/REQUIREMENTS.md:41`), физическая приёмка «margins/origin» открыта
(`docs/PLAN.md:1012`). Решение автора: делать поля, Page Setup не вводить.

## 1. Цель и границы

**Цель.** Задавать поля печати в миллиметрах — отдельно left/right и
top/bottom (`0..50`, default `20/15`) — и применять их отступом внутрь
печатной области принтера, не расширяя её. Поля отсчитываются от края
печатной области: на бумаге к ним добавляется аппаратное (непечатаемое)
поле драйвера — так решено 15.12; уменьшить можно вплоть до 0, ближе
аппаратного края печатать нельзя. Поля доступны из окна печати Win7
(превью пересчитывается по подтверждению значения), из Settings → Print и
из CLI; значение переживает перезапуск.

**В границах.**

- Win7 GDI-бэкенд: окно печати, превью, job, прямой CLI-путь.
- Win10 WinRT flyout: та же геометрия полей (числовых контролов в системном
  UI нет — значения берутся из настроек/CLI).
- Windows Settings: страница Print — **обязательный** этап, не опция.
- `[print]` в settings.ini; CLI `--margin-x-mm`/`--margin-y-mm`.
- Тесты, доки, харнес приёмки, физическая проверка.

**Вне границ.**

- Page Setup как контрол, масштаб, лоток, двусторонняя печать — остаются в
  драйверном UI классического диалога.
- mac: свои `NSPageLayout`/`NSPrintInfo` и системные поля; отдельный этап.
- tty: поля уже есть (`20/15` мм, ключи `[print] print_margin_*_mm`) — код
  не трогаем, имена ключей берём те же.
- Печать выделения, номера строк.

**Не меняется.** Ядро пагинации (`brd_print_layout_*`, `brd_print_row_*`,
`brd_print_spans`) — только одна чистая функция клампа рядом с
`brd_print_geom_fit`. Снапшот-политика «контент замораживается при
открытии» сохраняется: поля — геометрическая опция, меняющая layout из
того же замороженного клона, а не правка документа.

## 2. Что уже есть и переиспользуется

**GDI-геометрия.** `win_gdi_geom_from_caps/hdc` нормализует dpi, лист,
аппаратный отступ и печатную область (`src/platform/win32/win_gdi_page.c:12`,
`:39`). `win_gdi_page_setup` считает `footer_gap = 8 DIP` и сетку
`brd_print_geom_fit(area_w, area_h, cell_w, line_h, footer_gap, tab)`
(`:65`); ядро фитит целыми клетками, `fit_cells` принудительно даёт минимум
1 (`src/core/brd_print.c:308`, `:316`). Пейнтер рисует от `(0,0)` печатной
области: строка `y = index*line_h`, `x = cell*cell_w` (`:227`), футер
`N / M` — `x = area_w - len*cell_w` (с клампом в 0), `y = area_h - line_h`
(`:256-258`).

**Смена геометрии.** `win_gdi_page_setup_changed` сравнивает только `page`
и `cell` (`win_gdi_page.c:84`); по нему окно пересобирает layout из
снапшота (`win_print_gdi_window.c:494`), а `PD_RESULT_APPLY` и печать
заново меряют setup с DC, возвращённого `PrintDlgExW` (`:516`, `:567`,
`:827`). Job копирует setup по значению (`:383`).

**Превью.** Рисует белый лист `phys_w×phys_h` и печатную область со
сдвигом `off_x/off_y`, маппинг — в координатах печатной области
(`win_print_gdi_window.c:137-177`).

**Номинальный fallback.** Когда принтера нет, `measure_default` берёт
`win_gdi_geom_default()` (A4, 600 dpi, `win_gdi_page.c:54`), а ячейку меряет
на `CreateCompatibleDC(NULL)` (96 dpi) без опций dpi
(`win_print_gdi_window.c:921-937`, `win_gdi_canvas.c:26-45`, `:100-135`).
Это существующее рассогласование единиц; с полями по умолчанию оно станет
заметнее — чинится в P2 (масштаб ячейки под dpi номинальной страницы).

**WinRT-геометрия.** `PageDims` (DIP): лист `w/h`, область `l/t/r/b`
(`win_print.cpp:127`), источники — `dims_a4` (`:291`), `dims_from_desc`
(`:305`), `dims_from_options` (`:323`), `printer_dims` (`:366`); ключ кэша
`quant_key` — 0.01 DIP (`:421`), сборка layout — `build_and_publish`
(`:571`), кэш/вход — `ensure_layout` (`:631`). Точки сборки layout: начальная
`build_and_publish(ctx, dims_a4())` (`:1999`), `MakeDocument` (`:995`),
`Paginate` (`:1136`), прямой путь (`:2243`). Пейнтер D2D уже работает от
`img_l/img_t`, футер прижат к `img_r/img_b` (`win_d2d_print.cpp:250`,
`:302`), белая заливка — по листу (`:381`).

**Настройки.** `[print]`: defaults (`win_prefs.c:77`), parse (`:618`),
serialize (`:734`), equality (`:874`, `:920`), merge в `save_mask`
(`:992`, поле `print_*` пишется только под битом `PREF_PRINT`), pending во
`win_prefs_flush` (`:1039`, `:1074`), нормализация в `win_prefs_set`
(`:1015`). Вне диапазона — default, не clamp (`win_font_pt_or_default`,
`win_prefs.h:68`).

**CLI.** `memset` + явные `-1` для tri-state (`win_cli.c:118-124`),
print-context и правило «print-опции без `--print` — ошибка» (`:229`),
флаги регистронезависимы, last-wins (`test_cli_win32.c:420`, `:434`),
`take_value` отвергает значение, начинающееся с `-` (`win_cli.c:30`).

**Окно печати.** `IDD_PRINT` 388×400: превью до `y=355`, ряд навигации
`y=362..378`, флажки `x=196..294`, Print/Close `x=294..381`; свободна
полоса `x 9..190`, `y 381..395` (`res/bred4.rc:82-99`). Перехват
Home/End/PgUp/PgDn в `win_print_gdi_dialog_message` исключает только
`IDC_PRINT_PAGE` (`win_print_gdi_window.c:1071`), Enter уходит в дефолтную
кнопку IDOK (`:781`).

**Settings.** Ровно три страницы: `HWND pages[3]`
(`win_dlg_settings.c:23`), `place_pages`/`show_page` с `i < 3` (`:213`,
`:225`), имена General/Editor + «Current type» (`:231`), clamp
`page > WIN_SETTINGS_PAGE_TYPE` (`:494`), TCN_SELCHANGE (`:511`). Тестовая
цель не линкует `res/bred4.rc`; тесты строят контролы вручную и зовут шов
`win_dlg_settings_test_collect_indent` (`test_prefs_win32.c:441`).

**Тесты.** Пиксельные проверки GDI-пейнтера на memory DC
(`test_print_gdi_win32.c:1005`, `:1036`), геометрия setup (`:768`), core
fit (`test_brd_print.c:1257`), D2D paint (`test_print_win32.c:201`), prefs
(`test_prefs_win32.c:698`), CLI (`test_cli_win32.c:60`).
`test_hermetic` запрещает фокус/буфер обмена/часы в тестах.

## 3. Ключевые решения

### 3.1 Семантика: inset внутрь печатной области

Поля — отступ от края печатной области (imageable rect): текст начинается в
`(inset_x, inset_y)`, текстовая область `text_w = area_w - 2*inset_x`,
`text_h = area_h - 2*inset_y`; подвальная полоса `line_h + footer_gap`
резервируется внутри этой области.

**Отсчёт — от края печатной области (решение автора 15.12).** Эффективное
поле на бумаге = аппаратное поле драйвера + заданное значение; вычитания
аппаратного отступа нет. `0` — вплотную к аппаратному краю, «как раньше»;
ближе нельзя. На PDF-принтере, где аппаратное поле близко к нулю, заданное
и есть видимое поле листа. В лог сеанса пишутся и аппаратные offsets, и
эффективные inset'ы, чтобы приёмка не путала эти два числа.

Границы (обе оси независимо, чтобы строка тела и подвальная полоса **не
перекрывались**):

- `0 ≤ inset_x ≤ max(0, (area_w - cell_w)/2)`;
- `0 ≤ inset_y ≤ max(0, (area_h - 2*line_h - footer_gap)/2)` — именно
  `2*line_h`: тело занимает `rows*line_h` сверху, полоса — последний
  `line_h`, а `footer_gap` — зазор между последней строкой тела и полосой.

Запрос вне границы не ошибка — клампится; эффективные inset'ы логируются.
Если сама печатная область не вмещает строку тела и полосу
(`area_w < cell_w` или `area_h < 2*line_h + footer_gap`), inset'ы = 0,
геометрия остаётся прежней (существующее `fit_cells` даёт минимум 1, и
текст может выйти за область — это унаследованное поведение дегенеративных
носителей, оно документируется, а не маскируется).

`0/0` — текущее поведение (сетка, число страниц и позиции футера совпадают
с прежними; регресс-тест), кроме двух осознанных изменений: политика
футера шире текстовой области (F6, «не рисуем») и единицы ячейки в
fallback'е без принтера (F17). Default — `20/15`, поэтому «как раньше» —
это явное `0/0`, а не отсутствие ключей.

### 3.2 Единицы и хранение

- UI, prefs, CLI — целые миллиметры, `0..50` (как tty,
  `TTY_PRINT_MARGIN_MAX_MM`), default `20/15` (`tty_print.c:61`,
  `tty_app.c:149`). Для Windows это осознанная смена поведения: печать по
  умолчанию перестаёт прижиматься к аппаратному краю. Паритет с tty — по
  значению настройки и именам ключей, не по абсолютной геометрии листа:
  tty отсчитывает поля от края PDF-страницы, Windows — от края печатной
  области, поэтому на принтере с аппаратным полем эффективное поле на
  бумаге больше заданного на это поле (см. 3.1).
- GDI: `px = floor(mm * dpi / 25.4 + 0.5)` по каждой оси из
  `setup.page.dpi_x/dpi_y`; inset хранится целыми device-единицами.
- WinRT: `dip = mm * 96 / 25.4` (float); inset вычитается из `l/t/r/b`.
- Ключи ровно как у tty: `[print] print_margin_x_mm`,
  `[print] print_margin_y_mm` (x = left/right, y = top/bottom). Имена
  совпадают, но каждый писатель переписывает только свои известные ключи:
  Windows-сериализатор не сохраняет tty-only ключи (`print_paper` и др.),
  и наоборот. Для одной машины/платформы это не конфликт; формулировку «один
  и тот же файл читается консистентно» в доках не раздувать.

### 3.3 Один кламп на обе ветки — чистая функция ядра

Рядом с `brd_print_geom_fit`:

```c
typedef struct { double x, y; } BrdPrintInsets;

BrdPrintInsets brd_print_margins_fit(double img_w, double img_h,
                                     double cell_w, double line_h,
                                     double footer_gap,
                                     double margin_x, double margin_y);
```

Контракт: отрицательные, NaN и ∞ поля читаются как 0; границы — по 3.1 с
`max(0, …)`; результат в единицах вызывающего, без внутреннего округления
(округление — забота бэкенда). Непригодные входы (`cell_w <= 0`,
`line_h <= 0`, `footer_gap < 0`, нефинитные `img_w/img_h`) дают `{0,0}`.
Вызывающий считает `text_w/text_h` и зовёт `brd_print_geom_fit`. Причина
выноса: правило «не перекрывать строку и полосу» не должно разъехаться
между GDI и WinRT; ядро остаётся unit-agnostic.

### 3.4 GDI: inset в setup и сдвиг пейнтера

- `WinGdiPageSetup` получает `int inset_x, inset_y` (device px);
  `win_gdi_page_setup` получает `WinGdiMargins { int x_mm, y_mm; }`
  (`{0,0}` — `WIN_GDI_MARGINS_NONE`), конвертирует, клампит через
  `brd_print_margins_fit` (в целых px), строит grid по текстовой области и
  складывает inset в setup.
- `win_print_gdi_setup_from_hdc` получает те же margins (у него есть DC и
  его dpi).
- `win_gdi_page_setup_changed` сравнивает `page`, `cell` **и inset'ы** —
  иначе смена полей не пересоберёт layout. Комментарии в
  `win_gdi_page.h:52-63` обновляются: расхождение inset'ов приходит от
  пользователя, а не от принтера; `tab_size` по-прежнему не сравнивается.
- `win_gdi_page_paint`: `x = inset_x + cell*cell_w`,
  `y = inset_y + index*line_h`; футер — `inset_x + text_w - len*cell_w`,
  `inset_y + text_h - line_h`.
- **Футер шире области:** если `len*cell_w > text_w`, футер не рисуется
  (обрезанный `N / M` хуже отсутствия); WARN логируется один раз на
  painter (preview- и job-painter'ы раздельные). Тест: узкая область или
  многозначный номер.
- Превью не меняет маппинг (он в координатах печатной области); опционально
  — тонкая рамка текстовой области.
- **Fallback без принтера:** ячейку в `measure_default` мерить в единицах
  номинальной страницы — передать canvas опции
  `{ geom.dpi_x, geom.dpi_y }` вместо dpi memory-DC (иначе 20 мм полей при
  600-dpi листе и 96-dpi ячейке дают бессмысленную сетку). Небольшая
  правка существующего рассогласования, помечается в логе как fallback.

### 3.5 WinRT: поля применяются в единственной точке сборки layout

Margins фиксируются в `PrintJobContext` при открытии сеанса. Применение —
**в `ensure_layout`**, до `quant_key`: `dims` инсетятся через
`brd_print_margins_fit` (те же правила/кламп, DIP), `page_w/page_h` не
меняются. Начальная сборка (`win_print.cpp:1999`) и прямой путь (`:2243`)
переводятся с `build_and_publish(ctx, dims_a4()/dims)` на
`ensure_layout(ctx, …)`, чтобы все четыре точки шли через один шов;
`build_and_publish` остаётся сырым (без полей). `dims_a4()` **не** трогаем —
иначе двойное применение в fallback'ах. Ключ кэша считается от
инсетнутого прямоугольника, поэтому смена геометрии — промах кэша; при
полях, зафиксированных на сеанс, кэш стабилен. Для применения inset'ов
D2D-пейнтеру правок не нужно; единственная правка пейнтера — проверка
влезания футера: если `n*cell_w > img_r - img_l`, футер не рисуется
(WARN один раз на machine).

### 3.6 Публичный API: `WinPrintParams`

Типы в `win_print.h` (C-совместимые POD); `win_print_gdi.h` включает
`win_print.h` (сейчас не включает).

```c
typedef struct { int32_t x_mm, y_mm; } WinPrintMargins;

typedef struct {
    BrdPrintColors  colors;
    BrdPrintStyle   style;
    float           font_px;
    WinPrintMargins margins;
} WinPrintParams;

/* margins == NULL: изменился только стиль (WinRT при teardown всегда
 * передаёт NULL); указатели валидны только на время вызова. */
typedef void (*WinPrintChangedFn)(void *ud, const BrdPrintStyle *style,
                                  const WinPrintMargins *margins);
```

`win_print_show`, `win_print_winrt_show`, `win_print_gdi_show` —
`(…, const WinPrintParams *params, WinPrintChangedFn changed, void *ud)`.
`win_print_direct`, `win_print_winrt_direct`, `win_print_gdi_direct` —
только `params` (headless-заданию нечего менять; callback не нужен).
WinRT при teardown зовёт callback с `margins == NULL`; win_main персистит
стиль всегда, поля — только при не-NULL. Решение автора: `WinPrintParams`
принято, вариант «+2 аргумента» отклонён.

### 3.7 UI: где поля задаются

**Окно печати Win7 (главный UI).**

- Поля `L/R` и `T/B` (мм, 0..50) в свободной полосе `x 9..190`, `y 381..395`
  `IDD_PRINT`; компактная раскладка: `LTEXT "Margins (mm):"` + `L/R` +
  `EDITTEXT` + `T/B` + `EDITTEXT`; высоту диалога не менять, если
  помещается; точные координаты — в PR с скриншотом. Единицы в окне есть
  (`mm`), полное пояснение «отсчёт от печатной области» — в Settings и
  доках, а эффективные числа видны в логе.
- Начальные значения — из prefs (`20/15`), выставляются в `WM_INITDIALOG`
  под `ui_quiet` (иначе `EN_CHANGE` приходит до `s->dlg`). `update_ui`
  новые поля только `EnableWindow`, значение не перезаписывает (чтобы не
  потерять набранное при навигации по страницам).
- Применение — по `EN_KILLFOCUS` и Enter, не по каждой цифре: пересборка
  идёт из снапшота и может быть дорогой (тост уже есть). Пустое/невалидное
  значение — откат к текущему, вне диапазона — кламп в 0..50; пересчёт
  setup — от уже измеренной `s->setup.page` и `s->setup.cell`, без DC.
  Персистится **запрошенное** (после клампа 0..50) значение; в лог —
  эффективные inset'ы.
- **Enter**: `IsDialogMessageW` отдаёт Enter дефолтной кнопке (IDOK →
  print dialog), поэтому `win_print_gdi_dialog_message` перехватывает
  `VK_RETURN`, когда фокус на поле полей, и применяет значение; перехват
  Home/End/PgUp/PgDn расширяется хелпером «это edit-контрол» на оба новых
  поля (иначе они листают превью вместо каретки).
- Во время job поля недоступны; обработчики проверяют `s->closing` и
  `s->in_dialog`. После relayout страница сбрасывается на 1 (существующее
  поведение `apply_setup`).

**Settings → Print (Windows).** Страница только с полями (тумблеры
syntax/page numbers остаются в окне печати и flyout-аксессуаре) —
единственный UI на Win10 и паритет с tty. Точная обвязка: `pages[4]`,
`WIN_SETTINGS_PAGE_PRINT = 3` (после TYPE), `names[]` для General/Editor,
вставка «Current type» и «Print» по индексам, все циклы `i < 4`
(`place_pages`, `show_page`, create-цикл), clamp начальной страницы,
диапазон TCN_SELCHANGE, create/init/collect/place, `IDD_SETTINGS_PRINT` и
`IDC_SETTINGS_PRINT_MARGIN_X/Y` в `res/dlg_ids.h`. Сбор значений — шов
`win_dlg_settings_test_collect_print` (тестовая цель не линкует ресурсы,
контролы создаются вручную, как в `DialogIndentControlsCollect`).
Валидация: 0..50, пустое — прежнее значение; из файла вне диапазона —
default `20/15`. Под полями — статическая строка-подсказка: поля
отсчитываются от края печатной области, аппаратное поле принтера
добавляется на бумаге; `0` — вплотную к аппаратному краю.

**WinRT flyout accessory** не трогаем: числовых полей в системном UI нет.

**CLI.** `--margin-x-mm N`, `--margin-y-mm N` (`0..50`). В `WinCliOptions`
— sentinel `-1` у обоих (не `0`: 0 — валидное значение), без флагов —
значения из prefs. Флаги добавляются в `print_ctx` и `first_print_opt`
(иначе `--margin-x-mm` без `--print` молча принимается); only-with-`--print`
— fatal `OPTION_WITHOUT_PRINT`; невалидное число — новый
`WIN_CLI_ISSUE_BAD_MARGIN` + case в `cli_log_issue`; `-1` отвергается
`take_value` как `MISSING_VALUE` (задокументировано тестом); last-wins,
регистронезависимо.

### 3.8 Валидация и наблюдаемость

- Запрос полей не делает печать невозможной: кламп, лог
  `print: gdi: margins x=%d y=%d mm, dpi %dx%d, hw l=%.1f t=%.1f r=%.1f
  b=%.1f mm, insets %dx%d px, text area %dx%d` — аппаратные поля всех
  четырёх сторон в мм и пикселях, чтобы приёмка сверяла с линейкой;
  правый/нижний считаются из `phys - off - area`, при синтезированном
  листе (нет `PHYSICALWIDTH/HEIGHT`) помечаются как производные. WinRT
  логирует то же в DIP по **до-inset** `l/t/r/b` (после `ensure_layout`
  они уже содержат inset — иначе двойной счёт) и текстовую область
  `(r-l-2ix) x (b-t-2iy)`.
- prefs: значения вне 0..50 → default `20/15` (как `font_pt`), по каждому
  полю отдельно (невалидный x не сбрасывает валидный y); нормализация в
  `win_prefs_set` и в `save_mask`.
- **Merge:** поля идут под отдельным битом `PREF_PRINT_MARGIN`, а не под
  `PREF_PRINT`: сейчас `save_mask` под `PREF_PRINT` безусловно пишет оба
  булевых поля из `g_current` (`win_prefs.c:992`), и добавление полей туда
  же даст «инстанс, поменявший только цвета, перетирает чужие поля». Бит
  ставится при расхождении любого из двух полей в `win_prefs_set` и
  `win_prefs_flush`; `save_mask` пишет только свои поля.
- Дополнительные точки prefs: defaults (`:77`), parse (`:618`),
  serialize (`:734`), equality (`:874`, `:920`) — всего семь мест плюс
  нормализация.

## 4. Файлы

| Файл | Что меняется |
|---|---|
| `src/core/brd_print.h`, `.c` | `BrdPrintInsets`, `brd_print_margins_fit` |
| `src/platform/win32/win_gdi_page.h`, `.c` | `WinGdiMargins`, inset в setup/paint/`setup_changed`, разбор текста полей, fallback-ячейка в единицах страницы |
| `src/platform/win32/win_print_gdi.h`, `.c` | params, margins в `setup_from_hdc`, прямой путь |
| `src/platform/win32/win_print_gdi_window.c` | поля UI, commit-по-подтверждению, клавиатурный шов, relayout, персист |
| `src/platform/win32/win_print.h`, `win_print.c`, `win_print.cpp` | `WinPrintParams`/`WinPrintMargins`, `ensure_layout` как единственный шов полей |
| `src/platform/win32/win_prefs.h`, `.c` | два ключа, `PREF_PRINT_MARGIN`, defaults/normalize/equality |
| `src/platform/win32/win_dlg_settings.h`, `.c` | страница Print, шов `collect_print` |
| `src/platform/win32/win_cli.h`, `.c` | флаги, sentinel, `BAD_MARGIN` |
| `src/platform/win32/win_main.c` | сборка params, персист полей, case для `BAD_MARGIN` |
| `res/bred4.rc`, `res/dlg_ids.h` | поля в `IDD_PRINT`, `IDD_SETTINGS_PRINT`, ID |
| `README.md`, `README_RU.md` | поля в Settings и флаги CLI |
| `tools/accept_vm` | S3: поля окна, commit/Enter, кламп, лог `margins` |
| `tests/test_brd_print.c` | кламп/неперекрытие/вырожденные входы |
| `tests/test_print_gdi_win32.c` | setup/changed/painter/футер-не-влезает/fallback-ячейка/парсер |
| `tests/test_print_win32.c` | D2D-пейнтер с inset-прямоугольником (расширить существующий) |
| `tests/test_prefs_win32.c` | roundtrip/валидация/merge в обе стороны/контролы страницы |
| `tests/test_cli_win32.c` | флаги, sentinel, диапазон, print-only |
| `docs/REQUIREMENTS.md`, `docs/ARCHITECTURE.md`, `docs/PLAN.md` | требования/архитектура/этап |

## 5. Этапы и гейты

Правило: гейт каждого этапа начинается с `build.bat Debug` — `test.bat`
только гоняет ctest и не собирает (AGENTS.md: устаревшие бинарники,
«сборка молча не выполняется»). Каждый этап — коммит. Release — только по
указанию автора.

### P1 — чистая кламп-функция ядра + тесты — СДЕЛАНО 15.12

`brd_print_margins_fit` с контрактом 3.3; тесты в `test_brd_print.c`:
нули = текущий fit; типичные поля уменьшают columns/rows; гигантские поля
клампятся; на клампе строка тела и подвальная полоса не перекрываются;
отрицательные/NaN/∞ → 0; непригодные входы → `{0,0}`; футер-полоса
учитывается в y-клампе (`2*line_h`); дробные единицы. Гейт:
`build.bat Debug`, `test.bat core` — 40/40.

### P2 — GDI: геометрия, пейнтер, fallback — СДЕЛАНО 15.12

`WinGdiMargins`, inset в setup, `setup_changed`, painter (body/footer,
политика «футер не влезает — не рисуем»), fallback-ячейка в единицах
номинальной страницы; все вызывающие пока передают `{0,0}` (поведение не
меняется). Парсер/кламп текста полей — сюда же, в `win_gdi_page.c`
(тестируемая объектная библиотека; окно только зовёт). Тесты: `Geom`
(`test_print_gdi_win32.c:768`), `Page` (`:1005`, `:1036`), нулевые поля =
попиксельный паритет (при влезающем футере и реальном setup; политика F6 и
fallback F17 — осознанные исключения), `KeyChangedByMargins`,
футер-не-влезает, fallback.
Гейт: `build.bat Debug`, `test.bat win32` — 24/24.

### P3 — WinRT: единый шов полей — СДЕЛАНО 15.12

Margins в контексте; применение в `ensure_layout` до `quant_key`;
начальная (`:1999`) и прямая (`:2243`) сборки переводятся на
`ensure_layout`; `dims_a4` сырой; футер-не-влезает в D2D (единственная
правка пейнтера — ранний выход при `n*cell_w > img_r - img_l`). Тесты:
clamp — в P1; D2D-пейнтер с inset-прямоугольником (расширить существующий
`paint_page_smoke`, он уже рисует с `img_l=img_t=10`); футер-не-влезает —
в D2D. Wiring WinRT
(четыре точки, кэш) — ручная приёмка + строка лога, явно отмечено в плане.
Гейт: `build.bat Debug`, `test.bat win32` — 24/24.

### P4 — prefs, API, win_main, CLI — СДЕЛАНО 15.12

Два ключа во всех семи местах + `PREF_PRINT_MARGIN` (отдельный бит) +
нормализация; тесты roundtrip, invalid→default по полям, merge в обе
стороны «тот же [print]»; рефактор сигнатур на `WinPrintParams` (show —
с callback, direct — без), обновление стабов бэкендов в тестах; `win_main`
собирает params из prefs, персистит поля только при не-NULL margins; CLI
sentinel/-флаги/`BAD_MARGIN`/`cli_log_issue` + тесты. Default `20/15` —
печать Windows впервые идёт с полями (осознанно). Гейт: `build.bat Debug`,
`test.bat full` — 76/76.

### P5 — окно печати Win7 — СДЕЛАНО 15.12

Поля `L/R`/`T/B` в `IDD_PRINT`, инициализация под `ui_quiet`,
commit по kill focus/Enter, клавиатурный шов (Enter до
`IsDialogMessageW`, page-keys для всех edit), откат/кламп, relayout из
снапшота, персист через callback (margins не NULL), блокировка во время
job, лог эффективных inset'ов. Опционально — рамка текстовой области в
превью. Ручная проверка: открыть окно, поменять поля, увидеть пересчёт
страниц и совпадение печати с превью. Гейт: `build.bat Debug`,
`test.bat full` — 76/76; GUI-проверка — за тестером (Win7) и по
разрешению автора локально.

### P6 — Settings → Print (Windows) — СДЕЛАНО 15.12

Страница `IDD_SETTINGS_PRINT` (только поля), полная обвязка вкладки (3.7),
шов `collect_print`, тест контролов. Гейт: `build.bat Debug`,
`test.bat full` — 76/76.

### P7 — доки, харнес, физическая приёмка — СДЕЛАНО 15.12 (код/доки/гейт)

`REQUIREMENTS.md` T16: поля — в продукте, Page Setup — по-прежнему нет,
default `20/15`, отсчёт от края печатной области (на бумаге эффективное
поле = аппаратное + заданное; `0` — вплотную к аппаратному краю); отдельно
уточнить снапшот-политику: контент заморожен при
открытии, геометрические опции (принтер/бумага/поля) пересобирают layout из
того же клона (`ARCHITECTURE.md:1300` сейчас говорит иначе).
`ARCHITECTURE.md`: убрать «пользовательские поля» из пункта «не в v1»
(`:1262`), оставив Page Setup как контрол; уточнить `:1253-1255` («Job
settings … не персистятся») — поля это prefs `[print]`, а не per-job
принтер/бумага/копии; геометрия с inset'ами — в разделе печати. README/CLI:
конкретно default `20/15` и семантика печатной области, плюс флаги.
`tools/accept_vm` (S3: поля/лог/кламп; напомнить ReleaseStatic и что запуск
`bred4.exe` требует явного разрешения). `gate.bat`. Физическая приёмка на
Win7 — за тестером (закрывает Q10 «margins/origin»).
Гейт: `gate.bat` — 76/76 блокирующих, 6/6 perf, скипов нет; физическая
приёмка Win7 и локальная GUI-проверка — по разрешению/за тестером.
**VM S3 (`tools/accept_vm`, ReleaseStatic, 15.12): PASS 16/16** — поля
`20/15`, commit `40/30` по потере фокуса (focus LR→page, релэйаут, лог),
Enter `35/25`, кламп `99 → 50` + `settings.ini`, page-keys в поле; артефакты
`C:\HyperV\WinRT\projects\bred4win32\results\bred4win32-20261215-142940-01\20261215-150506`
(`screens/s3-margins.png`).

## 6. Тесты (конкретика)

- **Core** (`fast;core`): `PrintMargins.ZeroKeepsTheFit`,
  `ClampsToOneCellAndRow`, `BodyAndFooterDoNotOverlapAtTheClamp`,
  `DegenerateRectKeepsZeroInsets`, `NonFiniteReadsAsZero`,
  `FractionalUnitsPassThrough`.
- **GDI** (`fast;win32`): `Geom.SetupAppliesMargins`,
  `Geom.MarginsClampToOneCell`, `Geom.KeyChangedByMargins`,
  `Page.margins_shift_the_body_and_footer` (первый ink в
  `[inset_x, inset_x+cell_w)`, первый ряд от `inset_y`, футер —
  `x1 ≈ area_w - inset_x`, полоса кончается на `area_h - inset_y`),
  `Page.zero_margins_match_the_old_picture`,
  `Page.footer_skipped_when_wider_than_the_text_area`,
  `Canvas.fallback_cell_scales_to_page_dpi`,
  `Margins.ParseAndClampTheFieldText`.
- **WinRT** (`fast;win32`): расширение `paint_page_smoke`/`footer_toggle`
  на inset-прямоугольник (футер прижат к `img_r`, полоса — к `img_b`,
  body от `img_l/img_t`); `footer_skipped_when_wider_than_the_sheet` —
  футер не рисуется при `n*cell_w > img_r - img_l`; wiring
  `ensure_layout`/кэш — ручная приёмка (тестовая цель не линкует
  `win_print.cpp`).
- **Prefs** (`fast;win32`): `PrintMarginsRoundTrip`,
  `InvalidMarginsFallBackToDefault` (по полям), `MarginChangeSurvives
  AnotherInstanceStyle` и обратно `StyleChangeSurvivesAnotherInstance
  Margins` (обе стороны одного `[print]`), расширение
  `PrintStyleRoundTrip`; `DialogPrintControlsCollect`.
- **CLI** (`fast;win32`): `MarginFlags` (значения, default из prefs,
  last-wins, регистр), `BadMargins` (51, текст → exit 1), `NegativeValue
  ReadsAsMissing` (`-1` → `MISSING_VALUE`), `MarginsWithoutPrint`
  (print-only правило).
- Гигиена: без окон и принтеров, memory DC и tmp-ini, без чтения
  пользовательских настроек — всё проходит `test_hermetic`.

## 7. Ручная приёмка

1. **Win7 + реальный принтер (тестер).** Первый запуск без ключей — печать
   с `20/15`: текст отступает от аппаратного края, футер `N / M` — в правом
   нижнем углу текстовой области, превью = отпечаток. **Сверка семантики
   линейкой:** напечатать страницу с меткой в первой клетке и футером при
   `0/0` и при `20/15`; на бумаге `0/0` даёт аппаратное поле, `20/15` —
   `hw+20` по бокам и `hw+15` сверху/снизу (в логе `hw` всех четырёх
   сторон в мм и `insets`). Явные `0/0` — страница совпадает с предыдущей
   сборкой (при влезающем футере). `50/50` на A4 — валидное значение
   (кламп там ~100 мм по x и ~140 мм по y), печать идёт с полями 50 мм;
   кламп проверяется тестами на узком носителе/крупной клетке, не руками.
   На узком носителе футер может отсутствовать (по политике), это не
   ошибка. Перезапуск — значения сохранились; отмена job не изменилась.
2. **Settings → Print.** Открыть страницу, выставить `25/10`, OK, открыть
   снова — значения сохранились и видны подсказка про отсчёт; печать из
   окна Win7 и из WinRT flyout использует их; проверить подсказку и поля
   при 100% и 125% DPI.
3. **Win10 + MS Print to PDF.** Default `20/15` из настроек применяется в
   flyout и в `--print --out`: в PDF текст сдвинут на `mm + аппаратное
   поле` (у PDF-принтера аппаратное поле обычно близко к нулю — видно
   примерно заданные `20/15`), число страниц совпадает с превью; `0/0`
   возвращает прежнюю пагинацию.
4. **CLI.** `--print f --printer "…" --out p.pdf --margin-x-mm 20
   --margin-y-mm 15` → exit 0; `51` → exit 1; `-1` → exit 1
   (`MISSING_VALUE`); флаг без `--print` → exit 1; без флагов — значения из
   prefs.
5. **Регрессия.** Полный Debug-набор и `gate.bat`; Asan — отдельным
   прогоном (`build.bat DebugAsan`, `test.bat full Asan`), известный флейк
   `sample_minified_h_scroll_frames` не считается регрессом.
6. **Харнес.** `tools/accept_vm` S3: поля существуют, commit по фокусу и
   Enter, кламп `99 → 50`, ключи в settings.ini, строка `margins` в логе;
   прогон с `settings.ini` без ключей (default `20/15`) и с явными `0/0`.
   Запуск `bred4.exe` в VM — только с разрешения автора (AGENTS.md),
   сборка для харнеса — ReleaseStatic.

## 8. Риски и ловушки

- **Смена default** — печать Windows впервые идёт с полями `20/15`:
  пагинация и вид отпечатка меняются у всех. Решение автора 15.12 (паритет
  с tty); страховка — значения видны в UI, `0/0` возвращает прежний вид.
- **Ожидание «20 мм от края бумаги»** — на деле аппаратное поле + 20 мм
  (решение автора 15.12, уменьшение вплоть до 0). Подсказка в Settings,
  строка лога с `hw` и доках снимают вопрос; в окне Win7 места на
  пояснение нет.
- **Кламп по Y** — без `2*line_h` строка тела и подвальная полоса
  перекрываются на пределе (аудит F1); граница закреплена тестом.
- **WinRT без клампа** — `l/r/t/b` могут инвертироваться, D2D
  `CreateTextLayout` получает отрицательную ширину (F2); поля проходят
  через тот же `brd_print_margins_fit`.
- **Четыре точки dims в WinRT** — начальная сборка (`:1999`) и прямой путь
  (`:2243`) легко забыть (F5); оба переводятся на `ensure_layout`,
  `dims_a4` остаётся сырым.
- **Prefs merge** — общий бит `PREF_PRINT` перетирает поля соседнего
  инстанса (F3); отдельный `PREF_PRINT_MARGIN` + тест в обе стороны.
- **Футер шире текстовой области** — GDI клампил x в 0, D2D рисовал левее
  `img_l` (F6); политика «не рисуем + WARN один раз» и тест.
- **Клавиатура окна** — Home/End/PgUp/PgDn и Enter уходят не туда, если не
  расширить шов (F11); хелпер «edit-контрол» + перехват `VK_RETURN`.
- **Инициализация полей** — запись значения до `s->dlg`/без `ui_quiet` даёт
  `EN_CHANGE` в NULL и потерю набранного (F25); init под `ui_quiet`,
  `update_ui` не перезаписывает.
- **Fallback без принтера** — 600-dpi лист и 96-dpi ячейка (F17); ячейка
  меряется в единицах страницы, иначе default `20/15` покажет бессмыслицу.
- **Подвальная полоса** — при больших `T/B` внизу остаётся одна строка; при
  дегенеративном носителе (меньше строки+полосы) inset'ы 0, поведение
  унаследованное, логируется.
- **Превью Win7** — маппинг в координатах печатной области; «сжатие листа»
  сдвинет аппаратный отступ.
- **Не расширять imageable rect** — поля только внутрь.
- **UI-поля и relayout по каждой цифре** — дорогая пересборка; commit по
  kill focus/Enter.
- **Снапшот-доки** — T16/ARCHITECTURE сейчас запрещают relayout при
  открытом окне; формулировка уточняется (контент заморожен, геометрия
  пересобирается), иначе документация противоречит продукту.
- **Доки/харнес** — README описывает только Ctrl+P; accept_vm требует
  ReleaseStatic и разрешения на запуск exe.

## 9. Решения

**Автора (15.12).** Default `20/15` (tty-паритет); Settings → Print —
обязательный этап; API — `WinPrintParams`; mac — вне этапа; **семантика
полей — отсчёт от края печатной области**: на бумаге эффективное поле =
аппаратное поле драйвера + заданное, вычитания аппаратного отступа нет,
уменьшение доступно вплоть до 0 (ближе аппаратного края нельзя).

**По вопросам аудита (15.12).**

1. Неперекрытие строки тела и полосы на клампе — гарантируется
   (`2*line_h + footer_gap`); вырожденные носители — inset'ы 0 и
   унаследованное поведение, явно задокументировано.
2. Футер, не влезающий в текстовую область, — не рисуется, WARN один раз на
   painter/machine.
3. Merge — отдельный бит `PREF_PRINT_MARGIN`, тесты в обе стороны одного
   `[print]`.
4. Поля применяются в единственном шве `ensure_layout` (WinRT) и в
   setup/пейнтере (GDI); `dims_a4()` остаётся сырым.

## 10. Критерий готовности

- Ответ тестеру на вопрос «где задать поля»: Settings → Print, окно печати
  Win7 (превью по подтверждению) и CLI; диапазон 0..50 мм, default `20/15`
  (на бумаге — аппаратное поле + заданное); Page Setup по-прежнему
  отсутствует как отдельный контрол.
- Тесты зелёные на всех затронутых целях, `gate.bat` пройден.
- Физическая приёмка Win7 (в т.ч. пункт «margins/origin»), сверка PDF на
  Win10, доки/README и `memo/` обновлены.
