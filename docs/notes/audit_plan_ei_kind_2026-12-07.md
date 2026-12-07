# Аудит плана C2b — 2026-12-07

Проверка `docs/notes/plan_ei_kind_2026-12-07.md` против кода до начала
работ. Блокирующих дефектов нет; уточнены границы и места тестов.

## 1. Что подтверждено

- **Инвентарь производителей.** Все места, задающие флаги семейства:
  `brd_doc_undo.c` (4 range, 1 prefix, 1 series, 1 block, 5 single),
  `brd_edit_core.c` (`es_range_ei`/`_len`, `es_applied_group_ei`,
  `es_wrap_rows_ei`, inline single-len в txn-finish), `brd_doc_series.c`
  (2 series), `brd_doc_block.c` (1 block), `brd_doc.c` (1 prefix,
  строки ~2265–2272), `win_edit_edit.c` (`range_ei`, `range_ei_len`,
  `nei`, `rnet`). Других мест с `is_* = true` в репозитории нет.
- **Swift и TTY** не собирают EI вручную: `BrdEditInfo()` создаётся
  zero-init и передаётся в `brd_doc_*` по указателю; флаги/kind не
  пишутся. Новое поле enum безопасно; `build.sh` сбрасывает Swift-.o
  при изменении core-заголовков.
- **Нет позиционных инициализаторов** `BrdEditInfo` (все — designated
  или `{0}`), нет `sizeof(BrdEditInfo)` и сериализации структуры.
  Добавление поля в конец ничего не ломает.
- **`win_edit_internal.h`** объявляет `range_ei`/`range_ei_len` — поэтому
  обёртки сохраняются, их тела переводятся на `brd_ei_range*`. То же для
  `es_range_ei` в `brd_edit_state_internal.h`.
- **Валидатор** уже вызывается в debug из `brd_view_apply_edit` и
  `apply_edit_point`; расширение правил не требует новых вызовов.

## 2. Уточнения и правки плана

### 2.1. Вырожденное удаление в undo range

В `brd_doc_undo.c` для `DELETE_RANGE`/`INSERT_RANGE` при одной строке
`delta_cols = -(int)last_len`. Если `last_len == 0` (нулевое удаление),
получается `0`; потребитель по знаку трактует это как INSERT.
`brd_ei_range(..., is_insert=false)` всегда даёт `-1`, то есть DELETE.
Это расхождение только в вырожденной no-op операции; тем не менее при
миграции нужен тест undo/redo same-line диапазона, чтобы подтвердить,
что поведение не изменилось. Если тест поймает разницу в наблюдаемом
результате — сохранить старую формулу в producer'е, не через
конструктор.

### 2.2. `range_len_known` и LEGACY

`brd_doc.c:1459` (overwrite) не входит в список миграции и останется
`LEGACY` с `range_len_known`. Правило валидатора должно разрешать
`range_len_known` при LEGACY без prefix/series/block — в плане это уже
так; при реализации не требовать `kind == SINGLE`.

### 2.3. Тесты серий/блоков живут в `test_brd_search`

`brd_doc_replace_block` и серийные replace-функции покрыты в
`test_brd_search.c` (`ReplaceBlock*`), а не в `test_brd_doc.c`; проверки
`kind` для series/block добавлять туда. `IndentRange` — в
`test_brd_doc.c`.

### 2.4. Имя семейства и значения enum

`BRD_EI_*` в коде не занято. Значения фиксируем явно:
`LEGACY = 0`, далее по одному; никаких битовых масок — `kind` это тег
семейства, bool-поля остаются зеркалами до C2c.

### 2.5. Строгость валидатора

Правила «`line_deltas` только с prefix» и «`range_len_known` не с
prefix/series/block» не ломают существующих производителей: `line_deltas`
ставит только prefix (`brd_doc.c`, `brd_doc_undo.c`), `range_len_known` —
range/single. EI копируется целиком (`wrap_ei = ei`, `c->v[c->n] = *ei`),
флаги и payload переезжают вместе, поэтому проверки согласованности
семьи не дадут ложных срабатываний.

## 3. Порядок реализации

1. Enum + поле + конструкторы + расширенный валидатор.
2. Тесты конструкторов и негативных комбинаций в `test_brd_view`.
3. Миграция core-производителей (`brd_edit_core.c`, `brd_edit_clip.c`
   через обёртки) и `brd_doc_series/block/undo`, `brd_doc.c` prefix.
4. Тесты `kind` у производителей и undo.
5. Win32-часть (`win_edit_edit.c`) — правка + отметка, что проверка
   только Windows-сборкой.
6. Гейт: Debug `ctest -LE perf`, DebugAsan.

## 4. Риски после правок

- **Windows-компиляция** win-файла не проверяется на mac; правки
  минимальны (тела двух обёрток + два инициализатора).
- **Вырожденный range** — см. 2.1; тест обязателен.
- **C2c** (снятие bool-зеркал и LEGACY, `switch (kind)` у потребителей)
  остаётся отдельным этапом; в C2b потребители не меняются.
