# Поля печати на macOS: паритет с tty и Win32

Дата: 2026-12-15. База: `d1c5fec`. Ред. 2 — учтён аудит
`audit_plan_print_margins_mac_2026-12-15.md` (approve-with-changes).

## Контекст

Поля печати уже есть в tty и обеих win-ветках: `[print]
print_margin_x_mm/print_margin_y_mm`, 0..50 мм, default 20/15, отступ
внутрь печатной области, общий кламп `brd_print_margins_fit` (ядро,
15.12). На Windows поля задаются в Settings → Print, в окне печати Win7 и
CLI-флагами.

На macOS пользовательских полей нет. Системный UI их не даёт:
`NSPageLayout` — бумага/ориентация/масштаб, панель печати — pages per
sheet/border. `NSPrintInfo.imageablePageBounds` — только аппаратная
печатная область (Apple: «does not take into account the margins specified
by the receiver’s NSPrintInfo object»). `PrintController.normalize`
обнуляет все четыре `NSPrintInfo` margin, а `PrintPageGeometry` строит
сетку по всему imageable rect, поэтому эффективное пользовательское поле
на mac сейчас **0**.

Решение: добавить mac-поля в том же формате, что win/tty, не меняя
системную семантику бумаги.

## Решения

- **Семантика**: поля — inset внутрь imageable rect; на бумаге
  эффективное поле = аппаратное + заданное (`0` — вплотную к аппаратному
  краю). `NSPrintInfo` margins остаются нулевыми: AppKit не должен
  сдвигать view, поля применяем сами — так же, как win-бэкенды применяют
  их внутри печатной области драйвера.
- **Значения**: `0..50` мм, default `20/15`. Default 20/15 меняет текущую
  mac-печать (было 0/0) — это и есть паритет; `0/0` сохраняет прежний
  вывод, **кроме** нового правила «слишком широкий футер не рисуется»
  (оно действует и при нулевых полях).
- **Кламп**: тот же `brd_print_margins_fit` (× до `(area_w - cell_w)/2`,
  y до `(area_h - 2*line_h - footer_gap)/2`). Вырожденный случай: если
  imageable меньше `2*line_h + footer_gap`, функция возвращает 0 и тело
  с футером могут пересечься, как и раньше; тест неперекрытия — на
  imageable, где строка и полоса помещаются. Ядро не меняется.
- **Хранение**: `[print] print_margin_x_mm/print_margin_y_mm` — те же имена,
  что win/tty. Дефолты `MacSettings`, отсутствие файла — 20/15. При
  загрузке значение вне `0..50` (включая отрицательное) **игнорируется**,
  остаётся default — как win/tty; программные изменения клампятся.
- **UI**: поля L/R и T/B в print accessory и строка Print margins в
  Settings. Ввод в accessory обновляет `job.margins` и settings на каждое
  изменение текста (дёшево, без пересборки), а пересборка превью — только
  по Enter/потере фокуса. Это делает печать детерминированной: финальный
  `knowsPageRange`/`draw` зовёт `sync()` и видит актуальные margins, даже
  если поле не потеряло фокус. Return перехватывается и коммитит, а не
  запускает печать. Оба места парсят через общий `PrintMargins.parseMM`.
- **CLI**: на mac печатного batch-пути нет, флаги не добавляются.
- **NSPrintInfo**: margins не трогаем (0), центрирование и clip-пагинация
  как сейчас.
- **Масштаб**: `imageablePageBounds` не масштабируется, а операция
  масштабирует view. При Page Setup scale ≠ 100% поле на бумаге =
  заданное × scale; при N-up — меньше. Это системная семантика; приёмка
  «аппаратное + заданное» — на 100% без N-up.
- **Футер по вертикали**: `insetY + footerGap + descent` — parity с tty и
  сохранение текущей позиции при 0/0. GDI/D2D рисуют футер на 6 pt ниже (в
  последней строке текстовой области); это не одинаковые семантики.

## Дизайн

### `PrintMargins` (в `PrintGeometry.swift`)

```swift
struct PrintMargins: Equatable {
    static let maxMM: Int32 = 50
    static let standard = PrintMargins(xMM: 20, yMM: 15)
    static let zero = PrintMargins(xMM: 0, yMM: 0)
    var xMM, yMM: Int32
    init(xMM: Int32, yMM: Int32)          // клампит 0..50
    static func parseMM(_ text: String, fallback: Int32) -> Int32
}
```

`parseMM`: trim пробелов, только десятичные цифры (как
`win_gdi_margin_mm_from_text`), накопление с клампом; пустое/мусор/
отрицательное → fallback. Живёт в `PrintGeometry.swift`, потому что файл
уже в app- и test-списках CMake.

### `PrintPageGeometry`

- Новые поля: `margins: PrintMargins`, `insetX/insetY` (units),
  `textW/textH` (units).
- `init(paper:imageable:metrics:margins: PrintMargins = .zero)`:
  - imageable клипуется к бумаге как сейчас → `w,h` в pt;
  - `brd_print_margins_fit(w, h, cellW/s, lineH/s, footerGapPoints,
    mmToPt(x), mmToPt(y))` → insets в pt;
  - `insetX = insets.x * s`, `insetY = insets.y * s`;
  - `imgW/imgH` остаются полным imageable (frame, страйпы, фон);
  - `textW = imgW - 2*insetX`, `textH = imgH - 2*insetY`;
  - `brdGeom`/`columns`/`rowsPerPage` считаются по `textW/textH`.
- `static func make(info: NSPrintInfo, metrics: GridMetrics,
  margins: PrintMargins) -> PrintPageGeometry` — единственная точка
  сборки из AppKit-геометрии; её используют и `PrintView.sync`, и
  `PrintController`. Нужен `import AppKit` в `PrintGeometry.swift`.
- `description` добавляет `margins X/Ymm inset ..pt text ..pt`; relayout-лог
  печатает `job.geometry?.description(tabSize:)` после update.
- `margins = .zero` даёт прежние `imgW/imgH`, columns/rows и позиции
  (кроме skip-футера) — существующие геометрические/perf-тесты не меняются.

### Пейнтер (`PrintPainter`)

- Тело: `originX = insetX`, `rowBottom = textH + insetY - (index+1)*lineH`,
  `baseline = rowBottom + descent`.
- Футер: `x = imgW - insetX - width`, `y = insetY + footerGap + descent`;
  если `width > textW`, футер не рисуется (паритет с GDI/D2D).
- Ширину футера считать общим хелпером `footerWidth(fontName:fontPt:
  totalPages:)`; `PrintView.sync` один раз на job (флаг
  `job.footerSkipLogged`) пишет `print: footer wider than the text area,
  skipped`, сам пейнтер молчит.
- Фон: белый прямоугольник по всему `imgW×imgH` как сейчас; поля остаются
  белыми.

### `PrintJob` / `PrintView` / `PrintController`

- `PrintJob` получает `var margins: PrintMargins` + init-параметр
  `margins: PrintMargins = .zero` и `var footerSkipLogged = false`.
  LRU layout'ов не меняется (ключ — columns/rows/tab; смена полей, не
  меняющая сетку, переиспользует layout, сдвиг делает пейнтер; в job
  живут base + два extras, не LRU(2)).
- `PrintView.sync` строит геометрию через `PrintPageGeometry.make(...,
  margins: job.margins)`; `PrintController.geometry(for:job:)` — там же.
- `printDocument` читает `values.printMarginXmm/Ymm` (nil-store →
  `PrintMargins.standard`) и передаёт в job; accessory инициализируется
  этими же значениями.
- `PrintController.apply(style:margins:redraw:operation:settings:)`:
  - персистит style+margins только при реальном изменении и **независимо**
    от `active` (значение переживает abort);
  - применяет к job только если `active?.operation === operation`;
  - при `redraw` зовёт `active.view.sync()` (обновляет geometry/pageCount/
    frame) и `needsDisplay`; неудачу relayout логирует, старое превью
    остаётся;
  - при `redraw == false` (ввод цифры) только обновляет `job.margins`.
- Замыкание accessory захватывает `operation` слабо и передаёт его в
  `apply`, поэтому поздний коммит после abort не попадёт в чужой job.

### `PrintAccessoryController`

- Вью растёт до ~320×84: два чекбокса + `Margins (mm): L/R [ ] T/B [ ]`.
- Поля — `NSTextField` с delegate:
  - `controlTextDidChange`: `parseMM(text, fallback: текущее)` → вызвать
    `onChange(style, margins, redraw: false)` (job + persist, без
    пересборки);
  - `controlTextDidEndEditing`: нормализовать текст (кламп, мусор →
    прежнее) и вызвать `onChange(..., redraw: true)`;
  - `doCommandBy insertNewline:` / `insertNewlineIgnoringFieldEditor:`:
    закоммитить и вернуть true, чтобы Return не запускал Print.
- `@objc dynamic var marginXMM/marginYMM: Int`;
  `keyPathsForValuesAffectingPreview` включает их.
- `onChange` становится `(BrdPrintStyle, PrintMargins, Bool) -> Void`;
  чекбоксы передают `redraw: true`; `localizedSummaryItems` добавляет
  строку Margins.

### `SettingsStore`

- `printMarginXmm: Int32 = PrintMargins.standard.xMM`,
  `printMarginYmm: Int32 = PrintMargins.standard.yMM`.
- `clamp()`: 0..`PrintMargins.maxMM`.
- load: для двух margin-ключей значение вне `0..PrintMargins.maxMM`
  игнорируется (остаётся default/предыдущее), как win/tty; остальные
  ключи — как сейчас. save — ключи в `[print]`.

### `SettingsWindow`

- Новая строка `Print margins (mm): L/R [ ] T/B [ ]` + подсказка «отсчёт
  от печатной области, на бумаге — аппаратное + заданное».
- Commit по Enter/потере фокуса через `PrintMargins.parseMM`; пишется
  сразу (как остальные глобальные настройки). На активный print job не
  влияет: job держит свои значения с открытия листа.
- Высота окна увеличивается (280 → ~340), чтобы строка и подсказка
  помещались; после сборки проверить, что стек не обрезан.

## Этапы и гейты

- **P1. Настройки.** `PrintMargins` + `SettingsStore` ключи/строгий
  load/clamp; `testSettingsPrint` дополняется defaults/round-trip/
  out-of-range/garbage; тест `PrintMargins.parseMM`. Гейт:
  `./build.sh Debug`, `ctest --test-dir build -LE perf`.
- **P2. Геометрия и пейнтер.** Инсеты в `PrintPageGeometry` + factory,
  сдвиг тела/футера, skip широкого футера и once-per-job лог,
  `PrintJob.margins`; тесты: zero-margin арифметика, конверсия 20/15 мм
  (допуск), кламп до 1×1 и неперекрытие на валидном imageable,
  view-контракт с полями, LRU при разных insets, рост pageCount, сдвиг
  тела со всех сторон, правый край футера (допуск), skip-футер при 0/0 и
  с полями. Гейт: build + ctest + strict perf (пейнтер тронут).
- **P3. Панель печати.** Поля в accessory, per-change job/persist,
  commit по Enter/kill focus, Return-перехват, KVO-превью, `sync()` после
  commit. Юнит-тестов UI нет (app-only TU не входит в тестовую цель);
  проверка — живая (по разрешению автора) + `testSettingsPrint`.
- **P4. Settings → Print.** Строка полей и подсказка; commit через общий
  parse; те же настройки читает печать.
- **P5. Доки и гейт.** REQUIREMENTS T16, ARCHITECTURE (mac-раздел и
  «Поля печати»), PLAN (уточнить: P7 закрыт, осталась физическая приёмка
  Win7; добавить mac-поля), README/README_RU, `memo/facts-macos.md`
  (раздел печати) и `memo/log-macos.md`. Гейт: `./build.sh Debug`, полный
  ctest, strict perf 2/2, `fs_policy_mac`.

## Тесты

- `PrintMargins.parseMM`: `""`, `"  "`, `"20"`, `" 20 "`, `"20x"`,
  `"-1"`, `"51"`, `"999999999999999999"`, `"0"`, `"50"` — кламп/fallback.
- Геометрия: 20/15 мм на штатном A4-imageable даёт ожидаемые insets в
  units (допуск), `textW/textH = img - 2*insets`, `img` не меняется;
  `.zero` даёт `inset == 0`, `text == img`, columns/rows по прежним
  формулам; кламп на узком/низком imageable → 1×1 и строка+полоса
  помещаются; рост margins уменьшает columns/rows и может увеличить
  pageCount.
- View: `rectForPage(1).height == imgH/s`, вторая страница — `+imgH/s`,
  frame — `pageCount*imgH/s` даже при `textH < imgH`.
- LRU: две геометрии с одинаковыми columns/rows/tab и разными insets
  переиспользуют один layout, пейнтер при этом сдвигает.
- Пейнтер: body/футер сдвинуты, все четыре полосы пусты; футер у правого
  края текстовой области (допуск 1–2 px); skip на узкой странице
  (200 pt imageable, x=50 мм → textW ≈ 1 клетка, total 12) и
  контрольный рендер с футером на широкой; zero-margin позиции прежние.
- Settings: нет файла → 20/15; round-trip; 51/-1/garbage → default;
  оба ключа в одном update; ключи под `[print]`.
- `PrintView.sync` с job margins 20/15 — ближайшее headless-покрытие
  app-пути (сам `PrintController` в тестовую цель не входит).

## Края и риски

- **Прямой клик Print при незакоммиченном поле**: решён обновлением
  `job.margins` на каждое изменение текста — финальный `sync()` увидит
  значение; персист тоже происходит на изменении.
- **Pages/превью после смены полей**: commit вызывает `view.sync()`;
  обновится ли счётчик страниц в системной панели — проверить живой
  приёмкой с не-All диапазоном; если панель кэширует — задокументировать
  как ограничение системного UI.
- **KVO-превью**: `keyPathsForValuesAffectingPreview` обязателен; проверка
  живая.
- **Огромный документ**: смена полей в панели вызывает полную
  перепагинацию по commit (как win); per-change — только значения, без
  пересборки; LRU (base + два extras) смягчает возврат.
- **Бумага в панели**: `PrintView.sync` перечитывает `printInfo` на
  каждый callback, поля применяются к новой imageable-области.
- **Снапшот**: поля — геометрия, контент не переснимается; правки во
  время листа не печатаются (политика 08.12 не меняется).
- **Кросс-инстансный settings.ini**: на момент этапа mac перезаписывал
  файл целиком без lock/merge; **исправлено 15.12** (E0): field-level
  `SettingsPatch` + read-merge-write под `settings.ini.lock`, новые ключи
  полей печати сохраняются при параллельных инстансах.

## Не входит

CLI-флаги полей на mac, диалог Page Setup с полями, пресеты по
принтерам, изменение `NSPrintInfo` margins/центрирования, win/tty/core,
печать выделения.

## Приёмка

Живой прогон `build/bred4.app` — только по разрешению автора: печать в
PDF с 0/0 (прежний вывод, пока футер влезает), 20/15 (default) и 40/30
на 100% scale без N-up; линейкой/PDF проверить, что поле на бумаге =
аппаратное + заданное, футер у правого края текстовой области; Enter и
потеря фокуса в полях панели перестраивают превью; «ввести значение и
сразу нажать Print» печатает с новым значением; смена полей с не-All
диапазоном страниц не дублирует последнюю страницу; значения переживают
перезапуск; Settings → Print пишет те же ключи.

## Результат реализации (2026-12-15)

- **Коммиты:** `a5b2d12` (план), `0d44f37` (аудит + ред. 2),
  `efebdb8` (P1), `d62358c` (P2), `969c133` (P3), `09a77c3` (P4).
- **Код:** `PrintMargins` + `parseMM`; ключи `[print]` и строгий load в
  `SettingsStore`; insets/текстовая область в `PrintPageGeometry`;
  сдвиг тела/футера и skip широкого футера в `PrintPainter`;
  `PrintJob.margins`; поля и детерминированный коммит в print accessory;
  строка Print margins в Settings.
- **Тесты:** `testMarginsParse`, `testGeometryWithMargins`,
  `testMarginsClamp`, `testJobLRUInsets`, `testPageCountGrowsWithMargins`,
  `testPainterMargins`, `testFooterSkip`, `testViewContractMargins`,
  `testSettingsPrint`; zero-margin арифметика в `testGeometry`.
- **Гейт:** `./build.sh Debug`, **76/76**, strict perf **2/2**,
  `fs_policy_mac`/`test_hermetic` зелёные.
- **Живая приёмка (с разрешения автора, изолированные `CFFIXED_USER_HOME`/
  `BRED4_RECOVERY_DIR`, `Dummy_PDF_Printer`).** Settings показывает
  20/15; 40/30 сохранились в `settings.ini` и пережили перезапуск. PDF
  40/30: первый текст `xMin=130.23` при imageable origin 16.84 + 113.39
  (40 мм), футер `xMax=464.78` при правом крае текстовой области 464.74.
  PDF 0/0: `xMin=16.84`, `yMin=17.03`, футер `xMax=578.16` (правый край
  imageable). Ввод 30/25 без Return и сразу PDF дал `xMin=101.88`,
  `yMin=87.89` и `relayout margins 30/25mm` в логе; Return в поле
  коммитит и не запускает печать (превью 11→6→4 страниц). Quit —
  `flo exit: 0 live blocks, 0 bytes`.
- **Дефект по приёмке.** Accessory 320×84 (и промежуточный 52 с двумя
  рядами) обрезался нижней границей области accessory: строка полей была
  недоступна, Return уходил в Print. Исправлено: один ряд 460×48 у
  верхнего края (`Syntax colors`, `Page numbers`, `Margins (mm)` L/R/T/B);
  все контролы видимы, панель 780×493, ввод/Return/kill focus работают.
  Системная панель на macOS 27 пишет `UICollectionViewFlowLayout`
  warning — не наш код, крэша нет.
- **Осталось:** физическая Win7-приёмка полей (тестер, Q10).

