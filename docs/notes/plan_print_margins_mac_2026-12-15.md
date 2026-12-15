# Поля печати на macOS: паритет с tty и Win32

Дата: 2026-12-15. База: `d1c5fec`.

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
- **Значения**: `0..50` мм, default `20/15`; клампинг в `PrintMargins` и в
  `SettingsStore`. Default 20/15 меняет текущую mac-печать (было 0/0) —
  это и есть паритет; `0/0` сохраняет прежний вывод пиксель-в-пиксель.
- **Кламп**: тот же `brd_print_margins_fit` (× до `(area_w - cell_w)/2`,
  y до `(area_h - 2*line_h - footer_gap)/2`), поэтому строка тела и
  подвальная полоса не перекрываются. Ядро не меняется.
- **Хранение**: `[print] print_margin_x_mm/print_margin_y_mm` — те же имена,
  что win/tty. Дефолты `MacSettings`, отсутствие файла — 20/15.
- **UI**: поля L/R и T/B в print accessory (live-пересборка превью из
  снапшота по Enter/kill focus, не по цифре) **и** строка Print margins в
  Settings. Оба места коммитят через общий `PrintMargins.parse`
  (пробелы, кламп, мусор → прежнее значение).
- **CLI**: на mac печатного batch-пути нет, флаги не добавляются.
- **NSPrintInfo**: margins не трогаем (0), центрирование и clip-пагинация
  как сейчас.

## Дизайн

### `PrintMargins` (в `PrintGeometry.swift`)

```swift
struct PrintMargins: Equatable {
    static let maxMM: Int32 = 50
    static let standard = PrintMargins(xMM: 20, yMM: 15)
    static let none = PrintMargins(xMM: 0, yMM: 0)
    var xMM, yMM: Int32
    init(xMM: Int32, yMM: Int32)          // клампит 0..50
    static func parse(_ text: String, fallback: Int32) -> Int32
}
```

`parse`: trim пробелов, только десятичные цифры (как
`win_gdi_margin_mm_from_text`), накопление с клампом; пустое/мусор/
отрицательное → fallback. Живёт в `PrintGeometry.swift`, потому что файл
уже в app- и test-списках CMake.

### `PrintPageGeometry`

- Новые поля: `insetX, insetY` (units), `textW, textH` (units).
- `init(paper:imageable:metrics:margins: PrintMargins = .none)`:
  - imageable клипуется к бумаге как сейчас → `w,h` в pt;
  - `brd_print_margins_fit(w, h, cellW/s, lineH/s, footerGapPoints,
    mmToPt(x), mmToPt(y))` → insets в pt;
  - `insetX = insets.x * s`, `insetY = insets.y * s`;
  - `imgW/imgH` остаются полным imageable (frame, страйпы, фон);
  - `textW = imgW - 2*insetX`, `textH = imgH - 2*insetY`;
  - `brdGeom`/`columns`/`rowsPerPage` считаются по `textW/textH`.
- `description` добавляет `margins X/Ymm inset ..pt text ..pt` — строка
  relayout-лога показывает геометрию после полей.
- `margins = .none` даёт прежние `imgW/imgH` и прежние columns/rows —
  существующие тесты и perf-числа не меняются.

### Пейнтер (`PrintPainter`)

- Тело: `originX = insetX`, `rowBottom = textH + insetY - (index+1)*lineH`,
  `baseline = rowBottom + descent`.
- Футер: `x = imgW - insetX - width`, `y = insetY + footerGap + descent`;
  если `width > textW`, футер не рисуется (паритет с GDI/D2D), пишем
  строку в лог (один раз на painter-вызов; при патологически узкой
  текстовой области это редкость).
- Фон: белый прямоугольник по всему `imgW×imgH` как сейчас; поля остаются
  белыми.

### `PrintJob` / `PrintView` / `PrintController`

- `PrintJob` получает `var margins: PrintMargins`, init-параметр; LRU
  layout'ов не меняется (ключ — columns/rows/tab; смена полей, не
  меняющая сетку, переиспользует layout, сдвиг делает пейнтер).
- `PrintView.sync` и `PrintController.geometry(for:job:)` строят
  `PrintPageGeometry(..., margins: job.margins)`.
- `printDocument` читает `values.printMarginXmm/Ymm` (nil-store → 20/15) и
  передаёт в job; accessory инициализируется этими же значениями.
- `PrintController.apply(style:margins:settings:)` обновляет `job.style`,
  `job.margins`, `needsDisplay` и персистит оба значения одним
  `settings.update`.

### `PrintAccessoryController`

- Вью растёт до ~320×84: два чекбокса + `Margins (mm): L/R [ ] T/B [ ]`.
- Поля — `NSTextField` с delegate: commit по Enter и потере фокуса;
  значение нормализуется в поле (кламп, мусор → прежнее).
- `@objc dynamic var marginXMM/marginYMM: Int`; `keyPathsForValuesAffectingPreview`
  включает их, чтобы системное превью перерисовалось.
- `onChange` становится `(BrdPrintStyle, PrintMargins) -> Void`;
  `localizedSummaryItems` добавляет строку Margins.

### `SettingsStore`

- `printMarginXmm: Int32 = 20`, `printMarginYmm: Int32 = 15`.
- `clamp()`: 0..50 (как остальные mac-настройки); load/save ключей в
  `[print]`; невалидный INI-ключ пропускается парсером, затем clamp.

### `SettingsWindow`

- Новая строка `Print margins (mm): L/R [ ] T/B [ ]` + подсказка «отсчёт
  от печатной области, на бумаге — аппаратное + заданное».
- Commit по Enter/потере фокуса через `PrintMargins.parse`; пишется сразу
  (как остальные глобальные настройки). На активный print job не влияет:
  job держит свои значения с открытия листа.

## Этапы и гейты

- **P1. Настройки.** `PrintMargins` + `SettingsStore` ключи/clamp;
  `testSettingsPrint` дополняется defaults/round-trip/clamp; тест
  `PrintMargins.parse`. Гейт: `./build.sh Debug`,
  `ctest --test-dir build -LE perf`.
- **P2. Геометрия и пейнтер.** Инсеты в `PrintPageGeometry`, сдвиг
  тела/футера, skip широкого футера, `PrintJob.margins`; тесты:
  zero-margin parity, поля уменьшают columns/rows, кламп до 1×1,
  неперекрытие body/footer, сдвиг тела на всех четырёх сторонах,
  футер у правого края текстовой области, skip широкого футера. Гейт:
  build + ctest + strict perf (пейнтер тронут).
- **P3. Панель печати.** Поля в accessory, KVO-превью, персист через
  `PrintController.apply`. Юнит-тестов UI нет (app-only TU не входит в
  тестовую цель); проверка — живая (по разрешению автора) и
  `testSettingsPrint`.
- **P4. Settings → Print.** Строка полей и подсказка; commit через общий
  parse; те же настройки читает печать.
- **P5. Доки и гейт.** REQUIREMENTS T16, ARCHITECTURE (mac-раздел и
  «Поля печати»), PLAN (снять устаревшее «Осталось P7», добавить mac),
  README/README_RU (mac: Settings/панель печати), лог `memo/log-macos.md`.
  Гейт: `./build.sh Debug`, полный ctest, strict perf 2/2, `fs_policy_mac`.

## Края и риски

- **KVO-превью**: `keyPathsForValuesAffectingPreview` обязателен, иначе
  превью не перерисуется после смены полей; проверка живая.
- **Клик Print при незакоммиченном поле**: Enter/kill focus — штатный
  путь; перед печатью AppKit снимает first responder. Если живая
  приёмка покажет пропуск, добавить commit в `PrintView`/`willPrint`
  нельзя (хука нет) — тогда поля коммитят по `controlTextDidChange` с
  дебаунсом или по `NSControl.textDidEndEditingNotification` (проверить).
- **Огромный документ**: смена полей в панели вызывает полную
  перепагинацию (как win); LRU(2) смягчает возврат к прежней геометрии.
- **Бумага в панели**: `PrintView.sync` перечитывает `printInfo` на
  каждый callback, поля применяются к новой imageable-области.
- **Снапшот**: поля — геометрия, контент не переснимается; правки во
  время листа не печатаются (политика 08.12 не меняется).
- **Нулевые поля**: обязательный regression-тест пиксель-в-пиксель
  (существующие painter-тесты уже сравнивают пиксели; добавить явный
  zero-margin случай с новым init).

## Не входит

CLI-флаги полей на mac, диалог Page Setup с полями, пресеты по
принтерам, изменение `NSPrintInfo` margins/центрирования, win/tty/core,
печать выделения.

## Приёмка

Живой прогон `build/bred4.app` — только по разрешению автора: печать в
PDF с 0/0 (прежний вывод), 20/15 (default) и 40/30; линейкой/PDF
проверить, что поле на бумаге = аппаратное + заданное, футер у правого
края текстовой области; Enter и потеря фокуса в полях панели
перестраивают превью; значения переживают перезапуск; Settings → Print
пишет те же ключи.
