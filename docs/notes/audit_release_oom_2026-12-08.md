# Аудит: детерминизм OOM в Release (`flo_pool`) — 2026-12-08

Пункт 3 из аудита аллокаций (`audit_alloc_flo_2026-12-07.md` §5.4,
§7): «Детерминизм OOM в Release (S, уже в backlog). Пока `FLO_VERIFY` в
Release — no-op ... вместо abort'а возможна тихая порча». Проверено по
коду `flo_pool.c/h`, `brd_oom.c`, `CMakeLists.txt`, `test_flo_pool.c`,
`build.sh`, `release.yml` из facts. Release-сборка не запускалась
(правило проекта: только по явному указанию); выводы — по коду и
конфигурации сборки.

## 1. Вердикт

Исходная формулировка устарела: **ветка исчерпания уже безусловна и
детерминирована** — A′ (`1047db8`) ввёл `FLO_CHECK`, `pool_basic_check`
и безусловные отчёты; отказ случается на падающей аллокации с числами в
`brd_oom`, а не «где-то позже». Но пункт закрывать рано: остаются дыры
**злоупотребления** (двойное освобождение, чужой указатель) и
**переполнения размера**, которые в Release молчат, и — главное —
**семантика Release не покрыта ни одним тестом**: тестовое ядро всегда
собирается с `FLO_DEBUG_MODE=2` (CMake 309–314), включая Release-гейты.

Объём минимального среза — S: несколько безусловных проверок O(1),
отдельная «тихая» цель тестов и проверка abort'а через CMake-скрипт.

## 2. Что уже детерминировано (проверено по коду)

- `pool_make_flo_header` при нехватке места безусловно пишет
  `brd_oom_report("flo", "make_flo_header", ...)` с avail слева/справа и
  возвращает NULL (`flo_pool.c:466–473`).
- `pool_grow_static` (исчерпание слотов) и `pool_commit_pages`
  (системный отказ commit) безусловно отчитываются
  (`flo_pool.c:214–216`, `333–335`).
- `flo_try_alloc`/`flo_try_alloc_dynamic`/`flo_try_realloc` после отказа
  вызывают `pool_basic_check` (`flo_pool.c:793`, `833`, `863`):
  «неудачная аллокация оставляет пул валидным» — проверяемый инвариант
  в любой конфигурации.
- `pool_basic_check` (`flo_pool.c:179–187`) — `FLO_CHECK`, т.е. всегда:
  current_header в диапазоне, `left+right == total`, magic.
- `CHECK_MAGIC` в `flo_free`, `pool_realloc_impl`, `flo_check_magic` —
  `FLO_CHECK`, всегда.
- Провал commit'а не мутирует цепочку: `pool_make_flo_header` и
  `pool_defragment` сначала коммитят страницы, потом меняют цепочку
  (`flo_pool.c:410–421`).
- Fatal-обёртки (`flo_alloc`, `flo_realloc`, `flo_alloc_dynamic`)
  абортят на месте отказа (`pool_fatal_alloc`), после уже записанного
  отчёта.

Итог: при **исчерпании** в Release поведение детерминировано — отчёт +
NULL/false на падающей операции, fatal-обёртка падает там же. Это и было
основным требованием пункта.

## 3. Дыры, которые остались

**R1. Двойное освобождение / use-after-free не ловится в Release.**
Отрава `memset(hdr, 0xfe)` — только при `FLO_DEBUG_MODE > 0`
(`flo_pool.c:566–568`); magic в освобождённом заголовке остаётся
`FLO_MAGIC`. Второй `flo_free` проходит `CHECK_MAGIC`, повторно
инкрементит `avail_in_static_page`, снова прибавляет `trash` к
`total_avail`/`left_avail` и второй раз прибавляет `block_size` к
`block_size` предыдущего блока. `pool_basic_check` этого не видит:
счётчики движутся согласованно (`left+right == total`), magic цел.
Результат — завышенный avail и раздутый блок: следующие аллокации
перекрывают живые данные. Тихо, недетерминированно по месту проявления.

**R2. Проверки слота — debug-only.** `pool_free_slot`
(`flo_pool.c:280`, `289`): «слот не NULL и занят» и «индекс страницы в
диапазоне». В Release:
- двойное освобождение дважды считает слот свободным → завышен
  `avail_in_static_page` → сканер страниц пропускает страницы с живыми
  слотами → ложное `static_slots`-исчерпание (недетерминированный
  «OOM» при живых слотах);
- `flo_free` с чужим `void **` (классика «передали handle вместо
  `*handle`») даёт `pos = slot - pp_array` вне массива → запись
  `avail_in_static_page[n_page]++` мимо массива → порча кучи без отчёта
  (и вычитание указателей между разными объектами — UB).
Корректных путей с NULL-слотом нет: `flo_try_alloc` всегда выставляет
`hdr->back_ptr = slot` до возврата, поэтому проверку можно сделать
безусловной без риска для легальных клиентов. (Мёртвые
`flo_alloc_dynamic`/`flo_alloc_static` — см. R6.)

**R3. Переполнение размера не проверяется ни в одной конфигурации.**
`flo_try_alloc` и `pool_realloc_impl` считают
`FLO_ROUND2(size + sizeof(FloHeader))` (`flo_pool.c:790`, `635`): при
`size` около `SIZE_MAX` сумма заворачивается, блок получается меньше
запроса, `pool_make_flo_header` его принимает → запись вызывающего мимо
блока. Это не OOM, но тот же класс «тихая порча»; дешёвый guard
(`size > SIZE_MAX - sizeof(FloHeader)` → отчёт + NULL/false).

**R4. `flo_squeeze` без входной проверки.** `flo_squeeze`
(`flo_pool.c:889`) читает `fhdr_avail_size(pool->current_header)` и
может уйти в defrag без `CHECK_MAGIC`/`pool_basic_check`; в Release
испорченная цепочка даёт падение без отчёта. Один вызов
`pool_basic_check` в начале.

**R5. Семантика Release не покрыта тестами.** `bred4_core_test_objs`
всегда `FLO_DEBUG_MODE=2` (CMake 309–314, комментарий «ctest must not
lose brd_doc_verify/self-tests»). Все гейты — Debug, DebugAsan, UBSan,
Release — гоняют пул с проверками, отравой и fail-injection. Код,
который уходит в ReleaseStatic, не исполняется ни одним тестом: ни
R1/R2, ни безусловность ветки исчерпания в mode 0 не проверены.
Существующие `TryApi.*`/`CommitFailure.*` тесты используют
`flo_debug_fail_at` (mode > 0) или vmem-заглушку; реального исчерпания
flo-области нет ни одного теста.

**R6. Невостребованный API и отсутствующий `flo_free_handle`.**
`flo_alloc_dynamic`, `flo_try_alloc_dynamic`, `flo_alloc_static` в
проде не используются вовсе; единственный пользователь — тест
`TryApi.AllocDynamicFailureLeavesSlotEmpty` (`test_flo_pool.c:402`).
`flo_free_handle` (аудит аллокаций §5.2) так и не появился. Решение —
оставить API (тест покрывает try-отказ; блок с внешним `back_ptr` —
единственный способ аллокации без слота) и не вводить
`flo_free_handle` без потребителя; в контракте `flo_free` зафиксировать,
что `back_ptr` обязан быть слотом static-зоны.

## 4. Минимальный безусловный набор (S)

1. `pool_free_slot`: оба `FLO_VERIFY` → `FLO_CHECK`; сравнение слота с
   массивом — через `uintptr_t` (не вычитать указатели между разными
   объектами), ловить и невыровненный слот.
2. `pool_free_flo_header`: обнулять `magic`/`magic2` безусловно (отраву
   0xfe оставить debug) — R1 закрывается двумя записями на free.
3. Guard'ы размера в `flo_try_alloc`, `flo_try_alloc_dynamic` (если
   остаётся) и `pool_realloc_impl`: `size > SIZE_MAX - sizeof(FloHeader)`
   → `brd_oom_report("flo", "size_overflow", size, NULL)` + NULL/false.
4. `pool_basic_check(pool)` в начале `flo_squeeze`.
5. Оставить debug-only: `flo_self_test` (обход O(n)), отраву, self-test
   в defrag, fail-injection (`flo_debug_fail_at`/`flo_debug_noalloc`) —
   они и должны жить в mode 2.

**Цена.** `pool_free_slot`: 3 сравнения + 2 записи; magic clear: 2
записи; guard: 1 сравнение; `flo_squeeze`: 5 сравнений (не горячий
путь). Печать текста: 2–4 пул-операции на keystroke → десятки
инструкций нажатия, против бюджета perf-тестов (typing ~6 мс) —
незаметно. Проверить strict-perf после правки.

**Контракт.** Зафиксировать в `flo_pool.h`: исчерпание — отчёт + отказ
на падающей операции в любой конфигурации; нарушение инварианта
(двойное освобождение, чужой handle, переполнение размера) — abort в
любой конфигурации; структурный self-test и инъекции отказов — только
`FLO_DEBUG_MODE > 0`.

## 5. Как проверить Release-семантику (тесты)

Тестовое ядро намеренно mode 2 — значит, нужна отдельная «тихая» цель,
собранная как прод:

- `test_flo_pool_silent`: `flo_pool.c` (+ `brd_oom.c`, vmem-заглушка) с
  `FLO_DEBUG_MODE=0` **во всех конфигурациях**; линкуется в обычный
  гейт, поэтому тихий пул проверяется и в Debug-прогоне. Кейсы:
  - реальное исчерпание flo-области на маленьком пуле (1–2 МиБ):
    `flo_try_alloc` → NULL, `unrecovered_since` = MEMORY, `flo_avail`
    не изменился от неудачной попытки; освободить балласт → аллокация
    снова проходит (цепочка не испорчена);
  - `flo_try_realloc` вверх при нехватке → false, данные блока целы,
    handle перечитывается (defrag мог сдвинуть);
  - исчерпание статических слотов (крошечный пул): отчёт `flo` +
    NULL; после освобождения — снова работает;
  - `flo_live_state` = 0 после освобождения всего.
- Abort-детерминизм без форка: маленький exe-помощник (тот же
  `flo_pool.c` mode 0) + `tests/check_flo_abort.cmake`: запускает его с
  аргументом и требует ненулевой код **и** stderr `FloPool invariant:`.
  Кейсы: `double_free`, `foreign_handle`, `size_overflow`. CTest-запись
  входит в обычный набор (mode 0, не зависит от инъекций).
- Существующие `test_flo_pool` (mode 2) не трогать: они покрывают
  fail-injection и commit-отказы.

## 6. Что не делать

- Не включать `flo_self_test`/отраву/self-test в defrag в Release:
  O(n) и memset мегабайт на каждый free.
- Не переносить fail-injection в mode 0: инъекции — свойство mode 2;
  тихий пул проверяется реальным исчерпанием.
- Не менять контракт «исчерпание фатально для fatal-обёрток» и не
  вводить fallible-путь для клиентов, которые его не ждут.
- Не добавлять поколения/refs ради R1-«stale handle после переиспользования
  адреса» — это отдельный класс (аудит аллокаций §5.3), не OOM.

## 7. Остаточные риски

- `flo_free` с переиспользованным адресом (старый указатель, блок уже
  занят новым владельцем) неотличим без поколений — остаётся.
- `slot - pp_array` для чужого указателя формально UB до проверки;
  `uintptr_t`-сравнение убирает вычитание, но сам чужой указатель —
  уже ошибка вызывающего; abort с сообщением — лучший достижимый исход.
- Проверки не ловят порчу данных внутри блока (только заголовки).
- Release-сборка не запускалась в этом аудите; после реализации —
  `gate.bat release` / `./build.sh Release` по указанию, плюс
  строгий perf.

## 8. План

| Шаг | Что | Объём |
|---|---|---|
| 1 | R1–R4: безусловные проверки, magic clear, guard'ы размера | S |
| 2 | `test_flo_pool_silent` + `check_flo_abort.cmake` | S |
| 3 | Контракт в `flo_pool.h`, ARCHITECTURE §3, facts-common; снять пункт с аудита | S |
| 4 | Контракт `flo_free`/`back_ptr`; `flo_free_handle` не вводить | S |

Порядок 1→2→3, п.4 входит в 3 (документация контракта). План
реализации — `plan_release_oom_2026-12-08.md`.

## 9. Статус

Реализовано 08.12 по плану `plan_release_oom_2026-12-08.md` (с правками
аудита плана P1–P8): входной guard указателя в `flo_free`/
`pool_realloc_impl`, `FLO_CHECK` в `pool_free_slot` (через `uintptr_t`),
обнуление magic при free, guard переполнения размера, `pool_basic_check`
в `flo_squeeze`, контракт в `flo_pool.h`. Тихий пул проверяют
`test_flo_pool_silent` (реальное исчерпание, переполнение, слоты при
`FLO_MAX_STATIC_CAP=4`, squeeze, отказ `try_realloc`) и
`test_flo_abort_{double_free,foreign_handle}` (`check_flo_abort.cmake`).
Гейты mac: Debug 68/68, DebugAsan 56/56, UBSan 56/56, perf 2/2.
R6: API `flo_alloc_dynamic`/`flo_alloc_static` оставлено (единственный
пользователь — тест), `flo_free_handle` не вводился.
