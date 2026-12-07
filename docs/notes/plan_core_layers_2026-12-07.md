# План D1: policy-тест слоёв ядра

Источник: `handoff_core_fixes_2026-12-07.md` §5 п.6 (D),
`plan_core_fixes_2026-12-07.md` §D1. C4 (подструктуры `BrdDoc`) отложен:
это ~1000 обращений к полям по всем слоям ради читаемости; план сам
допускает отсрочку. Policy-тест даёт больше: он фиксирует направления
зависимостей после разрезов C1 и защищает их от случайных обходов.

## 0. Модель слоёв

| Слой | Файлы (по префиксу имени) |
|---|---|
| 0 — фундамент | всё остальное в `src/core/**`: pool/alloc/oom, file, codepages, detect, sesc, clip, gap, history, unicode tables, eaw, invis, width(+table), cluster, deriv, grid, wrap, word, indent, fold, search, ini, mru, find_prefs, `lex/*`, `diag/*` |
| 1 — документ и бэкенды | `brd_doc*`, `brd_save*`, `brd_snapshot*`, `brd_print*` (включая `brd_print_row.h`), `brd_view*` (включая `brd_view_persist.h`), `brd_series*`, `brd_glyphs*` |
| 2 — состояние правки | `brd_edit_*` (state/move/wrap/block/clip/find/persist/core + internal header) |

Правило: `#include` разрешён только в файл своего или более низкого
слоя. Слой 0 не включает документ/бэкенды/правку, слой 1 не включает
правку, слой 2 может всё.

## 1. Baseline-исключения (8 рёбер)

Текущие «вверх» include'ы, которые модель обязана разрешить явно:

```
brd_bracket.h  -> brd_doc.h
brd_deriv.h    -> brd_doc.h
brd_grid.h     -> brd_doc.h
brd_mru.h      -> brd_view_persist.h
brd_search.h   -> brd_doc.h
brd_wrap.h     -> brd_doc.h
diag/brd_diag.h -> brd_doc.h
lex/brd_lex.h  -> brd_doc.h
```

Это типовые зависимости «фундамент берёт структуру `BrdDoc`»; менять
их в D1 нельзя. Новое ребро вверх — только через осознанное добавление
в baseline.

## 2. Что делает тест

`tests/check_core_layers.cmake` (по образцу `check_fs_policy.cmake`):

- `file(GLOB_RECURSE)` по `src/core/*.c` и `*.h`;
- для каждого файла парсит `#include "..."`, разрешает include в
  существующий core-файл (`core/` префикс, относительный путь или
  basename), иначе пропускает;
- определяет слой по имени (таблица §0);
- `source_layer < target_layer` и пары нет в baseline → violation;
- печатает все нарушения и падает;
- CMake ≥ 3.28 (`cmake_minimum_required`), как остальные policy-скрипты.

Регистрация в ctest: `core_layers`, labels `fast;policy`, TIMEOUT 60.

## 3. Проверка

- `ctest -R core_layers` — зелёный на текущем дереве (324 ребра, 8
  исключений).
- Негативная проверка: временно добавить `#include "brd_edit_state.h"`
  в `brd_grid.c` → тест падает; убрать.
- Полный Debug `ctest -LE perf` (63 теста) и DebugAsan (51 тест —
  policy-тест ОС-независим).

## 4. Что не входит

- SCC/циклы как отдельная проверка: в слоистой модели любой цикл
  содержит ребро вверх; новые рёбра вверх запрещены, существующие
  зафиксированы. Отдельный SCC-анализ — если baseline начнёт расти.
- C4, D2 (UBSan), D3 (soak) — отдельными циклами.

## 5. Статус (2026-12-07)

D1 выполнен:

- `tests/check_core_layers.cmake` — слои 0/1/2, baseline из 8 рёбер,
  нормализация include'ов `core/...` и относительных, резолв basename
  с ошибкой на неоднозначность.
- Негативная проверка: `#include "brd_edit_state.h"` в копии
  `brd_grid.c` роняет тест с парой `brd_grid.c -> brd_edit_state.h`;
  без include тест зелёный.
- Зарегистрирован в ctest как `core_layers` (`fast;policy`, TIMEOUT 60).
- Гейты: Debug `ctest -LE perf` **63/63**, DebugAsan **51/51**.
- C4 (подструктуры `BrdDoc`) осознанно отложен: ~1000 обращений к
  полям во всех слоях, выигрыш только в читаемости; policy-тест уже
  фиксирует направления зависимостей. Следующий кандидат — D2 (UBSan).
