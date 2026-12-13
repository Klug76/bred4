# Аудит плана T1 (core-хвосты P3): E7-6/E7-7, A1-2/A1-7, policy (2026-12-14)

**Вход:** `docs/notes/plan_t1_core_tails_2026-12-14.md`.
**Метод:** независимый read-only аудит отдельным агентом; сверены
`brd_lex_a.c`, `brd_lex.c`, `brd_lex_internal.h`, `brd_lex_vm.c/.h`,
`flo_pool.c/.h`, `test_flo_pool.c`, все сайты `brd_alloc_fail_at`,
policy-скрипты и `check_policy_selftest.cmake`, CMake-регистрация тестов.
Рабочие файлы не менялись; `ctest --test-dir build -N` на этой машине —
78 тестов.
**Вердикт: approve-with-changes** — E7-6 (LRU), A1-7 и направление policy
верны; но E7-7 в текущем виде не собирается в Release, ретрай оставляет
несогласованное состояние сканера и может дорого повторяться, тесты A1-2
не проверяют реальную повторную выдачу слота, а policy-selftest покрывает
не все добавленные токены.

## Blocker

1. **E7-7: план использует debug-only API в production-коде.**
   `brd_lex_vm_debug_cap_oom` объявлен только под `#if FLO_DEBUG_MODE > 0`
   (`src/core/lex/brd_lex_vm.h:101-107`), определён под тем же guard
   (`brd_lex_vm.c:2378-2386`). `bred4_core_objs` получает
   `FLO_DEBUG_MODE=2` только в Debug/DebugStatic (`CMakeLists.txt:333-337`);
   в Release `flo_pool.h:32-37` даёт 0. Вызов из `brd_lex_a.c` не
   скомпилируется в shipped Release, а mac-гейт Debug этого не увидит.
   **Правка (минимальная, рекомендуемая):** не трогать VM-коды в
   production-классификации; `a_oom_retry = true` ставить только на
   `a_buf_ensure` (`brd_lex_a.c:392-393`, `558-560`), а `n < 0` и
   `st == 0xFFFF` оставить неретраибельными, как сейчас. Это точно
   закрывает E7-7 («realloc в `a_buf_ensure`») без Release-зависимости.
   **Альтернатива (если нужен ретрай cap/stack):** добавить в
   `brd_lex_vm_scan_row` production-канал причины (`bool *oom` или код
   `-2`), сбрасывать `vm->cap_oom = false` в начале функции, обновить
   все вызовы и тесты; и в любом случае добавить в T1 Release-компиляцию
   core (`./build.sh Release` или отдельный compile-only прогон), иначе
   блокер всплывёт только на релизе.

## Major

2. **E7-7: классификация по `cap_oom` неполна, а `st->overflow` залипает.**
   `brd_lex_vm_scan_row` возвращает `-1` по разным причинам:
   `st->overflow` (`brd_lex_vm.c:2285`), отказ `stack_expand`
   (`:2286`), `cap_oom` (`:2302`), `end == 0xFFFF` (`:2303-2304`).
   `cap_oom` сбрасывается только после early-return (`:2301`), поэтому
   после early-return по `st->overflow` он может быть устаревшим `true`:
   структурный отказ выглядит аллокационным. Обратно, отказ `realloc`
   или `stack_rehash` в таблице стеков (`:2199-2216`) выставляет только
   `st->overflow`, и план классифицирует его как структурный, хотя это
   тоже allocation-отказ. Хуже: `st->overflow` липкий (снимается только
   `brd_lex_vm_stacks_reset`, а `scan_row` его не зовёт), поэтому после
   снятия `a_oom` ретрай снова немедленно получит `-1`; при устаревшем
   `cap_oom = true` это будет повторяться на каждой правке.
   **Правка:** либо (а) не классифицировать `n < 0` вообще (см. blocker 1),
   либо (б) ввести код причины в `brd_lex_vm_scan_row`, сбрасывать
   `cap_oom`/`overflow`-признаки в начале вызова, различать предел
   `65534` и отказ `realloc/rehash`, и на ретрае очищать залипшее
   состояние таблицы стеков. Факт плана «`st == 0xFFFF` не про память»
   верен только для предела id; для `stack_find_or_add` это не так.

3. **E7-7: после `n < 0` остаётся старое состояние сходимости.**
   Ветка `n < 0` сбрасывает `lex_valid_to`, `a_scan_stack`, `a_next_row`
   и бампит `lex_gen` (`brd_lex_a.c:421-428`), но не сбрасывает
   `a_converge`, `a_old_valid_to`, `a_converge_max`, `a_edit_min/max`.
   Раньше это было безвредно, потому что `a_oom` защёлкивался навсегда;
   после E7-7 правка снимает `a_oom`, и ретрай стартует с row 0 со старым
   replay-состоянием. В `brd_lex_note_content_change_range`
   (`brd_lex.c:64-71`) ветка `else if (l->a_converge && ...)` может
   оставить `a_converge = true` при `lex_valid_to == 0`; это
   несогласованный replay (сходимость считает, что снимок валиден, хотя
   watermark сброшен). **Правка:** при `n < 0` (или при снятии
   ретраибельного `a_oom`, до `lexa_spans_cache_note_edit`) явно
   сбросить `a_converge = false`, `a_old_valid_to = 0`,
   `a_converge_max = 0`, `a_edit_min = INT_MAX`, `a_edit_max = -1`;
   добавить тест на ретрай после `n < 0` (или явно зафиксировать, что
   такие отказы неретраибельны).

4. **E7-7: ретрай детерминированного cap/stack-отказа — это полный
   перескан на каждую правку.** `cap_oom` — не транзиентная нехватка
   памяти: пул захватов сбрасывается на каждой строке
   (`brd_lex_vm.c:2299-2301`), а патологическая строка упирается в лимит
   детерминированно. Ветка `n < 0` обнуляет `lex_valid_to`/head
   (`brd_lex_a.c:423-425`), поэтому правка **в любом месте** документа
   снимает `a_oom` и запускает скан с row 0 до той же строки; на большом
   файле с такой строкой каждое нажатие клавиши будет платить этот
   перескан. Риск-формулировка «одна повторная попытка на редактирование,
   busy-loop нет» это скрывает. **Правка:** не считать cap/stack-пределы
   ретраибельными (минимальный вариант из blocker 1) либо запоминать
   строку отказа и снимать флаг только при `min_row <= fail_row` с
   ограничением частоты; в риск-секции записать стоимость, а не только
   отсутствие busy-loop.

5. **A1-2: предложенные тесты не проверяют реальную повторную выдачу
   reserved-слота.** `StaticDynamic`/`AllocDynamicFailureLeavesSlotEmpty`
   после правки доказывают только `*slot != NULL` (sentinel вместо NULL),
   но не то, что `pool_alloc_slot` больше не считает слот свободным.
   Старый код выдаёт тот же слот повторно только после заворота
   `current_pp`: fast path (`flo_pool.c:251-256`) при `current_pp == 0`
   снова видит NULL в reserved-слоте. Нужен отдельный кейс:
   зарезервировать первый слот, затем вызвать `flo_alloc_static` не менее
   `FLO_PP_PAGE_SIZE + 1` раз (с запасом 4096: 512 слотов на 4K-странице,
   2048 на 16K) и проверить, что ни один адрес не равен первому; старый
   код падает на завороте, новый (sentinel + slow path/grow) — нет.
   Дополнительно: `flo_live_state` = 0 блоков после резерва и 1 блок
   после успешного dynamic. Без этого кейса тесты дискриминируют только
   значение маркера, а не A1-2.

6. **E7-7: шов и тест могут оставить глобальный флаг и пройти на старом
   коде.** Предлагаемый `brd_lex_debug_fail_a_buf(bool)` — process-global
   one-shot. Если тест делает `ASSERT` сразу после скана, до disarm'а,
   падение assert'а возвращает управление в utest и оставляет флаг
   взведённым — тот же класс, что A1-7, но для нового шва. Нужно:
   disarm до каждого assert'а и сброс в `UTEST_F_TEARDOWN(DocFixture)`
   (рядом с `brd_lex_debug_set_doc_max`); в Release шов должен быть
   no-op (как `flo_debug_fail_at`), иначе это production-ветка.
   Дискриминация: `brd_lex_scan_to` при `a_oom` возвращает `true`
   (`brd_lex_a.c:480-483`), поэтому `scan_all`/return-value проверка на
   старом коде пройдёт; тест обязан проверять
   `brd_lex_scan_failed(doc) == false`, `brd_lex_scan_pending(doc) == true`
   после правки и `brd_lex_row_spans_ready(doc, 0) == true` после
   доскана, а не только возврат `scan_all`.

7. **Policy: набор selftest-кейсов не соответствует заявленному «на
   каждый новый токен», а часть фактов неверна.** В Tests-секции плана
   обещано «по одному pass/fail кейсу на каждый новый токен», но в
   таблице и списке есть только `SHCreateItemFromParsingName`,
   `resourceValues` и `fsync`. Без кейсов остаются
   `GetFileInformationByHandle`, `attributesOfItem`, `fdatasync`, `flock`,
   `fcntl`. Факты: `attributesOfItem` в `src/platform/mac` не
   используется (только `tests/test_perf_mac.swift:271`,
   `test_session_mac.swift:517`); `fdatasync`/`fcntl` в tty не
   используются (есть только `fsync`/`flock` в `tty_file_io.c`);
   `fcntl(` — слишком широкий токен (им же делают `O_NONBLOCK` для
   терминала, ср. `tty_term.c` с `ioctl`), он создаст ложные срабатывания
   на будущий `fcntl(0, F_SETFL, ...)`. **Правка:** либо ограничить список
   реальными пробелами (`SHCreateItemFromParsingName`,
   `GetFileInformationByHandle`, `resourceValues`, `fsync`, `flock`) и
   записать остальные как future-proof без selftest, либо добавить кейсы
   на каждый токен. Для `attributesOfItem` нельзя писать
   `FileManager.default.attributesOfItem`: литерал `FileManager.`
   (`check_fs_policy_mac.cmake:67`) сработает первым, и ожидаемая строка
   будет `'FileManager.'`, а не новый токен; нужен вызов без префикса
   (или ожидать `FileManager`). Для win-токена с `(` ожидаемую подстроку
   в `run_case` надо экранировать (`SHCreateItemFromParsingName\\(`).

## Minor

8. **E7-6: сам LRU и тест верны, но проверки надо ужесточить.**
   Последовательность 0,1,2,3,4,0 даёт: старый код — финальные пины
   0,1,2,3 (потерян owner4), новый — 0,2,3,4 (потерян owner1); это
   совпадает с планом. Коллизии `row & 1023`: 1034→10, 1324→300,
   1624→600, 1924→900, 2224→1200; все < 3000, `scan_all` их достигает,
   `brd_lex_row_spans_ready` после полного скана отражает вытеснение.
   Уточнить тест: пины ставить все до скана; проверять именно строки
   300-309 как вытесненные (а не 1324-1333), 10-19/600-609/900-909/
   1200-1209 как живые; до проверок `ASSERT_FALSE(brd_lex_scan_failed)`
   и `ASSERT_EQ(line_count, brd_lex_valid_to)` — `scan_all` возвращает
   true и при `a_oom`, поэтому его возврата недостаточно. Полосы
   включительные (`first..last`), не передавать `last+1`.

9. **A1-2: census скрывает reserved-слот, а `flo_free_handle` не умеет его
   освобождать.** `flo_live_state_kind` после правки пропускает sentinel
   (`flo_pool.c:1069-1084`), поэтому брошенный reserved-слот не виден в
   exit-leak-отчёте (`tty_app.c:175`, `win_main.c:1619`,
   `MacSession.swift:308`), а `flo_free_handle` на reserved-слоте
   abort'ит через `flo_free` (`flo_pool.c:920-924`, `987-991`). Для
   test/bench seam без production-вызовов это допустимо, но контракт
   надо записать явно («reserved не блок и не освобождается») либо
   добавить 3 строки в `flo_free_handle`: если `*handle ==
   FLO_SLOT_RESERVED`, вызвать `pool_free_slot(pool, handle)` и вернуться.
   Это сохраняет H1 (§18: API не удалять) и убирает скрытую утечку.
   Риск-факт «аудированы `flo_self_test`» неверен: self-test проверяет
   только `*hdr->back_ptr` у блоков (`flo_pool.c:1039-1042`) и слоты не
   перебирает; зато `pool_alloc_slot`, `pool_free_slot`, `flo_free`,
   `flo_live_state_kind`, dynamic-путь и `pool_grow_static`/defrag
   действительно безопасны для sentinel.

10. **Контракты и доки не обновлены под E7-6/E7-7.**
    `brd_lex.h:216-218` обещает «stays on tier B until the next attach» —
    после E7-7 это неверно; `brd_lex.h:181-185` говорит, что пин снимается
    только публикацией чужой строки, но при >4 owner'ах он снимается ещё
    и на `lexa_pin_rows_for`; `docs/notes/lex_a_scheduler.md:17` и §3.1
    описывают старые контракты `a_oom`/пинов. План правит только
    code-комментарий `a_pin_slot`; добавить правки публичного заголовка и
    scheduler-доки (в т.ч. поведение `brd_lex_scan_failed` после правки и
    список тестов §6). `win_lex_notice.c:12-14` держит `fail_doc` навсегда:
    после транзиентного сбоя и восстановления тост больше не покажется
    при реальном лимите — либо сбрасывать `fail_doc` при
    `!brd_lex_scan_failed`, либо явно записать как принятое поведение.

11. **A1-7: подтверждено ровно четыре сайта, перестановки достаточно.**
    `test_brd_doc.c:3635-3637`, `3661-3663`, `test_brd_history.c:80-82`,
    `test_brd_view.c:741-743` — единственные места, где `ASSERT` стоит
    между arm и `brd_alloc_fail_at(0)`. Остальные сайты (doc-свипы
    `:3166/3281/3372`, `:3690-3692`, search `:1344-1349`,
    edit_state `:1684-1686/2202-2204`, edit_win32 `:289-292` и
    `:3390-3419/3431-3452`) разоружаются до assert'ов; `op`-хелперы
    свипов и `oom_key_sweep` не содержат `ASSERT`. Fixture-guard не нужен:
    делаем `bool r = call(); brd_alloc_fail_at(0); ASSERT_FALSE(r);`.
    Обновление контракта в `brd_alloc.h` (process-global, one-shot,
    разоружать до assert'ов) — правильное. Отдельно: pool-шов
    `flo_debug_fail_at` в `test_brd_history.c:868/892` тоже взводится до
    assert'а, но он привязан к fixture-пулу и не переживает teardown —
    это не A1-7.

12. **Гейт:** текущий mac-набор — 78 ctest; план не удаляет тесты, новые
    UTEST-кейсы регистрируются через `UTEST_MAIN` в существующем
    `test_brd_lex_a_doc` (`CMakeLists.txt:1002`), `policy_selftest`
    остаётся одним кейсом (`CMakeLists.txt:1446-1450`). Perf-проход
    non-blocking (конвенция P3-H6), формулировка про strict-perf это
    учитывает. Windows-гейт после pull — корректно для policy, но
    Release-компиляция core (blocker 1) откладыванию не подлежит: её надо
    проверить на mac до Windows.

## Без находок

- **E7-6:** LRU-вытеснение действительно даёт заявленную
  последовательность; `BRD_LEX_PIN_SLOTS == 4`
  (`brd_lex_internal.h:44`), `first/last` включительные
  (`brd_lex_a.c:153-161`); повторный пин owner0 вытесняет owner1,
  старый код — owner4; тест на 3000 строк не медленный (одна пачка
  спанов, арена 1 МБ не переполняется).
- **A1-2 (безопасность sentinel):** `((void *)(uintptr_t)1)` не
  разыменовывается ни в `pool_alloc_slot`, ни в `pool_free_slot`,
  `pool_grow_static`, `pool_defragment`/`pool_realloc_impl` (обновляют
  только `*hdr->back_ptr` блоков), `flo_free`, `flo_self_test`,
  `flo_pool_destroy`; `flo_live_state_kind` обязан его пропускать — это
  в плане есть. Production-вызовов `flo_alloc_static`/`flo_alloc_dynamic`/
  `flo_try_alloc_dynamic` нет ни в `src`, ни в Swift/tty/win32, ни в
  `tools` — только `tests/test_flo_pool.c:196-208,564-577`. H1 §18
  (API не удалять) не нарушен.
- **A1-7:** четыре сайта действительно единственные; ранние возвраты
  внутри циклов/хелперов до assert'ов не найдены.
- **Policy:** `SHCreateItemFromParsingName` действительно трогает FS
  (резолвит путь в `IShellItem` в `win_dlg_system.cpp:70-81`) и
  используется только там; `win_dlg_system.cpp` — бэкенд системных
  open/save-диалогов, владелец уместен наравне с `win_dlg_open.c`/
  `win_dlg_save.c`. `GetFileInformationByHandle` есть только в
  `win_file_io.c:55,190` (owner); в тестах — только текстовые вставки,
  policy их не сканирует. `resourceValues` есть только в
  `RecoveryStore.swift:262,287`, а RecoveryStore уже state-owner
  (`check_fs_policy_mac.cmake:61`); `read_calls` матчатся по границе
  идентификатора, `read_plains` — литеральные подстроки. В tty
  `fsync`/`flock` есть только в `tty_file_io.c:101,236,438,461`;
  `fdatasync`/`fcntl` не используются. Тестовые кейсы выражаются через
  `case_file`/`run_case`; ожидаемые строки — `'SHCreateItemFromParsingName('`,
  `'GetFileInformationByHandle('`, `'resourceValues('`,
  `'attributesOfItem('`, `'fsync('`, `'flock('`, `'fcntl('` (с учётом
  замечания 7 про `FileManager.`).
- **Платформенные таймеры после снятия `a_oom`:** правка идёт через
  `brd_doc_touch_content*` → `brd_lex_note_content_change_range`
  (`brd_doc.c:1215,1230`), после чего `brd_lex_scan_pending` снова true;
  win — `edit_env_caret`/`scan_timer_sync` (`win_edit_edit.c:66`,
  `win_edit_input.c:662-674`), mac — `documentDidChange`/
  `startScanTimer` (`EditView.swift:936-949`), tty — `tty_scan_tick`/
  `scan_lex_step` (`tty_scan.c:190-230`). Свежий `DocFixture` +
  `open_text` действительно дают `a_buf == NULL`: `BrdLex` — calloc,
  `lexa_release` ставит NULL (`brd_lex_a.c:12-14`), attach не сканирует.
  `brd_doc_insert_cp` действительно вызывает
  `brd_doc_touch_content_at` (`brd_doc.c:1614`).
