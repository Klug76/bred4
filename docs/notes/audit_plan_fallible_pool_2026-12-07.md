# Аудит A′: fallible flo_pool + prepare/commit — 2026-12-07

Проверка плана A′ из обсуждения (fallible-примитивы пула + дисциплина
prepare/commit в ядре) против текущего кода. Задача аудита — найти
места, где предлагаемая схема ломается или требует правок порядка
операций, и оценить объём.

## 0. Вердикт

**A′ реализуема, архитектурных блокеров нет.** Пул — простая часть:
точек отказа шесть, все локальные. Основная работа — в ядре: найден
**набор конкретных мест, где commit-фаза сейчас аллоцирует** (или
может), и два API-контракта (`brd_gap_insert_bytes` и
`lines_resize`), которые придётся разделить на reserve/commit.

Ключевые находки:

1. `insert_range_content` вызывает `brd_gap_shrink` **между** delete и
   insert. Prepare-резерв capacity может быть срезан shrink'ом, и
   commit снова упрётся в fallible-рост. Порядок нужно поменять на
   delete → insert → shrink.
2. `lines_resize` (рост массива строк) вызывается **после** изменения
   содержимого в `split_line_at`, `insert_range_content` и
   `apply_replace_block`. Рост нужно вынести в prepare.
3. Payload истории аллоцируется **после** мутации во всех 15 push-
   сайтах; коалесценция ещё и растит предыдущий payload. Нужен
   `history_prepare` с общим предикатом коалесценции.
4. Внутри пула `make_flo_header`, `realloc_up_inplace` и
   `defragment` меняют состояние **до** commit-а страниц; при отказе
   commit состояние уже испорчено. Нужен порядок «commit → мутации»;
   дефрагментация — в два прохода.
5. `brd_doc_new`/`brd_doc_from_file` не проверяют NULL от
   `flo_alloc`; `tty_session_install_new` не проверяет NULL от
   `brd_doc_new`. Платформенные пути загрузки NULL уже обрабатывают.
6. Частичная атомарность остаётся у **групп undo/redo** и
   **многошаговых команд** (paste-over-selection, overwrite поверх
   выделения): prepare делается по одному op/шагу. Это не порча
   документа, но частично выполненное действие; политику нужно
   выбрать отдельно.

Оценка: **M–L, ~4–6 недель part-time**; полезный веховый результат
достигается после этапов 0–2 (fallible-пул + основные правки), без
переписывания undo/redo.

## 1. Что проверено

- Все вызовы `flo_alloc/flo_realloc/FLO_ALLOC` в `src/core` (их 9
  точек, не считая самого пула; одна из них — down-realloc, уже
  infallible).
- Все публичные мутации `brd_doc_*`, внутренние `split_line_at`,
  `merge_lines_at`, `delete_range_content`, `insert_range_content`,
  `apply_replace_series/spans/block`, undo/redo `apply_op`.
- Все вызовы `brd_gap_insert_bytes` (10) и
  `lines_resize`/`doc_lines_resize`.
- Все push-сайты истории (15), коалесценция и reserve.
- Платформенные пути загрузки/создания документа и многошаговые
  транзакции `brd_edit_*`.
- Тестовые швы (`brd_alloc_fail_at`, `test_vmem_ops`) и гейты.

## 2. Пул

### 2.1 Точки отказа

| Место | Сейчас | Нужно |
|---|---|---|
| `flo_pool.c:412-421` (`make_flo_header`) | `total_avail < need` → abort | вернуть NULL, состояние не менять |
| `flo_pool.c:171-183` (`pool_grow_static`) | cap/commit → abort | вернуть false, слот не выдавать |
| `flo_pool.c:280-295` (`pool_commit_pages`) | commit → abort | вернуть false |
| `flo_pool.c:665` (`create_commit`) | уже NULL | оставить |
| `flo_pool.c:692` (первая static-страница в create) | abort через `pool_grow_static` | cleanup + NULL |
| `flo_pool.c:768-788` (`flo_squeeze`) | defrag/commit может упасть | вернуть bool |

`flo_free`, `flo_realloc`-вниз, `flo_gap_shrink` и decommit уже
infallible — их менять не нужно.

### 2.2 Атомарность: что переставить

| Функция | Сейчас | Правка |
|---|---|---|
| `pool_make_flo_header` (`:407-484`) | счётчики и `current_header->block_size` меняются до `pool_commit_pages` | сначала commit, затем счётчики/заголовок; при отказе — no-op |
| `pool_realloc_up_inplace` (`:541-554`) | `data_size` и счётчики меняются до commit | сначала commit добавленных страниц, затем `data_size`/счётчики |
| `pool_defragment` (`:327-401`) | `block_size`, `prev_offset`, `*back_ptr` и `next->block_size` меняются до commit/memmove | двухпроходно: собрать chain и `chain_used`, commit destination `[head, head+move_now)`, и только потом писать `back_ptr`/`prev_offset` и делать memmove |
| `flo_alloc` (`:712-723`) | header создан, слот может упасть | при отказе слота — `pool_free_flo_header` (infallible) и NULL |
| `pool_alloc_slot` (`:190-233`) | abort при росте static | вернуть NULL |
| `flo_pool_create` (`:612-695`) | abort на первой static-странице | release/cleanup + NULL |

`pool_defragment` двухпроходность реальна: цепочка собирается без
записи, commit destination делается с теми же аргументами, что и
сейчас (`head, head, move_now, chain`), после успеха — один проход
записи `back_ptr` и memmove. `move_now = min(avail, chain_used)`
покрывает только ещё не закоммиченную часть; источник уже закоммичен.

### 2.3 API и слоты

- `flo_alloc`/`flo_alloc_static` возвращают NULL (сигнатуры не
  меняются), `FLO_ALLOC` кладёт NULL в handle — клиенты обязаны
  проверять.
- `flo_realloc`/`flo_recalloc` → `bool`; при false старый блок и его
  `data_size` не тронуты (после правок 2.2 это так).
- `flo_alloc_dynamic` → `bool`.
- `flo_squeeze` → `bool`; платформа может игнорировать/логировать.
- `flo_free` не меняется и не может отказать.
- `pool_grow_static` отдаёт NULL, `flo_alloc` откатывает только что
  созданный header. Слоты static-зоны не растут в объёме — только
  коммитятся страницы.

### 2.4 Оценка пула

S–M: ~300–500 строк правок + тесты. Главный риск — дефрагментация;
её атомарность проверяется `flo_self_test` после каждой инъекции
отказа. Тестовый VMemOps с отказом commit (обёртка над
`test_vmem_ops`) нужен отдельно — текущий шов отказов не умеет.

## 3. Ядро: карта и правки

### 3.1 Полная карта pool-аллокаций в core

| Сайт | Что | Фаза |
|---|---|---|
| `brd_doc.c:862` | `BrdLine[]` в `brd_doc_new` | создание |
| `brd_doc.c:918` | `BrdLine[]` в `brd_doc_from_file` | загрузка |
| `brd_doc.c:205` | рост/сжатие `BrdLine[]` | зависит от вызова |
| `brd_gap.c:69/95` | `brd_gap_create(_parts)` | активация/подготовка |
| `brd_gap.c:46` | `gap_grow` (realloc up) | рост гэпа |
| `brd_gap.c:143` | `brd_gap_shrink` (realloc down) | infallible |
| `brd_history.c:281` | payload новой записи | после мутации |
| `brd_history.c:210` | рост payload'а при коалесценции | после мутации |
| `flo_free` через destroy | освобождение | infallible |

То есть весь fallible-пул в ядре — это **рост гэпа, рост массива
строк, создание гэпа и payload истории**. Всё остальное уже
infallible.

### 3.2 Канонический шаблон операции

1. Валидация и копирование входов в malloc/стек (blob, spans,
   удаляемый текст).
2. Политика: `doc_budget_*`, `brd_history_reserve` (ops-массив).
3. `history_prepare` — подготовить payload/резерв коалесценции.
   Может дефрагментировать пул; все последующие чтения — заново
   через handles.
4. Структурный prepare: активация строк, резерв capacity гэпов,
   создание новых гэпов, резерв массива строк. Содержимое не
   меняется; провал → освободить подготовленное и вернуть false.
5. Commit: только мутации и memmove, без аллокаций.
6. Push prepared: запись в уже выделенный payload, без аллокаций.
7. Cleanup.

Порядок 3 → 4 удобен: apply-функции (`apply_series_common`,
`apply_replace_block`) можно не разрезать, если history_prepare
выполнить до их внутреннего prepare — они сами перечитают байты
строк после возможной дефрагментации.

### 3.3 Операции

| Операция | Commit-фаза сейчас | Правка |
|---|---|---|
| `insert_bytes` | `brd_gap_insert_bytes` (рост), payload | `brd_gap_reserve` + history_prepare |
| `overwrite_cp` | delete+insert, 2 payload'а | резерв гэпа (new_len), history-план на 2 push'а |
| `backspace`/`delete_fwd` | delete/shrink, payload | history_prepare; гэп не растёт |
| merge-ветки | `merge_lines_at` (рост гэпа) | резерв cur + malloc-копия next |
| `enter`/split | `split_line_at`: новый гэп + `lines_resize` после delete | lines-reserve до delete; новый гэп уже в prepare |
| `merge_lines_at` | insert в cur + lines down | резерв cur; down infallible |
| `delete_range_content` | insert tail после delete | резерв head на tail_len; shrink уже после insert |
| `insert_range_content` | `lines_resize` + insert pieces[0] + shrink между ними | lines-reserve и резерв row_gap в prepare; **delete → insert → shrink** |
| `indent_range` | новые гэпы уже готовятся заранее; payload после | history_prepare; гэпы не трогать |
| `replace_series/spans` | новые гэпы готовятся заранее; payload после | history_prepare |
| `replace_block` | `doc_lines_resize` **в структурной фазе** | lines-reserve в prepare |
| `brd_doc_new` | `FLO_ALLOC_RESERVE` без проверки | NULL → free(doc) |
| `brd_doc_from_file` | guard `flo_avail`, затем alloc без проверки | NULL → free(doc) |

### 3.4 Найденные дефекты и ловушки

**F1. Shrink срезает prepare-резерв.**
`insert_range_content`: `brd_gap_delete` (`brd_doc.c:1928`) →
`brd_gap_shrink` (`:1929`) → `brd_gap_insert_bytes(pieces[0])`
(`:1951`). Shrink ставит `new_cap = len_after + 64` (+ len/8 для
больших), поэтому резерв под `pieces[0].len > 64 + len/8`
уничтожается, и commit снова растёт. Лечение: переставить на
delete → insert → shrink (как в `delete_range_content`, где shrink
уже после insert) либо резервировать после shrink (но delete —
мутация, значит только перестановка). Это единственный найденный
жёсткий случай; остальные shrink'ы идут после последнего insert.

**F2. Рост массива строк в commit-фазе.**
- `split_line_at` (`brd_doc.c:762`) — после `brd_gap_delete`/
  `brd_gap_shrink`/смены EOL. Перенести `lines_resize` до delete.
- `insert_range_content` (`:1932`) — после delete/shrink. Перенести
  в prepare.
- `apply_replace_block` (`brd_doc_block.c:230-231`) — «структурная
  фаза» с ростом. Перенести `doc_lines_resize(target)` в prepare.
- `brd_doc.c:830/1816` — down после decrement, infallible.
`lines_resize` (`:201-206`) сейчас `void`; нужен `bool
doc_lines_reserve(doc, rows)` для роста и отдельный infallible
`doc_lines_shrink`.

**F3. Payload истории после мутации.**
`brd_history_push` (`brd_history.c:280-284`) аллоцирует блок после
изменения документа; коалесценция (`:200-230`) растит предыдущий
payload через `flo_realloc`. 15 push-сайтов, включая два подряд в
`overwrite_cp` (`brd_doc.c:1455-1462`). Нужен
`brd_history_prepare` + `push_prepared`:
- новый payload: `flo_alloc` в prepare, push только копирует;
- коалесценция: `flo_realloc` до `prev->text_len + text_len` в
  prepare, push делает no-op realloc и копирует;
- предикат коалесценции должен быть **общим** для prepare и push
  (одна функция `hist_should_coalesce`), иначе prepare может
  зарезервировать не тот блок. Для overwrite нужен план на два
  push'а: первый (DELETE) может слиться с предыдущей записью,
  второй (INSERT) — уже нет; план симулирует состояние.

Замечание по учёту: `flo_realloc` в prepare меняет `data_size` блока
на комбинированный, а `prev->text_len`/`payload_bytes` остаются
старыми до push. Если операция отменяется после prepare, блок
остаётся больше логического размера до trim/free. Не порча, но
`payload_bytes` временно занижен; можно добавить shrink-back или
`flo_reserve`-примитив «block_size без data_size».

**F4. `brd_gap_insert_bytes` неявно fallible.**
`gap_grow` (`brd_gap.c:31-56`) вызывается из `brd_gap_insert_bytes`
(`:115-123`), тот — `void`, 10 call-site'ов. Нужен
`bool brd_gap_reserve(pool, g, add)` (это и есть `gap_grow`), затем
insert без роста; в debug — assert `gap_end - gap_start >= len`.
Если оставить insert fallible и проверять в commit, часть путей
(overwrite, delete_range) уже успела мутировать; поэтому reserve
обязателен. Там же `brd_gap_create/_parts` (`:60-105`): сейчас
`FLO_ALLOC` без проверки, и при NULL пойдёт разыменование
`*g->handle` — нужен `free(g)` и NULL.

**F5. NULL от создания документа.**
`brd_doc_new` (`brd_doc.c:861-868`): `FLO_ALLOC_RESERVE` без проверки
`*lines_handle`. `brd_doc_from_file` (`:918`): guard по `flo_avail`
не спасает от отказа commit; после alloc нужен NULL-check и
`free(doc)`. `tty_session_install_new` (`tty_session.c:192-199`) не
проверяет `brd_doc_new` → при NULL `tty_app_install` ставит NULL-doc;
нужен ранний выход/сообщение. Win-пути (`win_main_save.c:49`,
`win_main.c:1847`) уже проверяют.

**F6. Утечка prepared-payload при отказе.**
Payload, выделенный в prepare, не привязан к истории. Любой выход
после prepare обязан его освободить (и подготовленные гэпы, как уже
делают `insert_range_content`/`indent_range`/`apply_replace_block`).
Нужен один cleanup-label на публичную операцию и тест с
`flo_live_state` до/после.

**F7. Активация/резерв при отказе.**
Prepare может активировать строки и увеличить capacity гэпов, затем
упасть на следующем шаге. Содержимое не меняется, но представление
и память — да (строка из clean становится active с полной копией).
Для огромной строки это заметный объём. Это допустимо (как сейчас
при malloc-отказе после `activate_line`), но стоит зафиксировать
контракт: prepare-эффекты семантически невидимы, но memory-visible.
Опционально — деактивация на отказе (вернуть text_off/len), если
профиль покажет.

**F8. `payload_bytes` и trim.**
`brd_doc_trim_history` считает `text_len`; prepare-резервы
коалесценции не учитываются. Trim при нехватке может недобрать
байты. После успешного push счётчик верен; на отказе — завышенный
блок. Мелочь, но при политике «trim и повтор» надо помнить.

**F9. `flo_squeeze`.**
Зовётся из `win_main.c`/`win_main_save.c`/`tty_session.c` после
смены документа. С fallible-пулом возвращает bool; вызывающий
игнорирует (дефрагментация — оптимизация) либо логирует. Abort'а
быть не должно.

**F10. Release-инварианты.**
`FLO_VERIFY` в Release — no-op (известный долг `pool_budget.md`
§3.2). До включения A′ критические проверки (цепочка, счётчики
слотов, `data_size`/`block_size`) должны остаться безусловными или
хотя бы проверяться в failure-путях; иначе отказ commit может
оставить незамеченную порчу.

### 3.5 Undo/redo

`apply_op` (`brd_doc_undo.c:86-410`) получает стековую копию op,
поэтому указатель на запись истории не висит. Payload истории при
undo/redo **не выделяется** (push'а нет) — `payload_copy` идёт в
malloc до мутации. Значит prepare нужен только структурный:

| Тип op | Prepare |
|---|---|
| ENTER/MERGE | split/merge prepare (активация, новый гэп, lines-reserve / резерв cur) |
| INSERT/DELETE (single) | активация + `brd_gap_reserve` под `text_len` для вставки |
| DELETE_RANGE/INSERT_RANGE | `insert_range_content`/`delete_range_content` prepare (см. F1/F2) |
| PREFIX_RANGE | активация всех строк (уже так) + резерв под вставку для undo-outdent |
| REPLACE_SERIES/SPANS | `apply_series_common` уже готовит гэпы заранее |
| REPLACE_BLOCK | `apply_replace_block` + lines-reserve |

При отказе prepare `brd_history_undo_restore`/`redo_restore` уже
возвращают op на стек. Ограничение: **группа undo/redo готовится по
одному op**. Если третий op группы не подготовился, первые два уже
отменены/повторены; документ консистентен, но действие частичное.
Групповой prepare (просканировать ops до `group_start` и
зарезервировать всё) возможен, но это отдельная задача.

### 3.6 Многошаговые команды

`es_paste_column` (`brd_edit_clip.c:274-404`) делает
`es_txn_delete`, затем цикл `split_tab`/`delete_range`/`insert_bytes`;
при отказе шага цикл прекращается, а уже применённые шаги остаются
(сейчас так же при malloc-OOM, P2 §6.3). С fallible-пулом этот путь
станет достижимее на больших вставках. Варианты:

- принять текущее поведение (документ консистентен, действие
  частичное, уведомление уходит по применённым шагам);
- ввести командный preflight: оценить и зарезервировать сумму под
  всю EsTxn до первого шага. Это уже не A′, а надстройка; делать
  после основной миграции, если частичность станет проблемой.

## 4. Что остаётся infallible

- Чтение строк: `brd_doc_line_bytes`/`scratch` — malloc с fallback
  через `brd_gap_park`, пул не аллоцирует.
- Save/export: только чтение документа и malloc-буферы.
- `brd_doc_close`, `brd_history_free`, все `flo_free`, shrink и
  realloc-вниз.
- Печать: приватный пул клона; отказ `brd_doc_from_snapshot` уже
  даёт NULL раскладки.
- Lex/diag/deriv/wrap: malloc, деградация как сейчас; в A′ не
  входят.

## 5. Тесты

1. **`test_flo_pool`**: инъекция отказа на alloc/realloc/slot/commit
   (faulting VMemOps); после каждого отказа `flo_self_test` и
   проверка, что пул пригоден для следующей успешной аллокации;
   `flo_squeeze`-отказ не портит цепочку.
2. **`flo_debug_fail_at(pool, ordinal)`** по образцу
   `brd_alloc_fail_at`; прогон по каждому prepare-сайту.
3. **`test_brd_gap`**: reserve → insert без роста; reserve → shrink
   → reserve; проверка, что `brd_gap_shrink` не срезает явный
   резерв (или документирует, что срезает, и insert_range_content
   переставлен).
4. **`test_brd_history`**: план коалесценции для 1 и 2 push'ей;
   prepare+push не аллоцирует; отказ prepare не меняет историю.
5. **`test_brd_doc`/`test_brd_soak`**: sweep отказов по публичным
   операциям — сериализованный документ и `brd_doc_state_id` не
   изменились; `flo_live_state` не вырос (нет prepared-утечек).
6. **Noalloc-guard**: debug-флаг «аллокации запрещены» вокруг
   commit; прогон всего набора. В release его нет, но тесты дают
   уверенность, что commit-фаза чиста.
7. **Undo/redo**: отказ prepare возвращает op; группа остаётся
   частично применённой — тест фиксирует это как известное
   поведение.
8. **ASan/UBSan** и Windows-гейт: правки пула трогают выравнивание и
   commit-порядок.

## 6. План и оценки

| Этап | Содержание | Оценка |
|---|---|---|
| 0 | Release-инварианты; fallible-примитивы пула под именами `flo_try_*` (старые фатальные обёртки сохраняют поведение); тесты пула | M |
| 1 | `brd_gap_reserve`, `doc_lines_reserve/shrink`, `history_prepare/push_prepared` (аддитивно, без переключения клиентов) | M |
| 2 | Перевести одиночные и bulk-правки (insert/overwrite/backspace/delete/enter/merge/delete_range/insert_block/indent/replace) на prepare/commit; failure-sweep | L |
| 3 | Undo/redo по типам op; restore на отказе | M |
| 4 | Переключить публичный API пула на fallible, убрать фатальные обёртки (оставить abort только как invariant), обновить ARCHITECTURE/pool_budget | S–M |
| 5 | Политика многошаговых команд/групп undo (по решению) | M–L |

Итого ~4–6 недель part-time. После этапа 2 уже есть fallible-пул и
graceful-отказ основных правок; undo/redo можно доделывать отдельно.

## 7. Открытые вопросы

1. **Многошаговые команды**: принимаем частичное применение (как
   сейчас) или делаем командный preflight?
2. **Группы undo/redo**: частичная отмена допустима или нужен
   групповой prepare?
3. **Coalescing-резерв**: добавляем `flo_reserve`-примитив без
   изменения `data_size` или принимаем временное завышение блока и
   shrink-back на отказе?
4. **Подготовленный, но не использованный payload**: освобождать
   сразу (просто) или пытаться переиспользовать (не нужно)?
5. **Release**: какие проверки пула делаем безусловными, какие
   оставляем под `FLO_DEBUG_MODE`?
6. **Производительность**: двухпроходная дефрагментация и лишний
   prepare-проход — замерить на soak/bench до/после.

## 8. Итог

A′ не требует менять модель документа, переносить историю/кэши в пул
или трогать чтение. Всё сводится к трём вещам: атомарные fallible-
примитивы пула, reserve-API для гэпов/строк/payload'ов и аккуратный
порядок «prepare → commit» в ~10 функциях ядра. Найденные дефекты
(F1–F3) — конкретные перестановки, а не архитектурные тупики. При
ранней бете это выполнимо и даёт честный контракт: OOM — это `false`
из публичной API и тост, abort — только нарушение инварианта.
