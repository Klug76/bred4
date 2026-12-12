# Аудит плана этапа 3 (2026-12-12)

Аудит плана `docs/notes/plan_stage3_checkpoint_2026-12-12.md` против кода (независимый проход по
`brd_doc.c`, `brd_deriv.c`, `brd_grid.c`, `brd_cluster.c`, `brd_doc_undo.c`, тестам). Вердикт:
**approve-with-changes** — все три находки реальны, направления фиксов верны, но план в исходном виде
дал бы неполный фикс (2), неполную схему валидности (3) и минимум один тест, падающий и до, и после
правки (1). Ниже — подтверждённые механизмы, поправки и принятые изменения.

## Подтверждение находок и поправки к плану

**1. insert_range и checkpoint — подтверждено, пример в плане неверен.** `insert_range_prepare`
(`brd_doc.c:2250-2337`) и `insert_range_commit` (`:2340-2398`) не зовут `brd_deriv_*`; checkpoint
version-независим (`brd_deriv.h:66-71`), поэтому переживает вставку. Undo/redo действительно идут
через `insert_range_content` (`brd_doc_undo.c:145,197`). Но однострочная вставка 1-байт/1-клетка
перед checkpoint не портит пару (byte, cell): новый байт B получает ту же клетку, что старый байт
B-k, — пример плана (`"xyz"`, ожидание 30004) не падал бы и после фикса. Наблюдаемая порча требует
сдвига клеток относительно байтов; контрпример с TAB подтверждён: строка `a^29998 + "\t" + a^10002`
(default tab 4), checkpoint `(30000, 30001)`, вставка `"x"` в `col 29997` → устаревшая пара даёт
`cell_of_col(30000) == 30001`, истина 30000. Дополнительно: `rebuild_map` сеется из `d->ck_*`
напрямую (`brd_grid.c:164-169`), минуя `brd_deriv_known_cell`; для строк `<= 64K` `cells_bump` →
`brd_grid_line_cells` пере-создаёт end-checkpoint (`brd_grid.c:354-358`), поэтому «checkpoint сброшен»
проверять нельзя.

**2. Junction-guard — подтверждено, фикс неполон.** Guard проверяет только continuation-байт
(`brd_deriv.c:241-247`). `brd_cluster_cp_joins_left` — правильный консервативный предикат
(Extend/ZWJ/RI; false positive допустим по контракту `brd_cluster.h:60-64`), continuation-ветка
обязательна (escape-байты `joins_left` не считает). Поправки: проверку класть внутрь
`ck_byte > 0 && ck_byte < len && lb.ptr` (`brd_sesc_cp_at` читает `p[0]` без проверки avail —
`brd_sesc.c:25-33`); ZWJ после `a` не сливается (нужен ExtPict-контекст, `brd_cluster.c:93-97`),
поэтому ожидание 20000 в плане неверно — true 20002; нужен emoji-ZWJ или RI-кейс. Второй
потребитель checkpoint — ck-seed в `rebuild_map` — должен звать ту же проверку (факторизация или
`brd_deriv_known_cell`), иначе `ensure_map` после вставки знака записывает bogus-landmark и
`cell_of_col(26000)` возвращает 25999 вместо 25998.

**3. Смена tab — подтверждено, схема (version, tab_size) недостаточна.** `d->tab_size` пишется
только в `brd_deriv_new`, `rebuild_map` и `deriv_push` (0 при OOM); walks (`cell_of_col_impl`,
`brd_grid_line_cells_bounded`) передают карту для записи landmarks по версии, не по tab_size, поэтому
могут дописывать новые mark'и в старый массив. Дыра «8→4→8»: после возврата tab_size совпадает, и
предложенные проверки пропускают смешанные mark'и. Минимальный полный фикс — **немедленная очистка marks
в `brd_doc_set_tab_size`** (цикл по строкам уже есть, рядом с `brd_deriv_forget_cell`), а проверки
в `brd_deriv_seed`/`rebuild_map` оставить как defense-in-depth. Тест плана был бы вакуумным без
`brd_doc_set_tab_size(doc, 8)` до первого `ensure_map` (по умолчанию tab 4), а «баговое» 94384
неверно: из-за half-spacing правила (`brd_deriv.c:116-118`) seed берётся от метки
`(byte 32773, cell 131089)`, и запрос даёт ≈143544. Правильные ожидания 78000/70000/80000 остаются.

## Принятые обязательные изменения плана

1. Фикс 2: cp-проверка внутри bounds+lb.ptr; общий валидатор checkpoint'а для `brd_deriv_known_cell`
   и ck-seed в `rebuild_map`; regression на rebuild-обход (`ensure_map` → `cell_of_col`).
2. Фикс 3: `brd_deriv_forget_marks` (новый API) и вызов в `brd_doc_set_tab_size`; проверки tab_size
   в `brd_deriv_seed`/`rebuild_map` — defense; regression «8→4→8».
3. Тест 3: `set_tab_size(8)` до `ensure_map`, `mark_count > 0`, только корректные ожидания.
4. Тест 1: настоящий piece-format blob, TAB-контрпример, без проверки отсутствия checkpoint'а на
   `<= 64K`; undo/redo делать невакуумными (re-note checkpoint'а перед redo).
5. Тест 2: убрать ZWJ-после-`a`; каждый подкейс заново нотит checkpoint; добавить `ck_byte == len`,
   `ck_byte == 0`, emoji-ZWJ/RI.
6. Контракты: `brd_deriv.h` (known_cell/note_edit/marks/seed), комментарий `brd_grid.c:178-183`,
   `brd_doc.h` про `set_tab_size`.
7. Задокументировать деградацию bounded-запросов: после сброса checkpoint'а/консервативного
   false positive `cell_of_col_bounded` может вернуть false до фонового скана — это «unknown»,
   не «неверная клетка».

## Уточнение при реализации

Тест emoji-ZWJ вскрыл вторую половину той же дыры: landmark тоже теряет границу кластера.
`cell_of_col` до вставки записывает mark `(2,4)`, `note_edit` сохраняет метку `b <= edit_byte`,
после вставки ZWJ+emoji `brd_deriv_seed`/`mark_seed` сеются от неё. Принято расширение фикса 2:
общий предикат `brd_deriv_boundary_at(lb, byte)` проверяют и checkpoint, и оба потребителя
landmarks (с откатом к предыдущей метке). Баговое значение до фикса — 2 вместо 0.

## Не принято / опционально

- Трансляция checkpoint'а вместо forget для `n == 1`: сложность не оправдана, sibling-конвенция —
  forget; отклонено.
- OOM/abort regression: опционально (prepare сбрасывает checkpoint до аллокаций; потеря — cache miss).
- Проверка, что `set_tab_size` не двигает `content_version`/`lex_scan_version`: добавить дешёвым
  assert'ом в тест 3.
