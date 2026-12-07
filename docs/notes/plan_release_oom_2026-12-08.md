# План: детерминизм OOM и misuse в `flo_pool` — 2026-12-08

Источник: `audit_release_oom_2026-12-08.md` (находки R1–R6, предложение
§4–§5). Пункт 3 аудита аллокаций (`audit_alloc_flo_2026-12-07.md` §5.4,
§7). Правлен по аудиту `audit_plan_release_oom_2026-12-08.md` (P1–P8).
Документ самодостаточен: его можно передать другой машине/сессии.
Статус 08.12: реализовано (A+B+C); гейты mac: Debug 68/68,
DebugAsan 56/56, UBSan 56/56, perf 2/2 — см. `audit_release_oom_2026-12-08.md` §9.

## 1. Контекст

- Ветка исчерпания пула уже безусловна с A′ (`1047db8`):
  `pool_make_flo_header`/`pool_grow_static`/`pool_commit_pages`
  отчитываются и отказывают в любой конфигурации; `pool_basic_check` и
  `CHECK_MAGIC` — `FLO_CHECK`; fatal-обёртки абортят на падающей
  операции. Этого пункт требовал в первую очередь — и это уже есть.
- Осталось: **misuse** (двойное освобождение, чужой слот) и
  **переполнение размера** в Release молчат (R1–R4), и **семантика
  mode 0 не покрыта тестами** — тестовое ядро всегда
  `FLO_DEBUG_MODE=2` (CMake 309–314), поэтому даже Release-гейт гоняет
  пул с проверками и инъекциями (R5).
- `flo_alloc_dynamic`/`flo_try_alloc_dynamic`/`flo_alloc_static` в
  проде не используются; единственный пользователь — тест
  `TryApi.AllocDynamicFailureLeavesSlotEmpty`. `flo_free_handle` не
  вводим: потребителя нет (R6).

## 2. Решения

1. **Безусловные проверки — только O(1)**: слот при free, magic при
   free, guard размера, вход `flo_squeeze`. Структурный `flo_self_test`,
   отрава 0xfe, self-test в defrag, fail-injection остаются
   `FLO_DEBUG_MODE > 0`.
2. **Отдельная «тихая» цель тестов** (`FLO_DEBUG_MODE=0` во всех
   конфигурациях): проверяет поведение, которое уходит в
   Release/ReleaseStatic, и входит в обычный гейт. Существующие
   mode-2 тесты не трогаем.
3. **Abort-детерминизм проверяется CMake-скриптом** на отдельном
   exe-помощнике: ненулевой код + stderr `FloPool invariant:` — без
   форка, работает на Windows.
4. **Контракт `flo_free`**: `hdr->back_ptr` обязан быть слотом
   static-зоны; блоки с внешним `back_ptr` через `flo_free` не
   освобождаются. Зафиксировать в `flo_pool.h`.
5. Release-сборка и strict perf — только по явному указанию (правило
   проекта), в конце среза.

## 3. Этап A (S): безусловные проверки

### 3.0 Входная проверка указателя (P1)

`flo_free` (`flo_pool.c:850`) и `pool_realloc_impl` (`flo_pool.c:616`)
читают `(FloHeader *)ptr - 1` до любой проверки: чужая ручка (адрес
слота static-зоны) или мусорный указатель могут увести чтение в
guard-страницу и дать SIGSEGV без сообщения. Первой строкой обеих
функций:

```c
    FLO_CHECK(ptr != NULL && flo_is_ptr_in_area(pool, ptr));
```

`flo_is_ptr_in_area` объявлена в `flo_pool.h:145`; 2 сравнения на
free/realloc. После неё `foreign_handle` падает с `FloPool invariant:`,
а `double_free` — на `CHECK_MAGIC`/обнулённом magic.

### 3.1 `pool_free_slot` (`flo_pool.c:278–291`)

`FLO_VERIFY` → `FLO_CHECK`; сравнение слота с массивом — через
`uintptr_t` (не вычитать указатели разных объектов):

```c
static void pool_free_slot(FloPool *pool, void **slot)
{
    uintptr_t s  = (uintptr_t)slot;
    uintptr_t lo = (uintptr_t)pool->pp_array;
    size_t    span = (size_t)pool->static_page_count * FLO_PP_PAGE_SIZE
                     * sizeof(void *);
    FLO_CHECK(slot != NULL);      /* порядок: NULL до арифметики (P6) */
    FLO_CHECK(s >= lo && s < lo + span);
    FLO_CHECK((s - lo) % sizeof(void *) == 0);
    FLO_CHECK(*slot != NULL);   /* двойное освобождение */
    *slot = NULL;
    ...
    FLO_CHECK(n_page >= 0 && n_page < pool->static_page_count);
    ++pool->avail_in_static_page[n_page];
}
```

Эффект: двойной free и чужой слот — abort с номером строки в любой
конфигурации; счётчик слотов больше не расходится (R2).

### 3.2 Magic clear при free (`pool_free_flo_header`, `flo_pool.c:542–574`)

Перед debug-отравой обнулять пару magic безусловно:

```c
    hdr->magic  = 0;
    hdr->magic2 = 0;
#if FLO_DEBUG_MODE > 0
    memset(hdr, 0xfe, trash);
#endif
```

Эффект: второй `flo_free`/`flo_realloc` по тому же указателю падает на
`CHECK_MAGIC` (R1). Цепочку не задевает: magic не участвует в
`block_size`/`prev_offset`, а объединённый блок после free заголовок
более не читает.

### 3.3 Guard размера

```c
/* size + header + rounding must not wrap (flo_pool.c, рядом с FLO_ROUND2) */
static bool size_within_limit(size_t size)
{
    return size <= SIZE_MAX - sizeof(FloHeader) - (FLO_GRANULARITY - 1);
}
```

- `flo_try_alloc` — до `new_used` (`flo_pool.c:790`),
- `flo_try_alloc_dynamic` — до `new_used` (`flo_pool.c:830`),
- `pool_realloc_impl` — в ветке роста, до `new_used` (`flo_pool.c:635`):

```c
    if (!size_within_limit(size)) {
        brd_oom_report("flo", "size_overflow", size, NULL);
        return NULL;            /* false в realloc */
    }
```

Эффект: блок всегда не меньше запроса (R3); отказ — штатный отчёт
`flo`, т.е. MEMORY, пул валиден.

### 3.4 `flo_squeeze` (`flo_pool.c:889`)

Первой строкой `pool_basic_check(pool);` — испорченная цепочка падает
с отчётом-инвариантом, а не где-то в defrag (R4).

### 3.5 `flo_pool.h`

- `FLO_MAX_STATIC_CAP` обернуть в `#ifndef` (нужно тихой цели для
  исчерпания слотов; боевое значение не меняется).
- Контракт в шапке: исчерпание — отчёт + отказ на падающей операции в
  любой конфигурации; misuse (двойной free, чужой слот, переполнение
  размера) — отчёт/abort в любой конфигурации; self-test/отрава/
  инъекции — только `FLO_DEBUG_MODE > 0`; `flo_free` требует
  `back_ptr`-слот static-зоны.
- Контракт `back_ptr` (P7): блоки `flo_try_alloc_dynamic` с внешним
  `back_ptr` через `flo_free` не освобождаются — теперь это abort, а не
  тихая запись мимо массива слотов; в дереве таких путей нет.

**Цена.** `pool_free_slot`: 3 сравнения + 2 записи; magic clear: 2
записи; guard: 1 сравнение; `flo_squeeze`: 5 сравнений. На keystroke
2–4 пул-операции — десятки инструкций, ниже бюджета perf-тестов.

## 4. Этап B (S): тесты mode 0

### 4.1 Тихая цель

```cmake
add_executable(test_flo_pool_silent tests/test_flo_pool_silent.c
               src/core/flo_pool.c src/core/brd_oom.c ${VMEM_SRC})
target_include_directories(test_flo_pool_silent PRIVATE src tests)
target_compile_definitions(test_flo_pool_silent PRIVATE
  FLO_DEBUG_MODE=0 FLO_MAX_STATIC_CAP=4)   /* на цель: все её TU (P5) */
bred4_warnings_as_errors(test_flo_pool_silent)
add_test(NAME test_flo_pool_silent COMMAND test_flo_pool_silent)
set_tests_properties(test_flo_pool_silent PROPERTIES
  TIMEOUT 120 LABELS "fast;core")
bred4_asan_test_env(test_flo_pool_silent)
```

`bred4_core_test` не линковать (иначе mode-2 символы `flo_pool`).

### 4.2 Кейсы `test_flo_pool_silent.c`

1. **Реальное исчерпание**: пул 1 МиБ; `flo_try_alloc(64 КиБ)` в цикле
   до NULL (ограничить, напр. 64); у падающей попытки —
   `unrecovered_since(mark) == MEMORY`; `flo_avail` до и после неудачной
   попытки равны; освободить всё → `flo_live_state` = 0; новая
   аллокация проходит (цепочка цела). Указатель при освобождении брать
   из `*handle`, не из сохранённого `ptr` (defrag мог сдвинуть, P3).
2. **Переполнение размера**: `flo_try_alloc(pool, SIZE_MAX - 4, 0)` →
   NULL + MEMORY; `flo_try_realloc` растущего блока на `SIZE_MAX - 4` →
   false, данные целы; пул после — рабочий.
3. **Исчерпание слотов** (с `FLO_MAX_STATIC_CAP=4`): 1-байтные блоки в
   цикле до NULL (ограничить 20000); MEMORY в журнале; в момент отказа
   `flo_avail(pool) > 64 КиБ` — доказательство, что отказали слоты, а не
   область (P4); освободить всё → снова работает, census 0.
4. **Squeeze**: несколько блоков, освободить каждый второй,
   `flo_squeeze` → true; новая аллокация проходит; освободить всё,
   census 0.
5. **Realloc вверх при нехватке**: блок 1 КиБ с паттерном;
   `flo_try_realloc` на `flo_avail() + 4096` → false; данные читаются
   через `*handle` (defrag мог сдвинуть), паттерн цел.

Тесты используют только публичный API; инъекции недоступны (mode 0) —
это и есть проверка реального поведения.

### 4.3 Abort-детерминизм

`tests/test_flo_abort.c` (mode 0, `main(argv)`): пул 4 МиБ; кейсы
`double_free` (alloc → free → free) и `foreign_handle`
(alloc → `flo_free(pool, (void *)handle)`) — оба обязаны упасть на
`FLO_CHECK`/`CHECK_MAGIC`.

`tests/check_flo_abort.cmake`:

```cmake
execute_process(COMMAND ${HELPER} ${CASE}
                RESULT_VARIABLE rc ERROR_VARIABLE err OUTPUT_QUIET)
if ("${rc}" STREQUAL "0")   # при сигнале rc — строка (P2)
  message(FATAL_ERROR "${CASE}: expected an abort, exit code 0")
endif ()
if (NOT err MATCHES "FloPool invariant:")
  message(FATAL_ERROR "${CASE}: no invariant message, stderr:\n${err}")
endif ()
```

Регистрация (по образцу policy-тестов, CMake 1244–1245):

```cmake
add_executable(test_flo_abort tests/test_flo_abort.c
               src/core/flo_pool.c src/core/brd_oom.c ${VMEM_SRC})
target_include_directories(test_flo_abort PRIVATE src tests)
target_compile_definitions(test_flo_abort PRIVATE FLO_DEBUG_MODE=0)
bred4_warnings_as_errors(test_flo_abort)
foreach(case double_free foreign_handle)
  add_test(NAME test_flo_abort_${case}
           COMMAND ${CMAKE_COMMAND} -DHELPER=$<TARGET_FILE:test_flo_abort>
                   -DCASE=${case}
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_flo_abort.cmake)
  set_tests_properties(test_flo_abort_${case} PROPERTIES
    TIMEOUT 60 LABELS "fast;core")
endforeach()
```

На Windows `abort()` даёт ненулевой код (3/0xC0000409), stderr
захватывается `execute_process` — скрипт переносим как есть.

### 4.4 Что не тестируем

- Структурный `flo_self_test`, отраву, self-test в defrag — mode 2,
  покрыты `test_flo_pool`.
- «Stale handle после переиспользования адреса» — нужны поколения,
  отдельный класс (аудит аллокаций §5.3), не OOM.

## 5. Этап C (S): документация

- `docs/ARCHITECTURE.md` §3 («Отказ пула»): абзац о безусловных
  проверках misuse и о двух уровнях тестов — mode-2 ядро
  (`bred4_core_test_objs`) и mode-0 `test_flo_pool_silent`/abort-кейсы;
  зачем тестовое ядро оставлено mode 2.
- `memo/facts-common.md`: расширить абзац A′ — «детерминизм Release:
  безусловные слот/magic/размер + `flo_squeeze`; тихий пул проверяется
  `test_flo_pool_silent`, abort — `check_flo_abort.cmake`».
- `docs/notes/audit_release_oom_2026-12-08.md`: раздел «Статус» после
  реализации.
- `docs/notes/audit_alloc_flo_2026-12-07.md` §9: снять пункт
  «детерминизм OOM в Release» из открытых.

## 6. Гейты

Итерации: `./build.sh Debug`, `ctest --test-dir build -L fast`.
Конец среза:
- mac: `ctest --test-dir build -LE perf` (Debug), `./build.sh DebugAsan`
  + `ctest --test-dir build/DebugAsan -LE perf`, `./build.sh UBSan` +
  `ctest --test-dir build/UBSan -LE perf`;
- perf: `ctest --test-dir build -L perf` — цена проверок (strict);
- Windows: `gate.bat` — новые тесты входят в `-L core`/fast; отдельно
  убедиться, что `test_flo_abort_*` зелёные (abort-код и stderr);
- Release/ReleaseStatic и strict perf — только по указанию; при прогоне
  ожидать зелёный набор (новые тесты mode 0 в Release и так те же).

`test_hermetic` не затрагивается: новых окон/фокуса/настроек нет.

## 7. Риски

1. **Magic clear может задеть легальный путь**, читающий magic после
   free. Проверено: `flo_check_magic` вызывается только для живых
   указателей, `brd_doc_verify` обходит живые handles. Гейт покажет.
2. **`FLO_CHECK` в `pool_free_slot`** абортнёт, если где-то есть free с
   NULL/чужим слотом. В проде таких мест нет (free идёт через
   `*handle`); `TryApi.AllocDynamicFailureLeavesSlotEmpty` использует
   настоящий слот.
3. **Perf**: добавки — единицы сравнений на пул-операцию; strict perf
   подтвердит.
4. **Windows**: abort-код и захват stderr — пункт приёмки; при
   расхождении скрипт правится без кода ядра.
5. **`FLO_MAX_STATIC_CAP` override** только у тихой цели; боевое
   значение не меняется.

## 8. Порядок и критерии готовности

1. A: проверки (R1–R4) + контракт в `flo_pool.h`; сборка, fast, strict
   perf.
2. B: тихая цель и abort-кейсы; fast зелёный.
3. C: ARCHITECTURE/facts/аудиты; гейты; Windows-приёмка.

Готово, когда:
- двойной free падает на `CHECK_MAGIC`, чужой слот — на входной
  проверке указателя; оба — с `FloPool invariant:` в mode 0;
- реальное исчерпание в mode 0: NULL/false + отчёт, пул после отказа
  пригоден (тест 4.2.1);
- переполнение размера — отказ с отчётом, блок не уменьшается;
- `test_flo_pool_silent` и `test_flo_abort_*` входят в обычный набор и
  зелёные на mac и Windows;
- Debug/ASan/UBSan и strict perf зелёные; аудит переведён в статус
  «закрыто».
