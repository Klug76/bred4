# План: фиксы аудита mac «ввод и поиск» (2026-12-15, ред. 2 после аудита)

**Вход.** `docs/notes/audit_mac_input_find_2026-12-15.md`: P2×2, P3×6.
Аудит плана выявил четыре must-fix (input-context notify, полная
спецификация replacementRange, частичные EOL/пустые строки в `substring`,
ветка `.editFailed` при замене); учтены ниже.

**Границы.** Только находки отчёта. Не входит: пакетная замена Replace
All, рендер clause-выделения IME (`selectedRange` в составе остаётся
backlog), `EditView.draw` вне find-прямоугольников, render/print-аудит.
Live-проверка IME — за автором (запуск приложения с разрешения).

## Решения по пунктам

### 1. P2: Find/Replace завершают IME-состав — fix

`app/AppController.swift`: `commitComposition()` первой строкой в
`runFind` (:1563, общий для Next/Previous) и в `replaceAction` (:1576) /
`replaceAllAction` (:1596) — до `flushFindQuery`/`flushFindRefresh`.
Причина: панель Find — отдельное окно, клик по её полю/кнопке не делает
`resignFirstResponder` у `EditView`; `replaceSpan`/`replaceMatches` меняли
документ при живой composition-группе, `markedText` оставался на старых
координатах, и последующий commit удалял байты по устаревшему диапазону.
`presentFindPanel` уже коммитит (:1540).

Автотеста нет: `AppController` не входит в тест-таргеты. Live (Kotoeri):
панель Find → composition в редакторе → клик в Replace-поле → Return:
замена одна, состав не теряется и не удваивается.

### 2. P2: periodic recovery не коммитит состав — fix

`app/AppController.swift:558-565` (`flushRecovery`): `commitComposition()`
только для `.background`/`.sessionEnd`; для `.periodic` снимок берётся
как есть (marked text уже в документе, `capturePersist` корректен; правка
группы не мешает сериализации байт). Для deactivation/logout commit
остаётся: input-сессия там заканчивается, текст надо зафиксировать до
снимка.

Тест авто нет (`test_recovery_mac` не знает про IME); проверка — live с
паузой >3 с в середине состава.

### 3. P3: потеря key окна — `discardComposition` + notify context

Простого `state.unmarkText()` недостаточно: `NSTextInputContext` не
узнаёт о конце состава и IME продолжает сессию (это и есть механизм
P2-2). Добавить `EditView.discardComposition()`:
`inputContext?.discardMarkedText()` (SDK: клиент обязан очистить
marked range), затем `state.unmarkText()` + `afterCommand`, если состав
ещё жив. `AppController.windowDidResignKey`: если ушло key **главное**
окно — `discardComposition()` (панель Find/алерт; `findPanel.delegate`
тоже AppController, поэтому проверка `key === window`).

Тем же вызовом дополнить `workspaceSessionResigned`/`workspaceWillPowerOff`
(:623-632) после `flushRecovery(.sessionEnd)` — fast user switching
оставляет процесс живым, а input-сессию надо закрыть и на стороне IME.
Меню/системные панели key-окно не меняют; двойной commit с
`applicationDidResignActive` идемпотентен (`hasMarkedText`).

Live: composition → клик в поле Find (без Return) → `hasMarkedText ==
false`, текст на месте; вернуться и набрать следующую кану — прежний
текст не дублируется.

### 4. P3: `replacementRange` в `setMarkedText` — fix

`edit/EditState+Composition.swift`: `setMarkedText(_:replacing:)` с
необязательным `NSRange` (байтовые координаты, дефолт nil — 16 вызовов
в тестах не трогаем). Первый вызов, полная спецификация:

1. `if text.isEmpty { return cancelMarkedText() }` — остаётся первой
   веткой (отмена с диапазоном не должна удалять текст).
2. `markedText != nil` → `replaceMarkedText`, replacementRange
   игнорируется (фиксируем тестом текущее поведение).
3. Валидный диапазон (`location != NSNotFound`, `location >= 0`,
   `length >= 0`) → `clampedByteRange` + `bytePosition`; `p0..p1`.
   Пустой диапазон с валидной позицией — состав начинается в p0, без
   удаления (отличать от `NSNotFound`).
4. `dropBlock()` при BLOCK; `brd_view_clear_selection` — обязательно:
   `brd_edit_set_caret` выделение не снимает.
5. `compositionMark` — до `openGroup`; группа открывается до удаления.
6. Удаление — `coreEdit { brd_doc_delete_range }` + `noteEdit(del)`, как
   в `deleteMarkedRange`: sibling-note, wrap и сканы должны увидеть
   правку. Каретка ставится в p0; `col0` marked-диапазона брать из
   **фактической** каретки после `setCaret` (core снапит к границе
   кластера), не из байтового p0.
7. `base` — `byteOffset(row: startRow, col: 0)` уже после удаления
   (начало строки p0 не сдвигается: удаление начинается в p0);
   затем `materializeVirtualPad` и `composeInsert`, `markedText` от
   startRow/startCol до каретки после вставки.
8. Невалидный/`NSNotFound` диапазон → прежний путь
   (выделение/каретка).

Невалидный путь не должен оставлять открытую группу при ошибке core
(closeReplaceGroup, как сейчас).

`EditView.setMarkedText` передаёт `replacementRange` в EditState;
`selectedRange` по-прежнему не рендерится — явно backlog
(`memo/facts-macos.md:91`). `insertText` внутри состава по-прежнему
игнорирует replacementRange — фиксируем тестом текущее поведение.

Тесты:
- `test_edit_mac`: диапазон 0..5 в `hello world` → `abc world`, marked
  0..3, cancel одним undo возвращает `hello world`; commit — одна запись
  истории; пустой диапазон в позиции 3 → вставка в конец; снап к
  границе кластера (диапазон внутри эмодзи не режет кластер); range при
  живом составе игнорируется.
- `test_view_mac`: EditView-обвязка — `setMarkedText` с
  replacementRange заменяет диапазон (без EditState-only теста).

### 5. P3: `substring` — байт-в-байт, частичные EOL, пустые строки — fix

`EditState+Composition.swift:365-399`: текущий цикл (а) всегда кладёт
`\n` при EOL-ширине 2, (б) `guard let ptr else { break }` обрывает
выдачу на пустой строке (ptr == NULL, len 0), при этом `actual`
обещается полным. Переписать на байтовый проход:

- `start/end` из `clampedByteRange`; `actual` = реально отданные байты
  (`off - start`), не запрошенная длина.
- Для строки: отдать пересечение `[off, end)` с байтами строки; пустая
  строка/`ptr == NULL` — пропустить контент, EOL обработать.
- EOL отдавать исходными байтами: `\r\n` / `\r` / `\n`; если диапазон
  начинается/кончается в середине CRLF, отдать только попавшую половину
  (`\r` или `\n`); cap 4096 тоже может резать EOL — отдавать только
  влезающие байты.
- Для валидного ASCII/UTF-8 без escape'ов байтовая длина строки теперь
  совпадает с `actual`; для не-ASCII/escape-байтов это по-прежнему
  приближение (координаты протокола — байты, не UTF-16) — фиксируем как
  известное, не как «полную согласованность».

Тесты `test_edit_mac`: `"a\r\nb"` — `(0,2)` → `"a\r"`, `(2,2)` → `"\nb"`,
`(0,4)` → `"a\r\nb"`; LF/CR-аналоги; диапазон через пустую строку
(`"a\n\nb"`) отдаёт весь текст и `actual == 4`.

### 6. P3: двойная пересборка опций Find — fix

`FindController`: счётчик `collectCount` (инкремент в `collect()`),
флаг `batching`, метод `setOptions(matchCase:wholeWord:)` — оба сеттера
без пересборки + один `rebuild()`. `AppController.findOptionsChanged`
(:1610-1615) зовёт его. Прямые сеттеры остаются для тестов.

Тест `test_find_mac`: после `setOptions` дельта `collectCount == 1`,
после двух прямых сеттеров — 2; total/поведение совпадают.

### 7. P3: guard в `matchRects` — fix

`EditView.swift:559`: `guard first < last else { return ([], nil) }` в
начале. Trap достижим: `max_scroll_v` добавляет `ES_V_SCROLL_MARGIN_ROWS`,
на 1–2-строчном viewport `v_scroll` может превысить `totalRows`; non-wrap
ветка делает `first..<last` без проверки. Остальные циклы draw уже
защищены; `first` в draw не клампим (сдвинул бы картинку) — guard
достаточен. Автотест не пишем (приватный метод), проверка — гейт.

### 8. P3: видимая ошибка Replace при OOM — fix

`FindController.replaceAll`: при провале `state.replaceMatches` вернуть
`-3` (сейчас 0, и `replaceAllAction` считает это успехом), обновить
комментарий контракта (:152-155). `AppController.reportReplaceFailure`:
для `.editFailed` писать в `findStatus` `"Replace failed"` (beep
сохраняется). Сообщение живёт до следующего `updateFindStatus` — это
транзиентная ошибка, так и задумано. Пакетная замена/кап — backlog.

Тест `test_find_mac`: collect-failure seam уже даёт `-3`; добавить
проверку контракта возврата для провала замены через существующий
`replaceMatches` (если достижимо) либо оставить collect-путь и отметить
сообщение как UI (AppController не тестируется).

## Тесты и гейт

- `test_edit_mac`: replacementRange (5 кейсов), `substring` CRLF/LF/CR,
  частичные EOL, пустая строка.
- `test_view_mac`: EditView-wiring replacementRange.
- `test_find_mac`: `setOptions` с `collectCount`, контракт `-3`.
- `./build.sh Debug`; `ctest --test-dir build -LE perf` (**76/76**);
  strict perf (**2/2**). Release/Asan — по указанию.
- Live (автор): Kotoeri — пауза >3 с в составе; панель Find/Replace при
  живом составе; потеря key → состав зафиксирован, следующая кана не
  дублирует; `flo exit: 0`.

## Оценка и риски

M: 4 файла кода (`AppController`, `EditView`, `EditState+Composition`,
`FindController`) + 3 теста + факты. Риски: `discardMarkedText` в
`windowDidResignKey` может срабатывать чаще ожидаемого (панель/алерт/
Cmd+Tab — проверить живьём); `replacementRange` в байтовых координатах
(снап к кластеру, пустой диапазон); `substring` — поведение IME с
`\r\n` в контексте (при отторжении живьём вернуть нормализацию с
сужением `actual`); `-3` при провале замены меняет контракт
`replaceAll` (тест/комментарий).

## Результат реализации (2026-12-15)

- **Код.** `runFind`/`replaceAction`/`replaceAllAction` зовут
  `commitComposition()`; `flushRecovery` коммитит состав только для
  `.background`/`.sessionEnd`; `EditView.discardComposition` =
  `inputContext.discardMarkedText` + unmark; `windowDidResignKey` зовёт
  его **только когда key забрала наша панель Find**
  (`let panel = findPanel, NSApp.keyWindow === panel`);
  `workspaceSessionResigned`/`workspaceWillPowerOff` зовут discard после
  recovery. `setMarkedText(_:replacing:)` удаляет диапазон внутри
  группы со снапом концов к кластерам, пустой диапазон стартует состав
  в своей позиции; `EditView.setMarkedText` передаёт `replacementRange`.
  `substring` отдаёт EOL/частичные CRLF/пустые строки байт-в-байт,
  `actual` = реально отданные байты. `FindController.setOptions` +
  `collectCount`, `replaceAll` возвращает `-3` и при провале замены;
  `matchRects` получил guard `first < last`; `reportReplaceFailure`
  показывает `"Replace failed"`.
- **Тесты.** `test_edit_mac`: `testMarkedReplacement` (replace/cancel/
  commit/пустой диапазон/снап к флагу/игнор range при живом составе),
  `testSubstringEOL` (CRLF/частичные EOL/CR/LF/пустая строка).
  `test_view_mac`: `testMarkedTextReplacementRoute`. `test_find_mac`:
  `testOptionsBatch` (1 collect против 2). Гейт: `./build.sh Debug`,
  **76/76**, strict perf **2/2** (дважды: до и после live-правки хука).
- **Живая IME-приёмка (Kotoeri Hiragana через TIS, стенд PID 41199,
  изолированные `BRED4_RECOVERY_DIR`/`CFFIXED_USER_HOME`, CUA):**
  - состав `にほん` пережил паузу 5 с (recovery-контейнер записан),
    продолжился `ご` до `にほんご` без дублей — P2-2 закрыт;
  - Space → окно кандидатов → Return зафиксировал кандидата без лишнего
    перевода строки;
  - Cmd+G во время состава зафиксировал его и открыл панель Find, без
    дублей — P2-1 (find-путь) закрыт;
  - панель Find забрала key при живом составе: состав зафиксирован
    через `discardMarkedText`, текст цел; возврат в редактор и новая
    кана не затёрли прежний текст;
  - Quit → `flo exit: 0 live blocks, 0 bytes`, процессов не осталось,
    input sources восстановлены побайтово (enabled/selected совпадают).
- **Найдено живьём (исправлено до коммита).** Безусловный
  `windowDidResignKey → discardComposition` ломал окно кандидатов IME:
  оно принадлежит другому процессу, key уходит туда, `discardMarkedText`
  закрывал кандидатов, а Return проваливался в редактор как перевод
  строки. Хук сужен до «key у нашей панели Find»; попутно поймана
  ловушка `nil === nil` (без `let panel = findPanel` условие срабатывало
  при `findPanel == nil`). В логе quit видна строка AppKit
  `error messaging the mach port for IMKCFRunLoopWakeUpReliable` —
  teardown input context, краша нет.
- **Остаток.** `selectedRange`/клаузулы IME не рендерятся (backlog);
  `replacementRange` внутри живого состава игнорируется (закреплено
  тестом); пакетная замена Replace All (кап/пик памяти) — backlog.
