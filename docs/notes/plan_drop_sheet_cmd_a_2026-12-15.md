# План: Cmd+A в sheet multi-drop (2026-12-15, ред. 2 после аудита)

**Симптом.** В sheet (N≥4) Cmd+A (у автора Win замаплен на Command) ничего
не делает; Space и кнопка `Select All` работают.

**Причина (уточнена аудитом).** Edit → Select All имеет keyEquivalent
`"a"` и action `selectAll:` при target `nil`. Key equivalent обрабатывает
`NSMenu` до `keyDown`; **отключённый** пункт всё равно съедает событие
(`NSMenu.performKeyEquivalent` возвращает true на совпадении, действие не
зовёт). Пункт отключён потому, что `NSTableView` реализует `selectAll:` и
валидирует его через `NSUserInterfaceValidations`: при
`allowsMultipleSelection = false` (наш sheet) валидация возвращает false.
То есть действие не «теряется» — оно не диспатчится, а если бы дошло,
`NSTableView.selectAll:` выделил бы 0 строк.

**Фикс.**
- `DropSheetTable`: `override func selectAll(_:)` → `onSelectAll?()`
  (NSResponder объявляет `selectAll:`, NSTableView переопределяет) **и**
  `NSMenuItemValidation.validateMenuItem(_:)`, возвращающий true для
  `selectAll:` — без этого пункт остаётся disabled и Cmd+A мёртв.
- `DropSheetPanel`: `override func selectAll(_:)` → `onSelectAll?()` —
  когда фокус у кнопки/панели (после клика по `Select All` или пересборки
  клеток таблица не в responder chain; `NSWindow` валидирует true).
- Семантика меню: **«Select All» всегда отмечает все** (идемпотентно,
  macOS-стандарт). Кнопка sheet остаётся toggle (`Select All`/`Clear All`
  по состоянию); Space — toggle строки.
- `present()`: убрать `window.makeFirstResponder(table)` — это **родительское**
  окно, для sheet no-op, а после `endSheet` редактор теряет first
  responder. Вместо этого `panel.initialFirstResponder = table`.
- `keyDown`-ветку Cmd+A удалить: она недостижима (меню съедает событие,
  даже disabled) и матчила Cmd+Shift+A/Cmd+Option+A.
- Меню/EditView не трогаем: при sheet первым респондером цель
  `selectAll:` — таблица или панель, не редактор.

**Поведение.** Cmd+A в sheet отмечает все (до cap 32); повторное нажатие
ничего не меняет. Кнопка `Clear All` снимает все, `Select All` отмечает;
Space переключает строку. Строки таблицы отдельно не выделяются.

**Тесты.** Headless (без окон): добавить `app/DropListSheet.swift` в
`BRED4_MAC_TEST_SOURCES`; `DropSheetTable.selectAll(nil)` зовёт
`onSelectAll`; `validateMenuItem` для `selectAll:` = true; plain
`NSTableView` с `allowsMultipleSelection=false` валидирует false (фиксирует
причину). Живая приёмка: sheet 4 файла (все отмечены) → снять один →
Cmd+A → снова все; sheet 40 файлов → снять один → Cmd+A → 32; Cmd+A после
клика по кнопке `Clear All`; Cancel → печатать в редакторе без клика
(фокус вернулся); Space/Return/Esc и Cmd+A в редакторе без регресса.

**Не входит.** Обработка Win-клавиши (системный мэппинг), изменение
Edit-меню, выделение строк Cmd+A, accessibility-title меню.

**Оценка:** S (один файл + тест + CMake-список).

**Аудит:** `docs/notes/audit_plan_drop_sheet_cmd_a_2026-12-15.md`.

## Результат реализации (2026-12-15)

- **Код:** `DropSheetTable` — `override selectAll(_:)` (чекбоксы, не строки)
  + `NSMenuItemValidation.validateMenuItem` (true только для `selectAll:`);
  `DropSheetPanel` — `override selectAll(_:)` для фокуса вне таблицы;
  `selectAllItems()` (меню/панель — всегда отметить все) отделён от
  `toggleAll()` (кнопка `Select All/Clear All`); dead `keyDown`-ветка Cmd+A
  удалена; `present()` больше не трогает first responder родителя,
  `panel.initialFirstResponder = table`.
- **Тесты:** `testDropSheetTable` в `test_view_mac` — `selectAll(nil)` зовёт
  handler, `validateMenuItem` = true, plain `NSTableView` с
  `allowsMultipleSelection=false` даёт false; `DropListSheet.swift` добавлен
  в `BRED4_MAC_TEST_SOURCES`.
- **Живая приёмка (финальная сборка, изолированные env, PID 36133):**
  sheet на 4 файлах, снят один → Win+A (Cmd+A) снова отметил все;
  `Clear All` → 0, `Open (0)` disabled → Win+A → снова все 4; Cancel →
  печать в редакторе без клика (фокус вернулся). `flo exit: 0 live blocks,
  0 bytes`, Recovery-каталоги пусты, стенд удалён.
- **Гейт:** `./build.sh Debug`; `ctest -LE perf` **76/76**; strict perf
  **2/2**.
