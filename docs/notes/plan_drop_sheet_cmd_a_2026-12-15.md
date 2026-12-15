# План: Cmd+A в sheet multi-drop (2026-12-15)

**Симптом.** В sheet (N≥4) Cmd+A (у автора Win замаплен на Command) не
выделяет/не отмечает все файлы; Space и кнопка `Select All` работают.

**Причина.** В меню Edit пункт «Select All» имеет `keyEquivalent: "a"` и
action `#selector(EditView.selectAll(_:))` (`AppController.buildMenu`).
Key equivalent обрабатывает `NSMenu` до `keyDown` респондера; действие
`selectAll:` уходит по responder chain от first responder (таблица sheet).
`DropSheetTable` реализует только `keyDown`-перехват Cmd+A, а `selectAll:`
не реализует, `EditView` в цепочке sheet нет — действие теряется.
`keyDown`-ветка не выполняется, потому что событие уже съедено меню.

**Фикс (минимум).**
- `DropSheetTable`: переопределить `selectAll(_:)` → `onSelectAll?()`.
  Это перехватывает и меню, и любую отправку `selectAll:` по цепочке;
  `DropListSheet.selectAll()` уже делает toggle «все/ничего», обновляет
  `Open (N)`, warning и кнопку `Select All/Clear All`.
- `keyDown`-ветку Cmd+A оставить как fallback (если меню-пункт когда-нибудь
  отключат); двойного срабатывания нет: при активном меню keyDown не
  вызывается.
- Меню/validation не трогать: пока sheet открыт, first responder — таблица,
  поэтому `selectAll:` не попадает в `EditView`.

**Поведение.** Cmd+A в sheet = кнопка `Select All/Clear All` (если отмечены
все — снимает все, иначе отмечает все до cap 32). Строки таблицы отдельно
не выделяются — семантика sheet-а это чекбоксы.

**Тесты.** Headless responder chain/меню не покрывают — code-only
(`test_view_mac` не создаёт окон). Живая приёмка: sheet на 4 файлах →
Cmd+A (Win+A) отмечает все, повторно — снимает; счётчик `Open (N)` и
warning обновляются; Space и кнопка без регресса; Esc/Return без регресса.

**Не входит.** Обработка Win-клавиши в приложении (это системный мэппинг),
изменение Edit-меню, выделение строк Cmd+A как в обычном списке.

**Оценка:** S (один override + живой кейс).
