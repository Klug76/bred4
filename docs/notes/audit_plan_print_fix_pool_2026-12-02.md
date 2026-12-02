# Аудит плана шага 1 (приватный пул снапшота) — 2026-12-02

Проверка `plan_print_fix_pool_2026-12-02.md` против кода до реализации.
Ссылки — `файл:строка`.

## 1. Подтверждено

- **Единственная pool-аллокация клона — `BrdLine[]`.**
  `brd_doc_from_snapshot` → `brd_doc_from_file`: `FLO_ALLOC_RESERVE(...,
  need, reserved)` (`brd_doc.c:752-763`); `brd_history_init` только
  обнуляет (`brd_history.c:9-13`), gap/deriv на свежем клоне отсутствуют
  (`brd_doc_close` вызывает `brd_gap_destroy`/`free_deriv` только при
  непустых полях, `brd_doc.c:781-785`), `free_deriv` освобождает
  malloc-структуры (`brd_deriv.c:27-33`), lex — malloc/realloc
  (`brd_lex_spans.c:5-38`, `brd_lex_vm.c:2325-2349`). Значит
  `brd_doc_line_array_bytes(line_count)` + запас покрывает пул.
- **`brd_doc_line_array_bytes` возвращает именно reserved-размер**
  (`(n + n/8) * sizeof(BrdLine)`, `brd_doc.c:716-722`) — в плане его
  нужно считать резервом и уже из него выводить MB (см. §2.1).
- **Guard от переполнения пула безопасен**: `brd_doc_from_file` при
  `reserved > flo_avail(pool)` возвращает NULL с OOM-отчётом
  (`brd_doc.c:754-762`), не abort. Недобор размера даёт честный отказ
  create, а не фатальное исчерпание.
- **`flo_pool_create` требует mb ≥ 1**: `max_flo_pages = mb*1MB/PAGE`
  (`flo_pool.c:610-627`); формула `reserved/1MB + 2` всегда ≥ 2.
  Резерв VA ленивый, commit идёт на `flo_alloc` (`flo_pool.c:629-655`,
  `710-720`).
- **`VMemOps` доступен в `brd_print.h`** транзитивно:
  `brd_doc.h:4` включает `flo_pool.h`; core-purity не нарушается
  (`brd_print.c` не тянет платформенных заголовков).
- **Все вызовы `brd_print_layout_create`** — `win_print.cpp:387`,
  `test_print_win32.c:151`, `test_brd_print.c` (14 мест). Других нет.
- **`win_vmem.h` без `extern "C"`** (`win_vmem.h:11`), а
  `win_print.cpp` — C++ TU. Добавление guard'ов безопасно: заголовок
  включают только C-файлы (`win_dlg_open.c`, `win_main_internal.h`,
  `win_vmem.c`, `test_vmem.h`).
- **Порядок destroy**: `brd_doc_close` требует живой пул
  (`flo_free(doc->pool, ...)`), `brd_file_close` работает с malloc;
  пул можно уничтожать сразу после `brd_doc_close`. `create_cleanup`
  уже читает `clone->file` до `doc_close` (`brd_print.c:40-46`) —
  пул добавляется последним.
- **Пустой документ**: `brd_doc_snapshot`/clone создаются и для `""`
  (rows=0); приватный пул просто освобождается в destroy. Отдельной
  ветки не нужно.
- **Регрессионный тест детерминирован**: на старом коде после
  `flo_pool_destroy` клон лежит в освобождённом VA, первый же
  `brd_print_row_at`/`line_bytes` даёт AV; на новом — зелёный.
  Локальный пул в тесте не пересекается с fixture-пулом
  (`test_brd_print.c:27-44`), двойного destroy нет.

## 2. Правки плана (внесены до реализации)

1. **Именование размера**: `reserved =
   brd_doc_line_array_bytes(doc->line_count)`, `mb = reserved/1MB + 2`
   (не `need`): функция возвращает резерв, а не полезную длину.
2. **Пул уничтожать на всех путях отказа** create, включая
   `brd_doc_from_snapshot == NULL` (пул уже создан) и `calloc(layout)`;
   в `create_cleanup` добавить параметр `FloPool *own_pool`.
3. **`vmem == NULL` — невалидные аргументы**: добавить кейс в
   `InvalidArgsNull`; никакого fallback на `doc->pool` (иначе P0-путь
   остаётся живым).
4. **Контракт в `brd_print.h`**: явно разделить «использование layout'а —
   один поток за раз» (create/destroy — нет; destroy безопасен с любого
   потока, пул приватный) и добавить `#include "flo_pool.h"` явно.
5. **`win_vmem.h`**: добавить `extern "C"`-гарды (стиль `win_log.h`),
   а не оборачивать include в `win_print.cpp`.
6. **Тест A1**: создать локальный пул, не fixture; после destroy layout
   уничтожить; проверить `rows/row_at/line_bytes/page_count` после
   `flo_pool_destroy`; отдельно пустой документ.
7. **`test_print_win32`**: меняется только `layout_of` (4-й аргумент);
   `POOL_LEAK_CHECK` проверяет fixture-пул и приватный пул не увидит —
   это ограничение теста, не кода; отметить в отчёте, отдельный счётчик
   пулов не вводим.
8. **Риск памяти зафиксировать в фактах**: клон коммитит свой
   `BrdLine[]` (как и документ), для гигантских документов прежний
   общий 512-MB пул мог отказать раньше; теперь печать возможна, но
   память удваивается. Поведение осознанное.

## 3. Открытые вопросы, закрытые проверкой

- **Не сломается ли `brd_doc_from_snapshot` на приватном пуле меньшего
  размера?** Нет: guard в `brd_doc_from_file` возвращает NULL; при
  `mb = reserved/1MB + 2` свободного места заведомо больше `reserved`.
- **Не нужен ли `brd_doc_set_tab_size(clone)` в этом шаге?** Нет, это
  A17 (P3), отдельный шаг; на painter не влияет.
- **Не пересекается ли приватный пул с `flo exit`-проверкой?** Нет:
  `flo_live_state(g_pool)` считает только пул документа; приватные пулы
  в него не входят (и не должны).
- **Не появится ли новый фатальный OOM?** Только commit при `flo_alloc`
  в приватном пуле — тот же объём, что уже закоммичен под документ;
  при нехватке физической памяти FloPool по контракту абортит. Прежний
  общий пул в этом случае мог отказать guard'ом; разница — только для
  документов, занимающих больше половины 512-MB пула (осознанный
  размен, отметить в фактах).

## 4. Вердикт

План согласован с кодом; правки §2 внесены. Реализация: сигнатура
`brd_print_layout_create(..., const VMemOps *vmem)`, приватный
`FloPool` в `BrdPrintLayout`, обновление всех вызовов и регрессионный
тест A1. Затем Debug + fast; Release/Asan/gate — в конце серии шагов.
