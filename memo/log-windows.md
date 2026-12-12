## 2026-12-13 — Приёмка этапа 5 на Windows: policy-харденинг

**Приём pull.** `1af37a76` (этап 5 с mac + handoff, 23 файла) — fast-forward. Главный ожидаемый риск, `test_timing.h` без `windows.h` в `test_brd_doc`, не проявился: Debug собрался под `/W4 /WX` с первого раза, включая все пять переведённых на `test_now_ms` win32-тестов (`test_mru`, `test_recovery`, `test_print`, `test_edit`, `test_render`).

**Прогоны.** `test.bat win32` — 22/22 (18 с), `test.bat fast` — 71/71 (28 с), policy-метка (ctest `-L policy`) — 10/10, включая `policy_selftest` (Windows-ветки `file(RELATIVE_PATH)` и CRLF-файлы фейковых ядер) и `core_pure` (2,2 с). `gate.bat`: Debug 74/74 блокирующих, `check_ctest_skips` — «no skipped tests» (D2D и ADS/hard links на машине есть, скипов нет), perf 4/4. Новые счётчики Windows: 78 записей ctest = 74 blocking + 4 perf; метки `fast` 71, `core` 42, `policy` 10, `win32` 22, `slow` 3 (`generated_lex_vm` — 73 с).

**Состояние и ограничения.** Windows-валидация этапа 5 закрыта. Release/DebugAsan по этому этапу не гонялись — по правилу только по указанию автора. Живые GUI-приёмки этапа 4 (окно кандидатов IME, NSAlert recovery «Not now», suspend/`fg`) требуют рабочего стола и разрешения. Остаточные дыры deny-list из плана (ANSI-варианты Win32, `_wstat64`-родня, tty `fchmod`, mac `Darwin.*` вне добавленных токенов) — документированный долг, не блокеры. Лог Windows перерос 40 КБ и ротирован в `archive/memo-log-windows-2026-12-13.md`.

**Дальше.** Этап 5 — последний из аудита 2026-12-11; следующий шаг — новый этап по `docs/PLAN.md`/backlog (тема — за автором) либо закрытие остаточных дыр deny-list при следующем касании политик.
## 2026-12-13 — Этап 5 на Windows: Asan-прогон и хвост S5E

**Asan.** `build.bat DebugAsan` (363 шага) + `test.bat full Asan`: 74/74 блокирующих, skipped нет, санитайзер молчит; slow в Asan — `test_brd_doc_stress` 22,5 с, `generated_lex_vm` 76,4 с, `test_brd_soak` 0,15 с. Известный флейк `sample_minified_h_scroll_frames` не проявился.

**Хвост S5E.** По плану сообщение `check_ctest_skips.cmake` должно было стать «ctest gate», но строка успешного прогона осталась «release gate» (`tests/check_ctest_skips.cmake:38`) — исправлена; `policy_selftest` после правки зелёный. Release по этапу 5 не собирался — только по указанию автора.
