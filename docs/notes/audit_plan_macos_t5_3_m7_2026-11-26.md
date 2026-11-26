# Аудит плана M7: find на BrdEditState (macOS) — 26.11.2026

Проверка `plan_macos_t5_3_m7_2026-11-26.md` против кода 26.11:
`FindController.swift`, `EditState+Editing.swift`, `brd_edit_state.c`
(5598-5820), `brd_search.{c,h}`, `test_find_mac`/`test_edit_mac`.
Метод: сверка каждого пункта плана с контрактами core и с тем, что
реально проверяют тесты. Blocker'ов нет; два major-замечания по
корректности кэша и стоимости, остальное — уточнения.

## 1. Итог

План верен по границам (find/replace разделены, подсветка остаётся
платформенной, `find_live`/`find_state` не нужны). Требуют правки:
полнота `find_clear` (кэш-хит ядра различает только версию
документа), контракт `current` при replace, и явная фиксация
стоимости полного подсчёта на каждое F3.

## 2. Находки

### M7-A (major, план исправлен) — `find_clear` нужен шире, чем rebuild

**Было в плане.** `findClear` только в `rebuild`/`setFindRange`/
`clearFindRange`/`invalidate`.

**Проблема.** `brd_edit_find` выбирает стартовую точку по
`find_fresh` — это только `find_hit_version == content_version`.
Смена query/flags/range документ не меняет, поэтому без явного
`brd_edit_find_clear` следующий поиск начнётся «после» хита другого
запроса: ранг и первый хит поедут. Пустой query в `find()` тоже
должен гасить хит.

**Исправление.** `findClear` зовётся: `rebuild` (query/flags),
`setFindRange`, `clearFindRange(rebuild: false)`, `invalidate`,
ранний выход `find()` при пустом query, а также после успешного
`replaceCurrent`/`replaceAll` ( edit поднимает версию, но явный
clear делает контракт очевидным).

### M7-B (major, принято осознанно) — F3 становится O(n)

`brd_edit_find` всегда считает `total` через `brd_find_search`
(полный проход). Старый mac звал `brd_find_next` (остановка на хите),
а `total` брал из уже собранного списка. После перевода каждое
нажатие F3 — полный проход; на больших файлах это заметнее.
Win ведёт себя так же; `test_perf_mac` find не меряет.
**Решение:** принять win-паритет; отметить в memo как известную
стоимость, вернуться только если приёмка покажет проблему.

### M7-C (major, план исправлен) — `current` computed и replace

Если `current` — computed из `brd_edit_find_hit`, то после правки он
гаснет сам (версия изменилась). Но `replaceCurrent`/`replaceAll`
сейчас явно ставят `current = nil; rank = 0` — эти присваивания
надо убрать (computed), иначе код не соберётся. `rank` после
replace остаётся 0, `total` обновляет `collect`.
Тесты `find.current?.row` продолжат работать.

### M7-D (minor, план исправлен) — контракт capped collect

`brd_find_collect_capped` отдаёт `out_count` = сохранённые (≤ cap),
`out_total` = полное число. Массив берём ровно `out_count`, `total`
— `out_total`; не `min(count, cap)` (это уже сделано ядром).
При OOM/невалидном query функция возвращает `false` — как сейчас:
список пуст, `collectFresh = false`.

### M7-E (minor, план исправлен) — `goToDiagnostic` и span в тестах

Core-команда возвращает только bool. `testDiagnostics`/
`testDiagnosticsWrap` проверяют `caret_row == span.row` — они должны
прочитать ожидаемый span `brd_diag_next` до команды. `EditView` уже
вызывает `afterCommand` после успеха; core внутри команды делает
`finish_caret` — двойной finish идемпотентен, менять `afterCommand`
не нужно.

### M7-F (minor, план исправлен) — reveal многострочного матча

`brd_edit_select_match` зовёт `brd_edit_reveal_match`, который под
wrap умеет показывать обе visual-строки матча. Старый mac скроллил
только по каретке. Ожидаемый diff — лучше; тесты скролл не
проверяют. Добавить в `testMultiLinePattern` проверку, что после
`next()` каретка внутри viewport (`caretVisualRow` в
`[v_scroll, v_scroll+rows)` при заданном viewport).

### M7-G (minor, план исправлен) — мёртвых обёрток не добавлять

`brd_edit_find_live`/`brd_edit_find_state` не используются: у mac нет
incremental-search и F3-кэша в статусе. Оставляем только `find`,
`findHit`, `findClear`. Строку «find/live» в общем плане T5.3
считать закрытой как N/A на mac.

### M7-H (проверено, без правок)

- `brd_find_search` и `brd_find_next` дают одинаковые hit/rank
  (заголовок `brd_search.h`), range/wrap-семантика совпадает с
  текущим mac-кодом.
- `brd_edit_find` при `wrap=true` делает второй проход внутри range —
  поведение `testFindInSelection` сохраняется.
- Core `select_match` сбрасывает BLOCK и переводит выделение в stream
  так же, как платформенный `selectMatch`.
- `replaceAll` по-прежнему требует полный `brd_find_collect` (все
  хиты, не capped) — план это учитывает.

## 3. Правки, внесённые в план

1. §1.2/§1.4: `findClear` расширен (см. M7-A).
2. §1.3: контракт capped collect (M7-D).
3. §1.2: `current` computed, убрать присваивания (M7-C).
4. §0/§3: стоимость F3 зафиксирована как принятый diff (M7-B).
5. §2 M7b: тесты diagnostics читают span заранее (M7-E).
6. §2 M7a: добавить reveal-проверку в multi-line test (M7-F).
7. §1: `find_live`/`find_state` — N/A (M7-G).
