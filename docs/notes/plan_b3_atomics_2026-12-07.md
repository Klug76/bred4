# План B3: атомики и контракт потоков печати

Источник: `plan_core_fixes_2026-12-07.md` §B3; аудит
`audit_plan_core_fixes_2026-12-07.md` §B3 требовал до начала
подтвердить `_Atomic` на MSVC. Проверка выполнена на этой машине
(VS 18, MSVC 14.51, `/std:c17`, `/W4 /WX`).

## 1. Проверенные факты

- `<stdatomic.h>` **не работает** в C17 без флага:
  `vcruntime_c11_stdatomic.h(12): fatal error C1189: "C atomic support
  is not enabled"` (MSVC предопределяет `__STDC_NO_ATOMICS__`).
  С `/experimental:c11atomics` проба компилируется и работает:
  `_Atomic uint32_t/uint64_t/bool`, `atomic_fetch_add[_explicit]`,
  `atomic_load/store`, `memory_order_relaxed`.
- `<threads.h>` работает без спецфлагов: `mtx_init/lock/unlock/destroy`
  и `call_once` компилируются и линкуются; проба `call_once`
  выполнила колбэк ровно один раз.
- CMake уже задаёт `CMAKE_C_STANDARD 17` → MSVC получает `-std:c17`;
  флаг атомиков нужен только MSVC и только для C.

## 2. Где гонки (по коду)

- `g_doc_id` (`brd_doc.c:836`) инкрементируется в `brd_doc_new` и
  `brd_doc_from_file`; клон раскладки создаётся через
  `brd_doc_from_snapshot` → `brd_doc_from_file`. Сейчас создание
  раскладок идёт на UI/main (`win_print.cpp` маршалит relayout),
  CLI-direct — в одном потоке; но контракт `brd_print.h` уже называет
  use-функции многопоточными.
- `brd_print_page_spans` **реально работает на пуле**: GDI
  `job_thread` (`win_print_gdi_window.c:214` → `paint_page` →
  `win_print_gdi_paint_page`) и WinRT `MakeDocument`/`MakePage`.
  Внутри — `brd_lex_scan_to`/`brd_lex_line_view` на клоне.
- `brd_lex_vm.c`: `ws_run_off/ws_run_skips`, `rev_off/rev_matches`,
  `fence_off/fence_hits` — файловые глобалы, инкрементируются при
  каждом лексинге, в т.ч. на print-пуле; `FLO_DEBUG_MODE=2` в Debug →
  гонка достижима.
- `brd_lex_vm_blob.c`: `g_grammar[BRD_LANG_COUNT]`/`g_state[...]` —
  ленивый кэш (`brd_lex_vm_grammar`), `register_cleanup`/`free_cache`
  без синхронизации. Сегодня lookup идёт только из
  `brd_lex_attach_ex` при создании документа/раскладки (UI/main), но
  это нигде не зафиксировано; `brd_lex_vm_debug_reset_cache` — шов
  тестов.

## 3. Решения

- **D1. MSVC-флаг.** В `CMakeLists.txt` в блоке `if (MSVC)`:
  `add_compile_options($<$<COMPILE_LANGUAGE:C>:/experimental:c11atomics>)`.
  Обёртка над `_Interlocked*` отклонена: стандартный `_Atomic`
  проще, флаг проверен под `/W4 /WX`, новых DLL не добавляет
  (интринсики), Win7 не затрагивает.
- **D2. `g_doc_id`.** `_Atomic uint32_t` +
  `atomic_fetch_add_explicit(..., memory_order_relaxed) + 1u` —
  прежняя нумерация с 1 и уникальность.
- **D3. Debug-счётчики lex VM.** `_Atomic uint64_t` для счётчиков и
  `_Atomic bool` для тумблеров, все операции relaxed; сброс —
  `atomic_store_explicit`. На x86 машинный код тот же, горячий путь
  не меняется.
- **D4. Кэш грамматик.** `mtx_t` + `once_flag` (`<threads.h>`):
  `call_once` инициализирует мьютекс; `brd_lex_vm_grammar`,
  `free_cache`, `brd_lex_vm_debug_reset_cache`, `register_cleanup` —
  под ним. Построение грамматики — один раз на язык, удержание
  мьютекса допустимо. Отказ `mtx_init` → грамматика `NULL`
  (подсветка/печать без стилей, как при отсутствии таблицы).
- **D5. Контракт `brd_print.h`.** Явно: `brd_print_layout_create`
  читает исходный `BrdDoc` → вызывается на потоке-владельце
  (UI/main) или сериализовано с правками; use-функции — по одной
  нитке за раз; `brd_print_layout_destroy` — после последнего use,
  пул приватный; lex клона опирается на потокобезопасный кэш
  грамматик. Убрать двусмысленность текущей формулировки про
  creation/destruction на разных потоках.
- **D6. Тесты.** В `test_brd_doc.c` (портируемо, `<threads.h>`,
  пропуск при `__STDC_NO_THREADS__`):
  - `DocIdsUniqueAcrossThreads` — 4 потока × 500 `brd_doc_new`
    (свой `FloPool` на поток), затем уникальность и монотонность id;
  - `LexAttachConcurrent` — 4 потока создают документ с текстом,
    `brd_lex_attach_ex` для разных языков, `brd_lex_scan_to`; после
    join — существующий `brd_lex_vm_debug_reset_cache`.
  Существующие print/lex/soak не меняются.

## 4. Порядок

1. CMake-флаг + `g_doc_id` + счётчики (собирается сразу).
2. Кэш грамматик (`<threads.h>`), прогон `test_brd_lex*`.
3. `brd_print.h`, затем потоковые тесты.
4. Гейты: `gate.bat` (Debug 63/63 + perf), `build.bat DebugAsan` +
   `test.bat full Asan`. Release — по указанию автора.

## 5. Риски

- MSVC-флаг помечен experimental; зафиксировать в `facts-windows.md`.
  Если тулсет его уберёт — запасной путь `_Interlocked*` под
  `_MSC_VER`, отдельным решением.
- `<threads.h>` в core — новый стандартный заголовок. На Windows он
  в UCRT (есть и в статическом CRT), на mac — libSystem; Linux в
  текущие гейты не входит (при появлении — `Threads::Threads`).
- Потоковые тесты на MSVC используют `thrd_create`; при
  `__STDC_NO_THREADS__` компилируются в skip, чтобы не ломать
  незнакомую платформу.
- `g_walk`-счётчики `brd_wrap.c`/`brd_grid.c` — такие же debug-глобалы,
  но в этот срез не входят (см. §6).

## 6. Что не входит

- `g_walk`/`brd_grid_debug_*` и прочие debug-счётчики не print-пути —
  отдельный остаток B3b, если TSan/приложение покажет значимость.
- TSan-гейт на mac — инфраструктуры нет; вместо него потоковые тесты
  на MSVC + явный контракт.
- C4 (подструктуры `BrdDoc`), B5 (viewport API).

## 7. Статус

B3 выполнен 07.12:

- CMake: `/experimental:c11atomics` в MSVC-блоке только для C
  (`$<COMPILE_LANGUAGE:C>`); Debug/Release-сборки `/WX`-чисты, флаг не
  попадает в C++ TU (build.ninja: 480 C-целей, 0 C++).
- `g_doc_id` → `_Atomic uint32_t`, `next_doc_id()` = fetch_add + 1.
- Debug-тумблеры/счётчики `brd_lex_vm.c` → `_Atomic bool/uint64_t`,
  relaxed; сеттеры/геттеры — atomic load/store.
- `brd_lex_vm_blob.c`: `once_flag` + `mtx_t` (`<threads.h>`); под lock
  — `brd_lex_vm_grammar`, `free_cache` (atexit), `reset_cache`,
  debug-provider; отказ `mtx_init` деградирует в прежний путь;
  провайдер не реентрит кэш.
- `brd_print.h`: create читает источник → поток-владелец или
  сериализация с правками; use-функции — одна нитка за раз;
  грамматический кэш потокобезопасен.
- Тесты `test_brd_doc`: `threads.DocIdsUniqueAcrossThreads` (4×500,
  уникальность id) и `threads.LexAttachConcurrent` (4×20,
  JSON/CPP/BAT/MD, close→join→reset); 8 прогонов Debug + 3 Asan без
  флейков.
- Гейты: Debug 63/63 + perf 3/3; DebugAsan 63/63; `gate.bat release`
  — Debug/Release 63/63 + perf 3/3, `/WX`-чист (vendored C4028);
  `build.bat ReleaseStatic` собран и слинкован, smoke `test_core`,
  импорты без VC/UCRT DLL (статический CRT).
- GUI smoke ReleaseStatic (07.12): подсветка C++, ввод/undo,
  Ctrl+P → GDI-превью 2 страницы с навигацией и ч/б; закрытие по PID,
  `flo exit: 0`.
- Остаток: `g_walk`-счётчики (`brd_wrap.c`/`brd_grid.c`) — B3b;
  TSan-гейт. Оба отложены в `PLAN.md` §Backlog («Инженерный долг»,
  07.12) с триггерами.
