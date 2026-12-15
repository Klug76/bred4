# Аудит плана «Cmd+A в sheet» (2026-12-15)

**Вход:** `docs/notes/plan_drop_sheet_cmd_a_2026-12-15.md` (ред. 1).
**Метод:** независимый read-only аудит с пробами на установленной macOS
(27.2 SDK): AppKit-поведение меню/валидации проверено на месте, сверены
`DropListSheet.swift`, `AppController.buildMenu`, `EditView.selectAll`,
`NSTableView.h`, `NSMenu.h`, `NSWindow.h`, `NSResponder.h`, `CMakeLists.txt`,
`check_test_hermetic.cmake`. Рабочие файлы не менялись.

**Вердикт: rework** — направление верное (перехват `selectAll:`), но
одного override недостаточно: пункт меню отключён валидацией
`NSTableView`, а план это явно исключал («меню/validation не трогать»).

## Blocker

1. **Без validation override пункт остаётся disabled, Cmd+A мёртв.**
   `NSTableView` реализует `selectAll:` (`NSTableView.h:336`) и
   `NSUserInterfaceValidations` (`:141`). При
   `allowsMultipleSelection=false` (`DropListSheet.swift:61`) его
   валидация возвращает false; Edit-пункт с target `nil` автоотключается
   (`NSMenu.autoenablesItems` по умолчанию), а отключённый пункт всё равно
   съедает key equivalent (`NSMenu.h:145`). Проба: override только
   `selectAll:` → пункт disabled, `performKeyEquivalent` вернул true,
   вызовов 0. Добавление `NSMenuItemValidation` с true для `selectAll:` →
   пункт enabled, вызов 1. **Правка:** `DropSheetTable` реализует
   `NSMenuItemValidation`; формулировку причины исправить (NSTableView
   selectAll: реализует; действие не «теряется»).

## Major

1. **Фокус вне таблицы не покрыт.** Клик по кнопке `Select All` делает
   её first responder (`NSButton.acceptsFirstResponder`), а
   `refresh()`/`reloadData()` после клика по чекбоксу сносит focused cell
   control; responder chain идёт мимо таблицы к панели, где `selectAll:`
   нет. **Правка:** `override selectAll(_:)` в `DropSheetPanel`
   (`NSWindow` валидирует true, проба) → тот же обработчик.
2. **`window.makeFirstResponder(table)` в `present()` — чужое окно.**
   Таблица лежит в sheet-панели; вызов на родительском окне для sheet
   no-op, но снимает редактор с first responder, и `endSheet` его не
   восстанавливает (проба). **Правка:** строку убрать,
   `panel.initialFirstResponder = table`; живой кейс «Cancel → печатать без
   клика».
3. **Сценарий приёмки в ред. 1 недостижим.** Sheet на 4 файлах открывается
   со всеми отмеченными (`DropSelectionModel` default = min(n,32)),
   кнопка уже `Clear All`; toggle-Cmd+A снимает всё, а не отмечает.
   **Правка:** тестировать «снять один → Cmd+A → все вернулись»; для cap —
   40 файлов (32 отмечены → снять один → Cmd+A → 32).
4. **Семантика «Select All», который снимает, неверна для меню.**
   Пункт общий с редактором и не меняет заголовок; VoiceOver слышит
   «Select All», получает deselection. **Правка (решение):** действие меню
   и панели **всегда отмечает все** (идемпотентно), кнопка sheet остаётся
   toggle; заголовок меню не трогаем.

## Minor

- `keyDown`-ветка Cmd+A недостижима (меню съедает событие даже у disabled
  пункта) и матчит Cmd+Shift+A/Cmd+Option+A; удалить, а не «оставить
  fallback».
- Headless-тест возможен: `DropSheetTable` без окна; `selectAll(nil)`
  зовёт handler; `validateMenuItem` для `selectAll:` = true; plain
  `NSTableView` с `allowsMultipleSelection=false` — false. Добавить
  `DropListSheet.swift` в `BRED4_MAC_TEST_SOURCES`; hermetic запрещает
  `NSApp`/`NSWindow`-показ, но не `NSMenuItem`/`NSTableView`.
- В плане фраза «первый респондер — таблица» верна только сразу после
  показа (эвристика AppKit), не после кликов.
- Кнопка `Select All/Clear All`, Space и меню должны сходиться в один
  `refresh()` (Open (N), warning, title).
- Пробы сделаны на macOS 27.2; правило валидации `selectAll:` давнее, но
  при сомнении перепроверить на минимальной целевой версии.

## Верно без правок

- Меню: title «Select All», action `selectAll:` (селектор от
  `EditView.selectAll`), keyEquivalent `"a"`, target nil
  (`AppController.swift:2460-2462`); других Cmd+A биндингов нет.
- Key equivalent обрабатывается до `keyDown`; совпавший пункт съедает
  событие.
- `NSTableView.selectAll:` при single-selection выделяет 0 строк —
  симптом «ничего» сходится, механика в ред. 1 описана неверно.
- `DropSheetTable` сейчас без `selectAll:`; override — правильная точка
  перехвата, когда таблица (или её клетка) в responder chain.
- `DropListSheet.selectAll()` уже делает toggle и обновляет Open (N),
  warning, title; двойного срабатывания table/panel нет.
- Esc/Return/Space и `cancelOperation` не затронуты; редактор за sheet
  action не получает.
- Модель (`DropSelectionModel` cap/warning/toggle) покрыта тестами.

## Открытые вопросы → решения ред. 2

1. Семантика Cmd+A: **всегда отметить все** (меню/панель), кнопка — toggle.
2. `keyDown`-ветку: удалить.
3. Фокус: `panel.initialFirstResponder`, родительское окно больше не
   трогаем.
4. Тест: headless validation + живой матрикс из ред. 2.
