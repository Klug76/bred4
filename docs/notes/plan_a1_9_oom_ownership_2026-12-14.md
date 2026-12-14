# План: A1-9 — владелец отчёта OOM-журнала (2026-12-14)

Вход: `handoff/handoff-2026-12-14-171847.md` (п.2); вынос A1-9 из H8 —
`plan_p3_h8_pool_tests_2026-12-13.md:50-52`; «не входит» в T1 —
`plan_t1_core_tails_2026-12-14.md:94-95`; код `src/core/brd_oom.c`,
`src/core/brd_oom.h:49-53,70-76`, потребители `win_edit_edit.c:23-41`,
`tty_app.c:434-445`, `EditState.swift:65-72`; печать:
`win_print.cpp:172` (параллельные `NA_ON_MTA` pool-потоки),
`win_print_gdi_window.c:435` (`_beginthreadex`); аудит —
`audit_plan_a1_9_oom_ownership_2026-12-14.md`.

## Проблема

Журнал один на процесс: `g_ring`/`g_carry` под `g_lock`, `g_seq`
глобальный, хотя контракт журнала — «что случилось за команду»
(`brd_oom.h:70-76`), а все потребители однопоточные (UI-поток). Любой
поток, сообщивший OOM, попадает в окно команды: `unrecovered_since(mark)`
на UI-потоке припишет чужой сбой команде (тост «Not enough memory to
complete the edit» для успешной правки), а `recover_since(mark)` погасит
чужой отчёт и скроет его.

Аудит установил: **сегодня у фона нет производителя отчётов** — печать
не зовёт `brd_oom_report` (`brd_print_spans.c:26-34` при отказе `realloc`
тихо возвращает false; layout маршалится на UI; GDI-поток только
рисует), lexer защёлкивает `a_oom` молча. Значит A1-9 — латентная дыра
контракта, а не живой баг, но `brd_oom.h:49-53` прямо утверждает
обратное («including the print worker inside a page span») и описывает
модель, которой нет. Handoff оставил «модель владельца mark/потока»
отдельным решением; здесь она вводится превентивно.

## Решение

Журнал становится потоковым целиком: `g_seq`, `g_ring`, `g_carry`,
`g_carry_n` — `_Thread_local`, каждый поток видит только свои записи и
свой счётчик. `g_lock` и `oom_lock`/`oom_unlock` удаляются, глобального
`g_seq` больше нет: mark — локальный номер потока, выданный до операции.
`brd_oom_mark`, `brd_oom_recover_since`, `brd_oom_unrecovered_since`
становятся thread-affine (mark и оба запроса — на том же потоке, что и
отчёты); API и типы не меняются. Hook остаётся глобальным и атомарным —
логируются отчёты всех потоков; вызов hook'а идёт после записи в TLS.

Отвергнуто: (а) owner-id в записях с фильтрацией в запросах — остаётся
общий бюджет 8+32, чужой шторм продолжает вытеснять свой отчёт; (б)
глобальный seq при потоковых кольцах — прокрутка слота зависела бы от
других потоков без пользы (аудит, п.4).

| # | Место | Правка |
|---|---|---|
| 1 | `src/core/brd_oom.c:21-37,57-128` | `g_seq`, `g_ring`, `g_carry`, `g_carry_n` → `_Thread_local`; удалить `g_lock`/`oom_lock`/`oom_unlock`; `brd_oom_report`: `seq = ++g_seq`, запись и перенос в carry — только в TLS-массивы; `recover_since`/`unrecovered_since` читают TLS без лока; `g_hook` остаётся `_Atomic` |
| 2 | `src/core/brd_oom.h:49-53,70-80` | Документация: журнал per-thread (8+32 на поток); mark и оба запроса thread-affine; hook глобальный; убрать утверждение про отчёт print-воркера |
| 3 | `src/core/brd_oom.c:6-11` | Комментарий окна: граница — oldest unrecovered своего потока; 8+32 на поток |
| 4 | `tests/test_brd_oom.c` | Кейс `ThreadJournalIsolation`: main берёт mark → worker (`thrd_create`) сообщает `malloc` → main фиксирует `unrecovered_since(main mark)` и вызывает `recover_since(main mark)` → worker после handshake видит свой `MEMORY`, после своего `recover_since` — `NONE`; **assert'ы только после `thrd_join`** (результаты в locals), иначе на старом коде `ASSERT_EQ` выйдет из теста и worker повиснет на мёртвом стеке. Include `<threads.h>` / `test_threads.h` по образцу `test_brd_doc.c:33-36`; синхронизация — `_Atomic int`, без Sleep |
| 5 | `CMakeLists.txt:961-965` | В блоке `BRED4_TSAN` добавить `target_compile_definitions(test_brd_oom PRIVATE BRED4_TEST_PTHREAD_SHIM=1)` — glibc `thrd_create` обходит перехватчик TSan (как у `test_brd_doc`) |
| 6 | `docs/ARCHITECTURE.md:326-328`, `memo/facts-common.md:183-184` | «кольцо (8)» → потоковый журнал (8 ring + 32 carry на поток), mark/запросы thread-affine |

## Тесты и проверки

- `build.bat Debug`, `test.bat core`, в конце `gate.bat`: 74 blocking +
  skip-check (кейс живёт в `test_brd_oom`, новых записей ctest нет),
  perf без изменений.
- `build.bat DebugAsan` + `test.bat core Asan` — новый threaded-кейс под
  санитайзером.
- TSan локально на Windows недоступен: покрытие — Linux CI-джобы
  `sanitizers` (core-набор с `test_brd_oom` и шимом) и mac-машина при
  следующем прогоне; зафиксировать в memo.
- Кейс обязан валить старый код в двух точках: main видит чужой `MEMORY`
  и `recover_since(main mark)` очищает чужой отчёт (worker тогда видит
  `NONE` вместо `MEMORY`).

## Границы и риски

- Отчёты завершившегося потока исчезают вместе с TLS; hook уже
  залогировал их. Потребители журнала и раньше были однопоточными.
- `mark` теперь локальный номер потока: пригоден только на выдавшем
  потоке — документируется; cross-thread сценариев в коде нет.
- Память: 40 записей (8+32) на поток; потоков в процессе единицы.
- Существующие `KindsAndMarkIsolation`, `EarliestUnrecoveredSurvivesEviction`
  и потребители tty/mac не меняют поведения: они однопоточные.

## Не входит

- Переделка print-воркера и его собственный отчёт об отказе (UI печати
  получает результат job'а; `brd_print_spans` пока молчит при OOM).
- Глобальный журнал/агрегация отчётов: hook и лог остаются единственным
  кросс-поточным каналом.
- Изменение API `brd_oom.h` (подписи и типы не трогаются).
