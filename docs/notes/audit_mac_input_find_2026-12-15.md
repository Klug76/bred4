# Аудит mac: ввод и поиск (2026-12-15)

**Объём.** Read-only проход по `FindController.swift`, `EditView.swift`
(клавиатура/мышь/IME/find), `EditState` и расширениям
`Movement/Editing/History/Composition/Block/Editing/Persist`, связке
`AppController` find/recovery/окно. Код не менялся.

**Базовая линия.** HEAD `8d97776`, `./build.sh Debug` + `ctest -LE perf`
— **76/76** (код с момента гейта не менялся).

## [P2][LIKELY] IME-состав не завершается на Find/Replace-действиях

- **Локация:** `app/AppController.swift:1555-1608` (`findNextAction`,
  `findPreviousAction`, `replaceAction`, `replaceAllAction`),
  `edit/EditView.swift:1594-1612` (`insertText/setMarkedText`).
- **Суть.** `presentFindPanel`, save/reload/recovery, undo/redo, F8,
  Go to Line и line-команды зовут `commitComposition()`, а четыре
  find/replace-действия — нет. Панель Find — отдельное окно: клик по её
  полю/кнопке не делает `resignFirstResponder` у `EditView` (first
  responder живёт в своём окне), поэтому `state.markedText` и открытая
  composition-группа переживают уход key-окна. `replaceCurrent` /
  `replaceAll` при этом меняют документ; если замена произошла до
  marked-диапазона, его байтовые координаты съезжают.
- **Сценарий.** Панель Find открыта (запрос с прошлого раза) → клик в
  редактор → набор через IME (marked text) → клик в поле Replace панели
  (окно редактора теряет key, composition не снимается) → Return.
  `replaceSpan`/`replaceMatches` вставляют/удаляют байты внутри открытой
  группы, `markedText` остался на старых координатах. Возврат в редактор
  и любой ввод → `insertText` с `hasMarkedText == true` →
  `commitMarkedText` → `replaceMarkedText` → `deleteMarkedRange`
  удаляет диапазон по устаревшим координатам: чужая строка теряет
  байты. Cmd+G путь без правки документа безопаснее, но также двигает
  каретку/выделение внутри живой группы.
- **Исправление.** `commitComposition()` первой строкой в `runFind`,
  `replaceAction`, `replaceAllAction` (или в каждом `@objc`), как в
  `presentFindPanel`/`save`. Это закрывает и сценарий «composition после
  открытия панели».
- **Проверка.** Live Kotoeri: панель → composition в редакторе → Replace
  field → Return; текст должен замениться один раз, composed-строка — не
  потеряться и не удвоиться. Плюс headless-инвариант
  `commitComposition` очищает `markedText` (проверяется существующим
  `testCompositionCancel`-стилем).

## [P2][LIKELY] Recovery-таймер принудительно коммитит IME-состав

- **Локация:** `app/AppController.swift:557-565` (`flushRecovery` зовёт
  `commitComposition()`), `:589-598` (`scheduleRecovery`, 3 с,
  `RunLoop.main` `.common`), `edit/EditState+Composition.swift:66-71`
  (`unmarkText`).
- **Суть.** Каждый шаг состава — реальная правка документа
  (`composeInsert` → `noteEdit`), поэтому `scheduleRecovery` взводится
  на каждом keystroke. Пауза 3 с (типично — выбор кандидата в IME) даёт
  `flushRecovery(.periodic)` → `commitComposition()` →
  `state.unmarkText()` **напрямую**, без `inputContext.discardMarkedText`.
  Клиент сообщает «marked text нет», а input context/IME продолжают
  состав; следующий `setMarkedText`/`insertText` начинает новый состав и
  вставляет весь буфер ещё раз (или с неверным replacement) — возможна
  дубликация уже видимого текста.
- **Сценарий.** Kotoeri Hiragana: набрать «にほん», задержаться на окне
  кандидатов >3 с; recovery-таймер коммитит состав под курсором; выбор
  кандидата даёт второй кусок.
- **Исправление.** Для `.periodic` (и, желательно, `.background`) не
  коммитить: marked text уже лежит в документе, снимок корректен как
  есть; можно отложить снапшот, пока `activePane?.hasMarkedText`.
  `commitComposition` оставить только для `.sessionEnd` (input уже
  заканчивается) — и там при желании сопровождать
  `inputContext?.discardMarkedText()`.
- **Проверка.** Live Kotoeri с паузой >3 с в середине состава: текст не
  дублируется; recovery-контейнер пишется. `test_recovery_mac` не
  покрывает IME.

## [P3][LIKELY] Окно редактора теряет key с живым составом

- **Локация:** `app/AppController.swift:226-234` — обработчик только
  `windowDidBecomeKey`; `edit/EditView.swift:166-180` — commit только в
  `resignFirstResponder`.
- **Суть.** При переходе key на панель/алерт первый респондер окна
  редактора не меняется, composition остаётся в `EditState` (открытая
  группа и marked-диапазон), хотя input context деактивируется вместе с
  key-окном. Это корень P2 выше; вне find/replace правок в таком
  состоянии не бывает, поэтому отдельно — P3.
- **Исправление.** Наблюдать `NSWindow.didResignKeyNotification` для
  окна документа (в `EditView.viewDidMoveToWindow` или в
  `AppController.windowDidResignKey`) и звать `commitComposition()`.
  Альтернатива — тот же commit в `presentFindPanel`/алертах уже есть, но
  key-потеря через другие окна остаётся.
- **Проверка.** Live: composition в редакторе → клик в поле Find
  (без Return) → `hasMarkedText == false`, текст на месте, открытая
  группа закрыта.

## [P3][CONFIRMED] `setMarkedText` игнорирует replacementRange/selectedRange

- **Локация:** `edit/EditView.swift:1607-1612`.
- **Суть.** `replacementRange` (IME требует заменить конкретный диапазон
  — clause commit, повторный старт) и `selectedRange` внутри состава
  отбрасываются: новый состав всегда начинается в каретки/выделении, а
  клаузула не подсвечивается. Уже зафиксировано как backlog
  (`memo/facts-macos.md:91`), при этом усиливает P2 выше: после отмены
  состава без ведома context'а следующий `setMarkedText` с
  replacementRange вставит текст в каретку, а не заменит старый.
- **Исправление.** При `replacementRange != NSNotFound` и погашенном
  составе — `state.replaceText(byteRange:with:)` для замены диапазона,
  затем обычный `setMarkedText`; `selectedRange` пока не рендерить
  (текущая документированная семантика).
- **Проверка.** `test_edit_mac`: состав с replacementRange (несколько
  диапазонов) — текст заменяется, undo одна группа.

## [P3][LIKELY] `substring`: actualRange не соответствует CRLF-нормализации

- **Локация:** `edit/EditState+Composition.swift:365-399`.
- **Суть.** Возвращаемый текст склеивается с `"\n"` (один байт) для
  любого EOL, а `actualRange` считается в байтах исходника, где CRLF — 2
  байта, а escape-последовательности `U+DCxx` — 2–3 байта на один кодпоинт.
  Клиент (autocorrect/dictation, контекст IME) может вычислить
  replacement из длины строки и промахнуться на число пересечённых EOL.
- **Исправление.** Либо возвращать байт-в-байт исходный диапазон (EOL и
  escape'ы как есть), либо сужать `actualRange` до реально отданных
  байт. Сейчас комментарий «line breaks normalize to \n» фиксирует
  поведение, но не согласует его с `actualRange`.
- **Проверка.** `test_edit_mac`: CRLF-документ, диапазон через EOL —
  `actualRange.length ==` числу байт, отданных в строке (или текст
  сохраняет CRLF).

## [P3][CONFIRMED] Смена опций Find собирает список дважды

- **Локация:** `app/AppController.swift:1610-1615` (`findOptionsChanged`),
  `edit/FindController.swift:37-42` (didSet → `rebuild`).
- **Суть.** `matchCase` и `wholeWord` выставляются подряд; каждый didSet
  запускает `rebuild` → полный `collect` (cap 20 000). Один клик по
  чекбоксу — два прохода по документу (на больших файлах заметно).
- **Исправление.** Выставлять оба флага без didSet-пересборки (метод
  `setOptions(matchCase:wholeWord:)` с одним `rebuild`/`invalidate`).
- **Проверка.** Счётчик коллектов в тесте (шов на `findCollect` уже есть
  в контроллере через `state`; можно считать вызовы) — 1 вместо 2.

## [P3][SUSPECT] `matchRects`: Range без guard при `v_scroll > totalRows`

- **Локация:** `edit/EditView.swift:559-635`: wrap-ветка и `spanRects`
  проверяют `first < last`, non-wrap ветка делает
  `for v in first..<last` без проверки.
- **Суть.** `draw` передаёт `first = v_scroll`, `last = min(total, first +
  rows)`. Если scroll временно больше числа строк (документ сжался,
  clamp ещё не прошёл), `first..<last` (lower > upper) — trap Swift.
  Достижимость не доказана: core клампит scroll после правок, install
  сбрасывает view; поэтому SUSPECT.
- **Исправление.** `guard first < last else { return ([], nil) }` в
  начале `matchRects` (как в `spanRects`).
- **Проверка.** Юнит-тест на `draw` с искусственно завышенным
  `v_scroll` и непустым `findHighlights` — без краша.

## [P3][CONFIRMED] Replace All собирает все матчи без капа

- **Локация:** `edit/FindController.swift:157-192`.
- **Суть.** Highlight-кап 20 000 применяется только к подсветке; Replace
  All зовёт `brd_find_collect` без капа и копирует весь список в Swift
  массив. Широкий запрос («e») на большом файле даёт пик памяти в десятки
  миллионов матчей; при OOM (`brd_find_collect` false) UI показывает
  только beep — `reportReplaceFailure` для `.editFailed` не пишет
  сообщения.
- **Исправление.** Заменять пакетами (собирать/заменять порциями, пока
  есть попадания — core op уже принимает массив) и/или показывать
  видимую ошибку OOM вместо beep.
- **Проверка.** `test_find_mac`: collect-fail seam уже есть; добавить
  проверку видимого сообщения (или порционности) на большом фикстуре.

## Проверено и чисто

- **Movement/hit-test:** wrap-ветка (`start_cell` + клик, affinity
  START/END), non-wrap vspace-хвост, sticky goal, `colOfCellWrapped` nil
  для stale-мега-строк, block-режимы (begin/extend/drop/collapse) —
  контракты совпадают с вызовами core, тесты `test_edit_mac` покрывают.
- **История:** `noteEdit` строит note из одного шага (platform-транзакции
  core возвращают один `BrdEditInfo`, `next == nil`); seal во время
  открытой composition-группы **не дробит** undo: `group_start` ставится
  только первому оп-у, а `es_undo_redo` дочитывает группу по `out_more`
  (проверено по `brd_history.c:441-447`, `es_undo_redo`).
- **Composition:** CRLF/CR/LF в `composeInsert` дают один Enter, Tab
  разворачивается в пробелы до стопа, C0 отбрасывается; отмена через
  `brd_doc_history_pos` + undo + `discard_redo` не оставляет записи;
  virtual pad входит в marked-диапазон; `clampedByteRange` не
  переполняет Int.
- **Байтовые координаты:** `byteOffset`/`bytePosition` с anchor-кэшем,
  сброс по version, CRLF-ширина, клампы — без выхода за пределы; `nil`
  только на отрицательном offset.
- **Find:** version-кэш списка и hit, повторный collect после unseen
  правки, cap 20 000 + current вне капа, total из collect/count cache,
  unknown → «—», in-selection range очищается на правке, замена
  multi-line → block path, отказ CR и multi-line match.
- **Clipboard/paste:** одно чтение backend'а, `UInt32`-guard, column
  через core, пустой клип — no-op; `clip_get` остаётся только в
  `BrdEditEnv` (mac-вызовов больше нет).
- **C↔Swift:** `Unmanaged.passUnretained(self)` снимается
  `brd_edit_state_close` в `deinit` до освобождения; callbacks не
  сохраняют указатели; `note` живёт только на время вызова.
- **Split/IME:** смена first responder между панелями коммитит состав
  через `resignFirstResponder`; fan-out note в соседнюю панель идёт
  синхронно.

## Не просмотрено

- `EditView.draw` за пределами find-прямоугольников (рендер/кэши —
  отдельный проход).
- `EditState+Persist` (restore/reload-геометрия) кроме беглого чтения.
- `FindPanel`/меню-билдер целиком, accessibility.
- `AppController` save/open/close (закрыты первым аудитом 15.12).
- Полный core (`brd_doc`, undo, lex) — только контракты, использованные
  mac-слоем.

## Сводка

| Severity | Кол-во | Confidence |
|---|---|---|
| P1 | 0 | — |
| P2 | 2 | 2×LIKELY (один путь подтверждён кодом) |
| P3 | 6 | 4×CONFIRMED, 1×LIKELY, 1×SUSPECT |

**ТОП-3 к исправлению (S/M):**
1. P2 — commit composition в find/replace-действиях (`AppController`):
   S, 3 строки.
2. P2 — не коммитить composition из periodic recovery (`flushRecovery`):
   S, guard/условие по триггеру.
3. P3 — `commitComposition` на `windowDidResignKey` + P3 `setMarkedText`
   replacementRange: S/M, закрывает корень и backlog.
