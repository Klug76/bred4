# Handoff: T5.3 M7 mac — find и diagnostics на core — 26.11.2026

Состояние `main` — `9c391dd` плюс коммит M7-документов. **M7 закрыт:**
навигация next/previous, подсветка и переходы к ошибкам идут через
ядро; replace остаётся платформенным. Дальше — **M8 (уборка, Release,
ASan, живая приёмка)**. План среза:
`plan_macos_t5_3_m7_2026-11-26.md`; аудит плана —
`audit_plan_macos_t5_3_m7_2026-11-26.md`.

## 1. Что сделано

### M7a — навигация и подсветка

- `EditState.find(_:backward:wrap:restart:)`/`findHit()`/`findClear()`
  — обёртки `brd_edit_find`/`brd_edit_find_hit`/`brd_edit_find_clear`.
- `FindController.find` целиком на core: собственный edge/wrap-проход
  и `brd_find_next` удалены; `rank`/`total` из `BrdEditFind`,
  `current` — computed из кэш-хита ядра.
- `collect` → `brd_find_collect_capped` (кап `highlightCap = 20000`):
  `matches` = `out_count`, `total` = `out_total`; нулевой результат
  теперь `collectFresh = true`.
- `findClear` зовётся при смене query/flags/range, в `invalidate`,
  раннем выходе `find` с пустым query и после successful replace.
- Платформенные `selectMatch`/`same` удалены; ядро само делает
  select+reveal. `testMultiLinePattern` дополнен reveal-проверкой;
  `bench_search` typing-путь переведён на capped collect.

### M7b — diagnostics

- `goToDiagnostic` → `brd_edit_cmd` `NEXT_ERROR`/`PREV_ERROR`,
  возвращает `Bool`; ручная установка каретки/выделения удалена,
  ядро делает select+reveal+finish (win).
- `EditView.gotoProblem` — по bool; тесты читают ожидаемый span
  `brd_diag_next` до команды.

## 2. Инварианты и ловушки

- **`find_clear` обязателен** при любом изменении query/flags/range:
  `find_fresh` ядра различает только версию документа, иначе старт и
  ранг считаются от хита другого запроса.
- **`current` не кэшировать** — версия документа гасит хит; replace
  после правки видит `nil`.
- **Capped collect:** `out_count` — сохранённые (≤ cap), `out_total` —
  полное число; не путать в статусе/массиве.
- **F3 стоимость:** `brd_edit_find` считает `total` полным проходом
  (`brd_find_search`); старый mac звал `brd_find_next` (остановка на
  хите). Принят win-паритет; perf-тесты find не меряют.
- **Replace** — платформенный: `replaceSpan`/`replaceMatches`
  (doc-API + P0 + `brd_edit_wrap_note`), `replaceAll` использует
  полный `brd_find_collect` (нужны все хиты).
- **`find_live`/`find_state`** — N/A на mac (нет incremental-search и
  F3-кэша в статусе); не добавлять мёртвые обёртки.
- **`goToDiagnostic`** больше не возвращает span; тестам нужен
  `brd_diag_next` заранее.

## 3. Что осталось (M8)

1. **M8 — уборка и приёмка:** мёртвые поля/функции после миграций,
   `setVspace` → core, OOM-hook на mac (`brd_oom_set_hook`), Release +
   strict perf + ASan, живая приёмка бандла (только с разрешения
   автора). Пересмотреть `ARCHITECTURE.md` при необходимости.

## 4. Проверки

```
./build.sh Debug
ctest --test-dir build -LE perf --output-on-failure
./build/test_edit_mac && ./build/test_view_mac && ./build/test_find_mac
./build/test_monkey_mac
ctest --test-dir build -R test_perf_mac_strict
```

Ожидаемо: `ctest -LE perf` 55/55; `test_edit_state` 164/164;
`test_edit_mac` 41 кейс all ok; `test_find_mac` (8 кейсов + reveal),
`test_view_mac`, `test_session_mac`, `test_render_mac`,
`test_monkey_mac` all ok; strict perf passed.

## 5. Файлы

- **Ядро:** `src/core/brd_edit_state.{c,h}` (`brd_edit_find`/
  `_hit`/`_clear`, NEXT/PREV_ERROR), `brd_search.{c,h}` — без
  изменений в M7.
- **Mac:** `FindController.swift` (core-навигация, capped collect),
  `EditState.swift` (обёртки find), `EditState+Editing.swift`
  (`goToDiagnostic` → cmd), `EditView.swift` (`gotoProblem`).
- **Тесты:** `tests/test_find_mac.swift` (reveal),
  `tests/test_edit_mac.swift` (diagnostics span), `tests/bench_search.c`
  (capped typing).
- **Memo:** `memo/log-macos.md` (M7). Факты T5.3 — после M8.
