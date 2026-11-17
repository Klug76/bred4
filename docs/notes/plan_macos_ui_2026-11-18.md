# План: macOS GUI (линия M9), 2026-11-18

План линии порта GUI на macOS. Статус: план принят автором (выбор стека —
18.11, Mac-сессия). Заморозка macOS-линии из `handoff_state_2026-11-18.md`
снята решением автора 18.11 (Mac-сессия); prescribed в handoff порядок
(«-Werror после чистки предупреждений, затем GUI-порт») выполнен: `-Werror`
включён 18.11 (см. `memo/log-macos.md`).

## 0. Решения

- **Стек: Swift + AppKit + CoreText.** Окна/события/диалоги — AppKit
  (Swift); рендер — CoreText (C-API, прямой аналог DirectWrite) поверх
  CGContext из `drawRect`. Ядро C17 подключается к Swift через
  modulemap/umbrella-header (без bridging-header драмы: CMake генерирует
  маппинг). Отвергнуты: ObjC-вариант (предпочтение автора — Swift);
  SwiftUI (кастомно-рисуемый контрол всё равно требует NSView); сторонние
  тулкиты (против культуры нулевых runtime-зависимостей).
- **Границы слоёв переносимы 1:1**: весь mac-код — только в
  `src/platform/mac/` (аналог правила «весь Win32 — в src/platform/win32»).
  Ядро не знает об AppKit/CoreText. Правки в Windows-файлы запрещены —
  линия аддитивна (Windows-машина продолжает разработку).
- **Рендер-шов проще, чем на Windows**: рендер опрашивает ядро, а не
  наоборот, поэтому mac-рендерер — обычный Swift-код, vtable из
  `EditRendererVtbl` не нужен. D2D-ветку не трогаем.
- **Первый шаг — де-рискинг toolchain (M9.0.1)**: спайк смешанной сборки
  CMake(Ninja) + Swift до всякого UI.

## 1. M9.0 — решения и де-рискинг

- **M9.0.1 (спайк, первое занятие)**: `enable_language(Swift)` за
  `if (APPLE)`; таргет: статик `bred4_core` (C) + Swift-executable,
  импортирующий core через modulemap + umbrella-header, вызывает
  `flo_pool_create`/`brd_doc_new` и печатает результат. Критерий: бинарь
  собирается и работает из консоли (`cmake --build`), паттерн зафиксирован
  в CMakeLists и этой папке. Swift-тулчейн: swiftc из Xcode CLT
  (проверить `swift --version`; версию зафиксировать в facts-macos).
- Разметка каталога: `src/platform/mac/` (app/, edit/, render/, io/),
 umbrella `src/platform/mac/bridging/module.modulemap`.
- Решения этапа: свой рендер без C-vtable; hermetic-методология для
  Swift-тестов; хранение состояния в
  `~/Library/Application Support/Bred4/` (тот же INI-формат, парсер
  `brd_ini` из core переиспользуется); keymap-документ позже (M9.6).

## 2. Карта соответствия Win32 → macOS

| Windows | macOS (Swift) | Примечание |
|---|---|---|
| win_main.c (контроллер кадра) | app/AppController | одно окно = один файл, второй файл = второй процесс (инвариант сохраняется) |
| win_edit_ctl (HWND-контрол) | edit/EditView (NSView) | состояние владельца — как GWLP_USERDATA, но на Swift-объекте |
| render/ vtable + D2D | render/ (Swift, CoreText) | без C-vtable; рецепт ниже |
| win_edit_glyphs.c (глиф-политика) | переиспользуем как есть | уже компилируется на macOS (`test_render_glyphs` зелёный); escape = dim `×` 1 клетка |
| win_vmem.c (VirtualAlloc) | io/mac_vmem.c (mmap/madvise) | тестовый `posix_vmem.c` остаётся в tests; production-модуль отдельный |
| win_state_file + prefs/find_store/mru | io/ (Swift) | те же INI-форматы, парсер core `brd_ini`; пути `~/Library/Application Support/Bred4/` |
| win_file_io, win_doc_load | io/ + app/ | кодировки/BOM/детект — целиком в core |
| win_session | app/MacSession | владелец документа, attach языка (`brd_diag_supports` mapping) |
| win_main_menu.c | NSMenu, собирается кодом | как на Windows — меню строим программно |
| win_find (popup) | find/FindPanel | в отдельном окне-панели, headless-шов с первого дня |
| win_dlg_settings | app/SettingsWindow | AppKit-таблица+страницы, позже |
| win_recovery(+spawn) | backlog | posix_spawn + env handoff — отдельный этап после M9.4 |
| fs_policy (статический тест) | mac-вариант allow-list | расширить `tests/check_fs_policy.cmake` mac-веткой или отдельный файл |

## 3. Рецепт CoreText-рендера (перенос d2d_two_lines1)

1. **Метрики**: `cell_w` = advance 12×'M' / 12 со снапом 1/3 px
   (`CTFontGetAdvancesForGlyphs`); `line_h` = ascent+descent (+leading) —
   пробным layout "Mg". Зум — пересоздание шрифта, скролл в клетках
   (инвариант §8 ARCHITECTURE).
2. **Слайсинг**: на строку — видимый диапазон колонок + запас 4 кластера;
   порог «длинной строки» ~8000; края по границам кластеров.
3. **Сетка вне CoreText**: ширины кластеров — из core (`brd_width_cells` +
   кластерная карта), `span.left = first_cell*cell_w`,
   `span.width = cells*cell_w`. Сub-спаны подсветки — по стилю кластера.
4. **Отрисовка слайса**: UTF-16-слайс → `CTLine` (шейпинг) → по
   `CTRun`: индексы глифов через `CTRunGetStringIndices`, кластерные
   границы от core-карты; позиционирование глифов вручную
   (`CGContextShowGlyphsAtPositions`) на координатах сетки — эквивалент
   «принудительных advance'ов»; смещения глифов (диакритика) сохраняются.
5. **DPI/Retina**: рисуем в физических пикселях backing'а
   (`backingScaleFactor`), все величины предмасштабируем — аналог
   identity-таргета D2D; зум — пересоздание шрифта.
6. **Цветные emoji**: CoreText отдаёт Apple Color Emoji в `CTLine` сразу
   — Windows-лимита HwndRenderTarget нет (проверить ширину 2 клетки в
   численном тесте).
7. **Порядок проходов кадра** — как ARCHITECTURE §6 (Clear → межстрочные →
   колонки → селекция → crosshair → глифы → гуттер → каретка → индикатор
   скана).

## 4. Этапы

- **M9.1 — walk skeleton**: NSWindow + EditView + рендер файла из ядра
  (открыть → нарисовать строки), скролл/ресайз, метрики шрифта. Без
  редактирования. Критерий: файл рисуется колонка-в-колонку (ASCII-таблица
  выровнена, CJK/emoji по 2 клетки), PNG-дамп (env-gated, как BRED4_PNG)
  для визуальных чеков.
- **M9.2 — каркас правки**: каретка (insert-бар), ввод/стрелки/Home/End/
  Backspace/Delete/Enter через core-примитивы, клик→клетка
  (`brd_cmap_byte_at`), stream-селекция drag'ом, undo/redo, колесо
  (без IME — наборы ASCII/RU через insertText). Критерий: сеанс правки с
  undo-точностью на смешанном тексте.
- **M9.3 — файловый контур**: NSOpenPanel/NSSavePanel, кодировки/BOM/dirty
  + save-тосты (в mac-стиле — NSAlert non-blocking или banner), MRU,
  settings/find/mru INI в `~/Library/Application Support/Bred4/`,
  mac-allow-list в fs_policy-тесте. Recovery-шов — backlog.
- **M9.4 — паритет волна 1**: wrap-тоггл (core `brd_wrap` портативен,
  инвариант `wrap_note_edit` обязателен), invisibles, номера строк,
  crosshair, split (две панели + divider, permille), find/replace панель
  (headless-шов), статус-бар 5 частей, Light/Dark (`NSAppearance` +
  палитра темы).
- **M9.5 — подсветка и диагностика**: attach языков (core готов целиком:
  A/B-тиры, RowCache, сканы), стиль→кластеры, зигзаги/гуттер/статус-бар,
  per-type policy (Settings-страница позже).
- **M9.6 — клавиатура и IME (главная mac-специфика)**: `NSTextInputClient`
  полный цикл (marked text/`setMarkedText:...`), русская раскладка, dead
  keys, Option-альтернативы, карта модификаторов Win→mac (Ctrl→Cmd и
  исключения) — документ `docs/keys_mac.md` по образцу `keys.md`.
- **M9.7 — тесты**: Swift test-executables в ctest (тот же принцип
  «бинарь возвращает код»); швы `mac_edit_debug_*` (фокус/модификаторы/
  виртуальное время/клики) по образцу `win_edit_debug_*`; скрытый view в
  тестах; monkey op-stream перенос; численные рендер-тесты (сетка/слайсы/
  CJK/emoji/escape); policy-тесты. CI: сначала без GUI (macos-core не
  меняется), build-only job позже.
- **M9.8 — полировка**: .app bundle (MACOSX_BUNDLE) + иконка, меню-шапка
  в native-стиле, Auto/Light/Dark, перф-гейты (аналог bench), ручная
  приёмка автором (только по явному разрешению — как на Windows).

## 5. Инварианты, которые переносим без изменений

- Сетка — истина раскладки, шрифт — только шейпинг (главный урок
  прототипа); горизонтальный скролл в клетках; `max_cells` шрифтонезависим.
- Пул: Swift не держит указателей в пул между вызовами (пул двигает блоки);
  хендлы — `OpaquePointer`, доступ только через `*handle` перед операцией;
  источник вставки не указывает в пул. Всё, что живёт через колбэки/фон —
  plain-куча (Swift-объекты), не пул.
- cell-first каретка/селекция, границы кластеров, wrap-контракт
  (`wrap_note_edit` до `finish_caret`), series-коммиты, undo-контракт
  (либо полная правка+запись, либо ничего).
- Герметичность: тесты не показывают окон, не читают фокус/настройки
  напрямую — только швы.

## 6. Риски

- **CMake+Swift toolchain** — спайк первым (M9.0.1); при хрупкости —
  зафиксировать запасной вариант: SwiftPM-пакет для app-слоя, потребляющий
  предсобранный статик `bred4_core` (отступление от единственного источника
  сборки — крайний случай, решение автора).
- **IME (marked text)** — самый mac-специфичный кусок; отдельный этап
  (M9.6), не растягивать по остальным.
- **Дублирование командной логики** (`win_edit_edit.c` ↔ Swift-каркас
  правки) — осознанный debt v1; после стабилизации обеих машин рассмотреть
  вытягивание платформенно-нейтральных кусков (caret/selection-машина,
  series-коммиты) в core. Пока — не трогать Windows-код.
- **Pointer-дисциплина пула в Swift** — unsafe-граница; оборачивать доступ
  в узкий слой с ассертами, тестировать стрессом (test_flo_pool-паттерн).
- **Координация с Windows-машиной** — все правки аддитивны; PLAN.md
  (общий) дополняется разделом M9 только при старте M9.1, чтобы не ловить
  конфликты правок в общий файл.

## 7. Начало работ

Первое занятие: M9.0.1 (спайк смешанной сборки) + разметка каталога +
факт в memo. Затем M9.1 (walk skeleton) — первый видимый результат.
