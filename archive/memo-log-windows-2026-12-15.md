## 2026-12-13 — Приёмка этапа 5 на Windows: policy-харденинг

**Приём pull.** `1af37a76` (этап 5 с mac + handoff, 23 файла) — fast-forward. Главный ожидаемый риск, `test_timing.h` без `windows.h` в `test_brd_doc`, не проявился: Debug собрался под `/W4 /WX` с первого раза, включая все пять переведённых на `test_now_ms` win32-тестов (`test_mru`, `test_recovery`, `test_print`, `test_edit`, `test_render`).

**Прогоны.** `test.bat win32` — 22/22 (18 с), `test.bat fast` — 71/71 (28 с), policy-метка (ctest `-L policy`) — 10/10, включая `policy_selftest` (Windows-ветки `file(RELATIVE_PATH)` и CRLF-файлы фейковых ядер) и `core_pure` (2,2 с). `gate.bat`: Debug 74/74 блокирующих, `check_ctest_skips` — «no skipped tests» (D2D и ADS/hard links на машине есть, скипов нет), perf 4/4. Новые счётчики Windows: 78 записей ctest = 74 blocking + 4 perf; метки `fast` 71, `core` 42, `policy` 10, `win32` 22, `slow` 3 (`generated_lex_vm` — 73 с).

**Состояние и ограничения.** Windows-валидация этапа 5 закрыта. Release/DebugAsan по этому этапу не гонялись — по правилу только по указанию автора. Живые GUI-приёмки этапа 4 (окно кандидатов IME, NSAlert recovery «Not now», suspend/`fg`) требуют рабочего стола и разрешения. Остаточные дыры deny-list из плана (ANSI-варианты Win32, `_wstat64`-родня, tty `fchmod`, mac `Darwin.*` вне добавленных токенов) — документированный долг, не блокеры. Лог Windows перерос 40 КБ и ротирован в `archive/memo-log-windows-2026-12-13.md`.

**Дальше.** Этап 5 — последний из аудита 2026-12-11; следующий шаг — новый этап по `docs/PLAN.md`/backlog (тема — за автором) либо закрытие остаточных дыр deny-list при следующем касании политик.
## 2026-12-13 — Этап 5 на Windows: Asan-прогон и хвост S5E

**Asan.** `build.bat DebugAsan` (363 шага) + `test.bat full Asan`: 74/74 блокирующих, skipped нет, санитайзер молчит; slow в Asan — `test_brd_doc_stress` 22,5 с, `generated_lex_vm` 76,4 с, `test_brd_soak` 0,15 с. Известный флейк `sample_minified_h_scroll_frames` не проявился.

**Хвост S5E.** По плану сообщение `check_ctest_skips.cmake` должно было стать «ctest gate», но строка успешного прогона осталась «release gate» (`tests/check_ctest_skips.cmake:38`) — исправлена; `policy_selftest` после правки зелёный. Release по этапу 5 не собирался — только по указанию автора.
## 2026-12-13 — Deny-list: закрытие остаточных дыр политик

**Ритм.** План `docs/notes/plan_denylist_2026-12-13.md`, независимый аудит `docs/notes/audit_plan_denylist_2026-12-13.md` (approve-with-changes: реальный `access (` в `tty_menu.c:92`, отсутствие `cmake_minimum_required` в tty-скрипте, ложная посылка про Win-заголовки — glob только `.c/.cpp`, CMake-квотинг open-регэкспа, union `state_owners`; плюс неполные narrow/secure/`*64`/`*at` списки). Коммит плана+аудита — `431e84ff`.

**Реализация.** Все скрипты переведены на boundary-хелпер `policy_calls_in` — один alternation-regex на файл с `[ \t]*` перед `(` (литеральные `_open(`/`_stat(` давали 14 ложных файлов). Win32: ANSI-варианты, narrow/secure CRT (`fopen_s`, `_sopen_s`, `_wstat*`, `_findfirst*` и т.д.), A-варианты в repo-wide forbid. tty: `cmake_minimum_required(3.28)`, fd/link-метаданные (`fchmod`/`fchown`/`ftruncate`/`futimens`/`fstat`), `*at`, `*64`, `statfs/statvfs`, `mkdirat/linkat/symlinkat`; комментарий `tty_menu.c:92` переформулирован (`access;`). mac: unqualified POSIX + xattr `f*` + `Darwin.open/remove`, отдельный регэксп `(^|[^A-Za-z0-9_.])open(at)?[ \t]*\([^)]*O_[A-Z]` с dot-exclusion (Swift-методы `open(path:)` не задеты; `remove(` без `Darwin.` — документированная дыра). Wrapper-allowlist'ы по относительным путям для win (`win_file_stat`/`read_bytes`/`write_atomic`/`temp_*`), tty (`tty_file_*`) и mac (`MacFileStat.capture`/`DocLoader`/`FileWriter`). `core_pure` запрещает FS-вызовы в `src/core` (boundary-альтернация; generated-данные `lex/types/` исключены — байтовые таблицы). `gate.bat` прогоняет mac/tty-скрипты по реальным деревьям (Windows не собирает эти слои).

**Selftest/гейты.** +30 кейсов: ANSI/wstat/narrow/secure, границы (`win_find_open`, `_opent`, `statt`), wrapper allow/moved/prefix (`stat_ex`, `_capped`), tty fd/`*at`/`access (`, mac open-формы (space/multiline/`func open`/`openDisk`/flags-переменная/RecoveryStore), plain-токены/панели/xattr, core `fopen`/`fopen_s`/miniz/идентификаторы; сообщения матчатся с `\\(`. Debug-гейт: 74/74 + «ctest gate: no skipped tests» + perf 4/4, preflight mac/tty зелёный. fast 71/71 (35,6 с); `fs_policy` 3,15 с, `core_pure` 3,03 с, `policy_selftest` 1,68 с. Asan/Release не гонялись: C-код не менялся (только комментарий в tty-файле).

**Дальше.** На mac после pull — `ctest --test-dir build -L policy` (реальные деревья; окончательная проверка D3/D4). Остаточные дыры задокументированы: unqualified `remove(` на mac, `open(path, flags)`, `std::remove` в Win C++.
## 2026-12-13 — P3-H1: документы/контракты и мёртвый код

**Ритм.** Этап P3-гигиены начат с H1 (документы/комментарии ↔ код + мёртвый код). План `docs/notes/plan_p3_h1_docs_dead_2026-12-13.md`, независимый аудит `docs/notes/audit_plan_p3_h1_docs_dead_2026-12-13.md` (approve-with-changes, 6 major: строка ARCHITECTURE 263, неполный факт UTF-16-детекта, `span_kind_at` наоборот, граница tty-шрифта по cmap-субтаблице, вакуумный тест, пара `flo_try_recalloc`+`FLO_CALLOC*`). Коммит плана+аудита — `7c226f25`.

**Контракты/комментарии.** `flo_pool.h`/`flo_pool.c`: size-overflow — OOM-класс (try NULL/false, fatal-обёртка abort), а не misuse; `brd_gap.h`: insert требует reserve, missed reserve — API-abort; `brd_doc.c:1141` переписан; `ARCHITECTURE.md`: резерв 512 МБ у редактора/CLI, print-снапшот — от line-array, smoke/bench — свои; `tests/posix_vmem.h`: test-only, shipped — win/tty/mac vmem; `brd_file.h` — фактическая эвристика UTF-16 (декод + NUL/controls/escapes); `brd_lex.h` — tier A существует, `span_kind_at` не запускает скан; `brd_diag.h` — unknown schema key отвергается; `win_edit.h` — Ctrl+8/9; Swift `emptyPasteNoop` — stream selection очищается; комментарии `test_brd_wrap` (64 КиБ ставит сам тест, дефолт 64 МиБ) и `test_edit_win32` (виртуальные часы); `brd_history.h` — без ссылки на memo.

**Мёртвый код.** Удалены поля `last_row`/`last_type` и их записи, недостижимые `(size_t)-1`-проверки в `brd_save.c`, `flo_recalloc`+`flo_try_recalloc`, `flo_check_magic`, макросы `FLO_CALLOC*`; `flo_alloc_static/dynamic/try` помечены test/bench-seam. `brd_sesc_source_len` оставлен (test-covered helper).

**tty-шрифт.** `TtyPrintFont.cmap_end` (конец cmap-таблицы), в `gid4` — 64-битная проверка `off + 2 <= cmap_end` перед чтением glyphIdArray; комментарий «bounds-checked» стал правдой. Тест `Font.Fmt4RejectsOutOfTableOffset` патчит `idRangeOffset` сегмента 'A' на 126 (чтение уходит в hmtx): без правки gid=1170, с правкой — 0. Проверено в WSL Ubuntu 24.04: `test_print_tty` 33/33, со снятой правкой кейс падает.

**Гейты.** Windows: `build.bat Debug` + `test.bat fast` (71/71) + `gate.bat` — Debug 74/74, «ctest gate: no skipped tests», perf 4/4, preflight mac/tty зелёный. Asan/Release не гонялись (комментарии + удаление мёртвого кода + один bounds-check). Коммит реализации — `f2961962`.

**Дальше.** H2 (утечки/жизненный цикл: popup'ы `win_find_init`/`build_menus`, `ensure_ole` sticky, `win_find_destroy` на ранних выходах), затем H3 (границы/усечение) по плану этапа.
## 2026-12-13 — P3-H2: утечки и жизненный цикл

**Ритм.** План `docs/notes/plan_p3_h2_lifecycle_2026-12-13.md`, независимый аудит `docs/notes/audit_plan_p3_h2_lifecycle_2026-12-13.md` (approve-with-changes, 2 блокера: приватный `FC_*` из теста не называется — принят no-arg шов; перенос `win_find_destroy` только в `app_shutdown` не спасает обычное закрытие, т.к. popup умирает в `WM_CLOSE`, — плюс 6 major). Коммит плана+аудита — `85face87`.

**win_find.** Частичный отказ init теперь убирает за собой: `widget_abandon` уничтожает popup (с owned tooltip и контролами), шрифт и обнуляет `F`, сохраняя `headless`. Швы `win_find_debug_fail_init_once` (одноразовый отказ следующего `make_control`, заказ снимается на входе init и гасится на выходе) и `win_find_debug_widget_alive` (поиск окна класса `Bred4FindWnd` с фильтром pid — герметично при втором экземпляре bred4), тест `FindFixture.PartialInitFailureIsCleanedUp`. Дискриминация проверена: со снятым `widget_abandon` кейс падает на `widget_alive == true`, с фиксом зелёный.

**Закрытие и COM.** `win_find_destroy` теперь в `WM_CLOSE` до `DestroyWindow(wnd)` — раньше вызов после цикла сообщений читал мёртвый combo, и набранный в live-режиме запрос терялся из истории; плюс вызов в начале `app_shutdown` для ранних выходов, вызов после цикла убран. `ensure_ole` кэширует только успех: разовый отказ и `RPC_E_CHANGED_MODE` больше не отключают системные диалоги до конца процесса (лог один раз, повтор на следующем вызове). Edit-подменю логирует отказ append. E13-1 (`build_menus`/`SetMenu`) проверен — уже закрыт `2ab7e79f`, правок не было.

**Тесты.** Глобальное состояние восстанавливается до assert'ов teardown'а: rev/ws_run — в начале `LexFixture` под `FLO_DEBUG_MODE`-гейтом; fence-тест `lex_a_flat.md_fence_family_preserves_spans` — body-helper + безусловный `set_fence(true)`; chdir/`XDG_CONFIG_HOME` в `TtyApp.RelativeSpellingsShareOneMruEntry` — capture до первого assert, restore безусловно; 8 render-кейсов с `win_log_set_level` переведены на фикстуру `render` (setup запоминает уровень, teardown возвращает), в `main` добавлен `win_log_init()` до `utest_main` (иначе первый выбранный perf-фильтром кейс запоминал `WIN_LOG_OFF`). Имена тестов сохранены — `--filter=render.sample_minified*`/`render.big_file*` живы. Остальные глобальные швы (`brd_alloc_fail_at`, `brd_wrap_debug_fail_edit`, blob provider, deriv watermark, render backend) — H8, список в H2F плана.

**Гейты.** Windows: `build.bat Debug`, `test.bat fast` 71/71 (33 с), `gate.bat` — Debug 74/74, «ctest gate: no skipped tests», perf 4/4; perf-фильтры отдельно 2/2. WSL Ubuntu 24.04: `test_tty_app` собран и прошёл (0,38 с) — chdir-правка. Asan/Release не гонялись (отказные пути + тестовая гигиена). Коммит — `df11c4c8`.

**Дальше.** H3 — границы/усечение (`tty_render.c:317` underflow, 16-битные row/col diag, `swprintf` статусбара, float32 hit-test, int-сужения paste).
## 2026-12-13 — P3-H3: границы и усечение

**Ритм.** План `docs/notes/plan_p3_h3_bounds_2026-12-13.md`, независимый аудит `docs/notes/audit_plan_p3_h3_bounds_2026-12-13.md` (approve-with-changes: 2 блокера в тестах — `brd_doc_insert_bytes` не расщепляет строку и convergence маскирует truncation; положительный `count_row` не доказывает restore из checkpoint'а; плюс 4 major: OSC52-путь недостижим, 20 М клеток дорого, `cont_row` в unsigned ломает `/WX`, дельта walk-статистики ~254). Коммит плана+аудита — `794abc66`.

**Правки.** `tty_render.c` `fill_row`: ранний `return` при `x0 >= cols` (gutter шире экрана) — больше нет underflow `cols - x0` и переполнения `win_last` в карте. diag-checkpoint'ы: docker/ini/md пишут row/off 32-битными LE (blob +8/+4/+4, проверки длины в restore), `cont_row` остался `int` с явным кастом; в `BrdDiag` добавлен test-seam `debug_resume_block` (заполняется в block-ветке `resume_pick`). `win_statusbar`: unchecked `swprintf` проверяется, при ошибке/усечении — NUL и выход. `cell_of_client_x` переведён на `double` (каст `int32_t` у двух callers) — hit-test не теряет чётность за 2²⁴ клеток. Paste: guard `wlen > UINT32_MAX/4` до malloc в `paste_source_bytes`; в `tty_keys_paste_via_exec` — guard `len > UINT32_MAX` с сообщением «paste: too large» (OSC52 ограничен 8 МиБ, там guard не нужен).

**Тесты и дискриминация.** `TtyApp.NarrowTerminalWithGutterSkipsTextMap` (4 колонки, gutter 5, линия 7000 Б): без guard дельта `rebuild_clusters_from_zero` 7007, с guard 0 — проверено снятием правки в WSL. `test_brd_diag`: четыре кейса docker/ini/md row + ini col; doc 70000 строк, `brd_doc_enter` в строке 69000 (rows_changed, tail очищен), resume из блока 68992, `debug_resume_block == 68992`, диагностика в 65600 и не в 64; снятие 32-битного docker-кодирования роняет кейс. `Edit.HitTestKeepsCellPastFloatPrecision`: vspace, фабрикованный `max_cells=20000000`, `SB_RIGHT`, клик в пол-клетки, `caret_cell == h_scroll + k` (нечётное > 2²⁴); на старом float-пути падает.

**Гейты.** Windows: `build.bat Debug`, `test.bat fast` 71/71, `gate.bat` — 74/74, «ctest gate: no skipped tests», perf 4/4. WSL Ubuntu 24.04: `test_tty_app` 177/177. Asan/Release не гонялись (границы/guard'ы + один тест на RTL-арифметику). Коммит — `aceef4d0`.

**Ловушка WSL.** Инкрементальная сборка в `/tmp` на `/mnt/e` может не увидеть правок (расхождение mtime 9p): тест гонял старый бинарник и «падал» на уже исправленном коде; после правок нужен `cmake --build ... --clean-first`. Записано в `facts-windows.md`.

**Дальше.** H4 — ошибка vs «молча ничего» (max_cells, soak collect, `ckpt_full`, FindController OOM).
## 2026-12-13 — P3-H4: ошибка vs «молча ничего»

**Ритм.** План `docs/notes/plan_p3_h4_errors_2026-12-13.md`, независимый аудит `docs/notes/audit_plan_p3_h4_errors_2026-12-13.md` (approve-with-changes; 2 блокера: blanket-ужесточение soak ломается на легитимных no-op — undo без истории (seed 1 начинает с него), outdent без префикса, backspace в (0,0); `brd_alloc_fail_at` не достаёт до search — там plain malloc). Коммит плана+аудита — `f9b398da`.

**max_cells.** Потерянный запрос на пересчёт: `brd_doc_max_cells_scan_begin` при активном проходе теперь ставит `max_scan_restart`; общий `max_scan_restart_pass` сбрасывает row/max/arg/version (иначе грязный проход перезапускается вечно), применяется в начале step и в конце, если грязная версия даёт `max_scan_max < max_cells`; флаг гасится при старте/публикации/recompute. Тесты `MaxCellsShrinkBehindPassFrontierReachesExact` (старый код 6/0, новый 2/1 — проверено снятием фикса) и `MaxCellsPassRestartTerminates` (bounded-цикл, end-ветка без livelock).

**diag ckpt.** Непредставимое состояние (JSON глубина >110, markup overflow) больше не защёлкивает `ckpt_full`: `ckpt_store`/`intra_store` пропускают checkpoint и **инвалидируют слот** (старый blob от другого префикса не должен пережить skip); инвалидация также на `state_clean`-выходе. OOM-защёлки не тронуты. Тест `json_deep_state_skips_checkpoint_without_latching`: сначала мелкий проход (ckpts[1] valid), затем вставка 200 `'['` в строку 63 → rescan: `!ckpt_full`, `ckpts[1]` invalidated, `ckpts[2]` valid; на старом коде `ckpt_full == true` (проверено снятием фикса).

**soak.** Строгость только там, где отказ настоящий: insert/delete/enter/indent-с-префиксом/replace-all → `ok && doc_valid`; `brd_find_collect` failure → false. Легитимные no-op получили пре-гейты: undo при `hist.pos == 0`, outdent без снимаемого префикса, backspace в (0,0). Добавлены проверки `flo_live_state == 0` в `DeterministicEdits` и `soak_roundtrip`. Seed 1 проходит.

**Поиск/UI.** Core-шов отказа сбора переехал в search-слой (`brd_search_debug_fail_collect_once`, флаг в `collect_impl`): win-путь `win_edit_find_collect` зовёт `brd_find_collect` напрямую, а не `brd_edit_find_collect` — план поправлен при реализации. Win-виджет: пустой паттерн по F3 → «—» (E16-5), отказ collect в `do_replace_all` → «—» без тоста (ноль совпадений по-прежнему «No results» + тост); тест `FindFixture.UnknownStateShowsDashNotNoResults`. Mac `FindController`: `collectFailed` (nil из `findCollect`/`findTotal`) → status «—», `replaceAll` при отказе сбора → `-3`/`.editFailed` (UI уже показывает `reportReplaceFailure`); тест `testCollectFailureShowsUnknown` в `test_find_mac.swift`.

**Гейты.** Windows: `build.bat Debug`, fast 71/71, `gate.bat` — 74/74, «ctest gate: no skipped tests», perf 4/4. **Mac-часть (FindController + Swift-тест) на Windows не компилируется и не гонялась** — H4 закрыт не полностью: нужен `test_find_mac` (+ mac-гейт) на mac-машине после pull; до этого в handoff — явная строка. Asan/Release не гонялись. Коммит реализации — `f6fcf025`.

**Дальше.** H5 — POSIX/tty + mac-специфика (JSONC, CSI `...R`, kitty CSI-u, Alt+F, lock failures, lp stdin; mac CRC/путь case/BOM/INI/Recent/invisibles/recovery 64 МБ); там же — прогон отложенных mac-проверок H1–H4.
## 2026-12-13 — P3-H5 (tty/POSIX): JSONC, CSI R, CSI-u, Alt+F, локи, init

**Ритм.** План `docs/notes/plan_p3_h5_tty_2026-12-13.md`, независимый аудит `docs/notes/audit_plan_p3_h5_tty_2026-12-13.md` (approve-with-changes; 2 блокера: `case 'R'` обслуживает и SS3 — удаление убило бы F3 xterm; тест лока на blocking flock — deadlock; major: политика при отказе лока, `install_new` не выставляет `failed`). Коммит плана+аудита — `d482f962`.

**Декодер.** `csi_dispatch` получил флаг `ss3`: SS3 `ESC O R` → F3, CSI `row;col R` (CPR) игнорируется. `ev_text_cp` отбрасывает cp=0, суррогаты и >0x10FFFF (kitty и modifyOtherKeys). Alt+F в меню нормализует раскладку через `tty_ev_first_cp` + `tty_key_qwerty_letter` — кириллическая `а` закрывает меню, как `f`. Удалена недостижимая tail-hold ветка в `paste_feed`.

**JSONC.** `utf8_basename` делит и `/`, и `\`: `tsconfig.json`/`settings.json` и т.п. получают JSONC на POSIX-путях; тест чёрным ящиком в `test_tty_scan` (комментарий в tsconfig → 0 диагностик, тот же текст в strict.json → >0).

**Локи/выход.** Пять commit-сайтов больше не игнорируют отказ `tty_file_lock_acquire`: сообщение (`settings:`/`find:`/`state: lock unavailable`) и запись **без лока** (atomic rename; блокирующий acquire сохраняет сериализацию при живой конкуренции); `werr` от `tty_file_write_atomic` пробрасывается в сообщение у mru/paths/prefs. `lp`/`lpstat` child закрывает stdin. `tty_session_install_new` при отказе ставит `a->failed = true`, отказ пула пишет `a->msg`, `tty_main` зовёт `tty_app_close` перед выходом; тест `TtyApp.CloseOnZeroedApp` (close на нулевом app).

**Тесты и дискриминация.** WSL Ubuntu 24.04 (`/tmp/b4_h5`, `--clean-first`, только целевые таргеты): `test_tty_decode`, `test_tty_app`, `test_tty_prompt`, `test_tty_scan` — 4/4. Новые кейсы: `CprIsNotF3`, `Ss3F3StillWorks`, `InvalidCsiUCodepoints`, `JsoncBasenameOnPosixPath`, `SettingsLockUnavailable`, `CloseOnZeroedApp`, расширен `MenuToggleKeysClose`. Снятием фиксов (git stash) проверено: decode-кейсы, Alt+F, JSONC и лок падают на старом коде. Windows `gate.bat` зелёный (74/74, skip-check, perf 4/4) — tty-код на Windows не компилируется, но tty/mac preflight политик прошёл.

**Ловушка WSL.** Полный `--clean-first` build падает на pre-existing `-Werror=format-truncation` в `tests/test_tty_file_io.c` (этот GCC): собирать только нужные tty-таргеты. Записано в `facts-windows.md`.

**Дальше.** H5M (mac): CRC контейнера, case-путь, BOM, INI, Recent, invisibles, recovery 64 МБ — на mac-машине, туда же верификация H1/H4. Затем H6 (производительность).
## 2026-12-13 — P3-H6 (производительность): line_len, break-листы, lex_gen, scan_md, probe клипа

**Ритм.** План `docs/notes/plan_p3_h6_perf_2026-12-13.md`, независимый аудит
`docs/notes/audit_plan_p3_h6_perf_2026-12-13.md` (approve-with-changes: тест
line_len не проходил бы без сброса scratch — вставка сама флаттит строку через
`cells_before/after_edit`; тест probe не дискриминировал при PATH=только tmp и
тёк без teardown; латч бюджета однострочными строками не взводится; MD-тест
обязан идти через tier-B view; «тест #6 невозможен» — ложно). Коммит
«план+аудит» — `8ea4cc1d`.

**H6A (ядро/win32).** `brd_doc_line_len` читает метаданные: активная строка —
`brd_gap_len(line->gap)`, чистая — `text_len`; `brd_doc_line_bytes` не тронут,
больше не флаттит активную строку на каждом бюджете/lex-проверке (insert-путь
по-прежнему копирует через `cells_before/after` — записано в риск).
`breaks_compose` канонизирует 2-точечный список однострочной строки в NULL
(`count <= 2`): edit/merge больше не ставят ~32 B на строку, бюджет 64 МиБ не
выгорает. `g_font_families` переехал в `struct EditRenderer` — две панели с
разными возможностями таргета больше не перетирают emoji-списки (код-онли).

**H6C (лексер).** `scan_md` получил бюджет форвард-сканов
`BRD_LEX_MD_SCAN_BUDGET` (64 KiB) на строку: `md_link_end` и emphasis-скан
списывают пройденное, при исчерпании конструкт не распознаётся и остаток строки
остаётся plain (строка 32 KB из `[x` — было ~2.6·10^8 байт-операций). Счётчик
`brd_lex_debug_md_scan_bytes()`. `lexa_line_spans_impl` больше не инкрементит
`doc->lex_gen` при продвижении головы watermark'а: свежесть доставляется
построчным `a_span_gen`, глобальный bump зря инвалидировал tier-B и bracket
кэши (путь `brd_lex_span_kind_at`); остальные прогресс-бампы сохранены,
комментарий `brd_lex.h` уточнён.

**H6B (tty).** `run_read` расщеплён на `run_read_until(argv,out,len,deadline,
*timed_out)`; probe инструментов клипа идёт с 500 мс на инструмент и 1500 мс
общим пределом, таймаут **не** кэшируется как «инструмента нет» (`s_probe_ready`
остаётся false), определённый отказ кэшируется; шов
`tty_clip_exec_debug_reset_probe`.

**Тесты и дискриминация.** Новые: `DocFixture.LineLenDoesNotFlatten` (сброс
scratch после вставки, как в `LineBytesSurvivesScratchFailure`),
`WrapFixture.single_row_edits_allocate_no_breaks` (400 строк, ensure_line,
`brd_wrap_bytes` не растёт, `byte_cell`/`cell_col` false),
`LexFixture.md_inline_spans` и `md_bracket_line_scan_is_bounded` (через
`lex_whole_view`, tier B), `DocFixture.span_kind_at_keeps_lex_gen` (после
attach `valid_to=1`, `a_next_row=0`: gen не меняется, `valid_to` стал 2),
`TtyClipProbe.ProbeHangingToolsIsBounded` (PATH с добавлением, шимы
`/bin/sleep 3`, teardown восстанавливает PATH/backend/probe). Снятием фиксов по
одному проверено: все пять падают на старом коде; WSL-тест на старом probe —
true за ~6 с, на новом — false за 1.5 с.

**Гейты.** Windows Debug 74/74 blocking + skip-check + perf 4/4
(`gate.bat`). WSL Ubuntu-24.04: `/tmp/b4_h6`, `--clean-first` только
`test_tty_clip` (полный build падает на pre-existing `format-truncation`),
`ctest -R 'test_tty_clip$'` — passed за 1.5 с. Release/Asan не гонялись.

**Дальше.** H6M (mac PrintPainter, E24-1) и H5M/H1/H4 — на mac-машину; затем
H7 (CI/инструменты) и H8 (пул/тест-инфраструктура). Бесхозные E15-2/E15-3/E15-5
(win32-рендер) — отдельный пакет, зафиксировать в handoff.
## 2026-12-13 — P3-H7 (CI/релиз и инструменты): workflow'ы, приёмка, генераторы, policy

**Ритм.** План `docs/notes/plan_p3_h7_ci_tools_2026-12-13.md`, независимый
аудит `docs/notes/audit_plan_p3_h7_ci_tools_2026-12-13.md`
(approve-with-changes: ZWJ в `gen_foo3.py` испорчен — смена пути перезаписала бы
fixture; `profile.bat` вёл на несуществующий ассет; `-KeepOut` без `Test-Path`
падал; `pdf-printer` — имя, не `True`; `linux-core` уже с таймаутом; остаток
E10-4/E10-5 и K3-5 не назначены). Коммит «план+аудит» — `243f229d`.

**CI/релиз (`656e4005`).** `release.yml`: `timeout-minutes` 5/60/15
(version/windows/publish); версия передаётся через `env` и валидируется
(`0-9A-Za-z.+-`), в `run:` больше нет `${{ }}`-подстановок (включая pwsh
`${env:VERSION}`); пять actions запинены по SHA (`checkout`, `upload-artifact`,
`download-artifact`, `setup-msbuild`, `action-gh-release`); workflow-level
`contents: read`, `write` только у `publish`; `linux-core`/`macos-core` —
явный read; `macos-release` — `env`-версия. Комментарии над `files:`/`body:`
фиксируют намеренные два ассета и ручной блок «In this build» (E10-9/10 без
изменения поведения). `build.bat Asan` — алиас `DebugAsan` (раньше создавал
`build\Asan` с `CMAKE_BUILD_TYPE=Asan` без `BRED4_ASAN`); `profile.bat` —
`setlocal` и пути от `%~dp0` к `assets\perf\sample_minified.js` (E10-14/B2).

**Инструменты (`78b9442d`).** Приёмка: `-KeepOut` удаляет только старый
`result.txt` с `Test-Path` (живую песочницу ловит проверка процессов);
smoke-вердикт переехал на host — `exit 4` при `*-app=False` и при
`cli-*-ok=False`, если `pdf-printer` непустой (`PrintUi` информационный);
`build_capture.bat` проверяется по коду возврата; удалена мёртвая
`Invoke-WinappUi`; EAP восстанавливается через `try/finally` (host 1 место
после удаления, guest 2); ps1 стали ASCII; `capture_dxgi.cpp` проверяет
`bits`/`CreateDIBSection` и `dev.As(&dxgi_dev)`. `sandbox_run.py`:
`--lock-wait` валидируется (нет значения/не число/NaN/inf/отрицательное →
exit 2), потеря heartbeat — дослушать харнесс (его `finally` убирает
песочницу) и вернуть 5. `sim_session_end.ps1`:
`SendMessageTimeout` (`SMTO_ABORTIFHUNG`, `-TimeoutMs` 60 с), проверка
доставки и veto `WM_QUERYENDSESSION` → exit 3. `gen_edit_replay.py` — help
`--revs/--from-sha` приведён к коду. `gen_foo3.py` — исправлен skin-tone ZWJ
(`base+skin+ZWJ+laptop`) и путь на `assets/render/foo3.txt`: 673 байта,
`git status` чист. `--check` добавлен в gen_schemas/gen_encoding_samples/
gen_perf_assets, в `generated_tables` подключены все четыре (gen_test_font
тоже), gen_width_table исключён комментарием. mc-скрипты: sourced-детект
bash+zsh (`ZSH_EVAL_CONTEXT`), `.bak` только при отсутствии, запись in-place
(`cat >`) сохраняет symlink/mode у ini и rc, `--clean-rc` удаляет только две
точные строки.

**Policy.** `test_hermetic`: добавлены `GetForegroundWindow`,
`GetKeyboardState`, `GetCursorPos` и real-time API (`time(`, `clock(`,
`clock_gettime`, `gettimeofday`, `GetTickCount`) с identifier-boundary;
`test_brd_doc` perf-кейс переведён с `clock()` на санкционированный
`test_now_ms()`. `fs_policy`: `win_path_canonical` проверяется как вызов (не
подстрока), в deny-list добавлены `SHGetKnownFolderPath`, `ShellExecuteW`,
`ShellExecuteExW`.

**Проверки.** `gate.bat`: 74/74 blocking + «no skipped tests» + perf 4/4.
`generated_tables` (новые 4 проверки) — 1.35 с, ok. Скрипты
`check_test_hermetic`/`check_fs_policy` — OK на текущем дереве.
PowerShell-парсер: три ps1 ok; `sim_session_end -List` без bred4 → exit 1.
`sandbox_run --lock-wait` (пусто/abc/nan/1e999/-5) → exit 2. `gen_* --check`
и `gen_foo3` — ok (673 байта). WSL Ubuntu-24.04: 14/14 mc-проверок (bash и
zsh sourced без `-e`, EDITOR=br4, symlink/mode, `.bak` не перезаписан,
точные строки rc). `build.bat Asan` создаёт только `build\DebugAsan`,
`test.bat core Asan` 40/40. Workflow'ы разобраны GitHub
(`gh workflow list`: Release/macOS release/macOS core/Linux core активны).

**Дальше.** H8 (пул и тест-инфраструктура: E10-1/E11-3 тайминговые assert'ы,
реплей-корпус, monkey opt-in, вакуумные тесты). Mac-долги H5M/H6M/H1/H4 — на
mac-машине; полнота policy-списков и CI-джобы slow/perf/sanitizer — в handoff.
## 2026-12-13 — P3-H8 (пул и тестовая инфраструктура): page size, oom, gap, monkey, replay

**Ритм.** План `docs/notes/plan_p3_h8_pool_tests_2026-12-13.md`, независимый
аудит `docs/notes/audit_plan_p3_h8_pool_tests_2026-12-13.md`
(approve-with-changes: один spill-слот не эквивалентен «earliest unrecovered»;
`alen+blen` переполняется до проверки; жёсткий page_size фейков ломает guard;
«column paste» не колоночный). При реализации механизм #3 уточнён ещё раз:
per-kind `first_pending` ломает `KindsAndMarkIsolation` (второй отчёт того же
вида после нового mark должен быть виден) — принят «кольцо 8 + carry 32
вытесненных unrecovered (FIFO)», правка плана/аудита — `ae6beaa6`.

**Пул и OOM (`e25d7838`).** `VMemOps.page_size` (win 4096, tty/mac sysconf,
posix — тот же вычислитель, что у `align_range`, fault-фейк делегирует);
`FLO_PAGE_SIZE` = 16K и для linux aarch64; `flo_pool_create` отказывает
(`brd_oom_report("flo","page_size_unsupported")` + NULL) при странице ОС больше
flo-страницы и при NULL vmem. Кэш page-size в tty/mac — `_Atomic long`,
`sysconf <= 0` → платформенный fallback. `brd_oom`: вытесняемая unrecovered
запись уходит в carry (32, FIFO), `recover_since` чистит и её, запрос видит оба
списка — «единственный unrecovered» больше не теряется в окне до 40 отчётов.
`brd_gap`: `alen+blen` проверяется до суммы, `len+BRD_GAP_INITIAL` — в
create/create_parts (report + `slab_put`), grow-overflow пишется в журнал,
`brd_gap_delete` клампит `count > len - pos`, `shrink` не переполняет.

**Тесты (`4c24cf6b`).** Тайминговые `ASSERT_TRUE_MSG(ms<2000)` → `TIMING_ASSERT`,
к ним строгие twins `test_mru_win32_perf`/`test_recovery_win32_perf`
(`BRED4_STRICT_TIMING=1`, perf-проход 6 тестов, non-blocking). Monkey: валидация
**по умолчанию включена** (`BRED4_MONKEY_VALIDATE=0` выключает), seed 0
санитизируется и в env-переопределениях, в обе цепочки добавлены
`PASTE_PLAIN`/`TOGGLE_WRAP` (block-цепочка wrap не имела). `test_brd_doc`:
`max_before` считается `brd_cells_recompute_max` **до** пометки stale;
`EnterSplitsMidLine` проверяет `es_fail`. `test_flo_pool`: guard-тест (фейк
64K, reserve не вызван, отчёт), `g_fault_vmem.page_size` делегирует,
`SqueezeStopsAndPoolStaysValid` переписан на дыры 8K (прежние 560 B не доходили
до commit) и теперь `ASSERT_FALSE` на отказе, `TwoMillionLiveAllocations`
проверяет возврат squeeze, новый `SqueezeCompactsLiveBlocks` двигает блоки.
Replay: новые op'ы `REPLAY_PASTE_PLAIN`/`REPLAY_PASTE_CLIP`, файл
`tests/test_edit_replay_spikes.c` с 4 рукописными кейсами (block-delete,
column cut/paste round-trip, undo/redo, plain multi-line paste) — ожидания
посчитаны вручную, движок гоняет оба массива; `test_edit_replay_spikes.c`
в `data_only` hermetic-скана.

**Ловушка.** `sed -i` в Git Bash перевёл три CRLF-файла в LF (огромный диф);
восстановлено `unix2dos`, отдельный коммит `bfd73f65`; net-диф стал 5 строк.
После восстановления fast 71/71.

**Проверки.** `gate.bat`: 74/74 blocking + «no skipped tests» + perf 6/6.
Asan `build.bat DebugAsan` + `test.bat core Asan` — 40/40. WSL Ubuntu-24.04:
`/tmp/b4_h8`, `--clean-first` target `test_tty_app` — compile чисто, 1/1.
Отдельно: replay 12 кейсов (8 git + 4 spike) ok, monkey (валидация вкл.) 3/3,
`test_mru_win32` 17/17, `test_recovery_win32` 15/15, twins 2/2. Fast 71/71.

**Этап.** Пакеты H1–H8 закрыты. Остаются mac-долги H5M/H6M и верификация
H1/H4 на mac-машине; в handoff — хвосты E7-6/E7-7, A1-2/A1-7, A1-9 ownership
(print-воркер в журнале команд), полнота policy-списков, CI-джобы
slow/perf/sanitizer, рост git-корпуса реплея.
## 2026-12-14 — Ревью CI-гейтов C1 (c0691a0d..20400e88)

**Ревью.** После `git pull` прогнано `/review` по спеке `docs/notes/plan_c1_ci_gates_2026-12-14.md`; отчёт — `docs/notes/review_c1_ci_gates_2026-12-14.md`. Две независимые оси (Standards, Spec) отдельными read-only агентами; сверены воркфлоу, план/аудит и прогоны GitHub Actions.

**Находки.** C1D не сделан: `memo/facts-common.md`, `memo/facts-macos.md`, `docs/BUILD_LINUX.md`, `memo/log-macos.md` не обновлены и противоречат коду (пин 24.04, split 61/3/1/64). Sanitizer-гейт красный на 20400e88: ubsan `tty_session.c:358` null arg, tsan SEGV в `test_brd_doc*`; фикса и зафиксированного хвоста нет. Mac не перепрогнан на HEAD (20400e88 правит `tests/test_tty_file_io.c`). Правка tty-теста планом не заказывалась. Механика воркфлоу сошлась (6 джобов, пины, таймауты, счётчики Linux 61/3/1/64, mac 76+2); остаток — санитайзеры.
## 2026-12-14 — Windows после pull: гейт зелёный

**Pull.** Забраны `0cd1fc30` (handoff 17:18, запись C1 в mac-логе, `td_path` отклоняет усечение). Прочитан `handoff/handoff-2026-12-14-171847.md`: C1 закрыт — Linux 6/6 (49272849207), mac на текущем HEAD (49273453634); санитайзер-находки (UBSan null+0, TSan-шимы glibc, `format-truncation`) и доки закрыты коммитами после `20400e88`; следующие фронты — Windows CI, A1-9, E15-2/3/5, E7-4, E24-1.

**Windows-гейт.** `gate.bat` на `0cd1fc30`: Debug-сборка чистая, ctest 74/74 blocking (fast 71, slow 3, win32 22), «no skipped», perf 6/6; 121.5 с + 7.4 с. Обязательный первый pull-прогон после T1/C1 пройден; `test_lex_notice_win32` зелёный.
## 2026-12-14 — A1-9: потоковый OOM-журнал

**Постановка.** Handoff 17:18 вынес A1-9 (ownership отчёта) отдельным решением. Аудит плана (`docs/notes/audit_plan_a1_9_oom_ownership_2026-12-14.md`) установил: живой misattribution сегодня невозможен — print-пути `brd_oom_report` не зовут (`brd_print_spans.c:26-34` тихо возвращает false, layout маршалится на UI, GDI-поток только рисует), lexer защёлкивает `a_oom` молча. Дыра латентная: журнал процесс-глобальный, а контракт и все потребители — однопоточные (UI); `brd_oom.h:49-53` при этом утверждал отчёт print-воркера.

**Решение.** Журнал стал потоковым целиком: `g_seq`/`g_ring`/`g_carry`/`g_carry_n` — `_Thread_local` (8 + carry 32 на поток), `g_lock` удалён, mark и оба запроса thread-affine, hook остался глобальным `_Atomic`. Отвергнуты owner-id с фильтрацией (общий бюджет) и глобальный seq (прокрутка слота зависела бы от чужих потоков). Кейс `ThreadJournalIsolation` в `test_brd_oom`: worker сообщает `malloc`, main не видит его до и после своего `recover_since`, worker видит `MEMORY`; assert'ы только после join. Под TSan — pthread-шим для `test_brd_oom` (`CMakeLists.txt`).

**Проверки.** Debug `test.bat core` 40/40, фильтр нового кейса ok; DebugAsan `test.bat core Asan` 40/40; `gate.bat` 74/74 blocking + «no skipped» + perf 6/6. TSan локально на Windows нет — покрытие Linux-сан-джобами C1 и mac-машиной. Обновлены `docs/ARCHITECTURE.md:326-328` и `memo/facts-common.md:183-184`.
## 2026-12-14 — E15-3/E15-5: WARN-деградации и динамические fill'ы

**Срез.** E15-2 закрыт ранее (`4c6ef457` + `record_glyphs_skips_failed_fill`), E15-1/E15-4 — `b3990411`/`c8a59ec2`. Остаток — E15-3 и E15-5; план и аудит — `docs/notes/plan_e15_win32_render_2026-12-14.md`, `audit_plan_e15_win32_render_2026-12-14.md`.

**E15-3.** Release не имел способа включить лог вообще (`win_log_set_level` звался только на shutdown, CLI-флага нет) — аудит снял исходную премису плана. Добавлен env `BRED4_LOG=off|error|warn|info|debug|trace` в `win_log_init` (app-сборки; `WIN_LOG_TEST` не читает — герметичность). Три деградации glyph-policy → `WIN_LOG_WARN` с one-shot дедупом: `utf16 clusters != map` — раз на renderer, `DrawGlyphRun rejected` и `cluster sum != width` — раз на процесс; проверка суммы под порогом WARN, TRACE-логи остались под `debug_checks`.

**E15-5.** `MAX_FRAME_FILLS` (256, стек) убран: буфер fill'ов живёт в renderer, ёмкость `2*viewport_rows+12+brk_len0+brk_len1`, растёт `grow()`; дроп или отказ аллокации — ERROR раз на renderer (не молчание). Диагностика: `record_frame_fills_auto` (полный путь paint'а, счётчик дропов); `record_frame_fills` сохранил контракт «кап задаёт тест». Тест `render.frame_fills_capacity_covers_tall_block`: локальный renderer на 300 видимых строк, block 0..399, dropped 0, n ≥ 600.

**Проверки.** Debug `test.bat win32` 22/22, фильтр нового кейса ok; DebugAsan `test.bat win32 Asan` 22/22; `gate.bat` 74/74 blocking + «no skipped» + perf 6/6. Обновлены `docs/ARCHITECTURE.md:446` и `memo/facts-windows.md:25`.
## 2026-12-14 — VM-приёмка BRED4_LOG (ReleaseStatic)

**Срез.** Живая проверка env-переключателя E15-3 в персистентной VM `bred4win32-20261212-222611-01` (интерактивная сессия через scheduled task; окно создаётся, приложение закрывается штатно). Обычный Release в золотом образе не стартует — динамический CRT (`vcruntime140.dll`), процесс умирает до `WinMain` (нет даже лога с `BRED4_LOG=trace`). Для чистой машины собран `build/ReleaseStatic` (static CRT) — он и деплоился.

**Матрица.** `default` (env unset): в логе только exit-записи (108 B: `flo exit: 0 live blocks`, `=== bred4 exit ===`), стартовых INF нет → дефолт OFF. `trace`: 3052 B, INF `dark: dmlib`/`render: target=d3d`/шрифты → уровень включается в Release. `warn`: 108 B, INF подавлены; exit-запись есть штатно (shutdown поднимает уровень до INFO). `bogus`: ровно как default → невалидное значение игнорируется. `=== bred4 start ===` в Release отсутствует by design (баннер под `#ifdef _DEBUG`). В headless-прогоне session 0 с `warn` в лог прошли WRN (`render: d3d unavailable`) — WARN при уровне warn виден.

**Артефакты.** `C:\HyperV\WinRT\projects\bred4win32\results\e15logcheck\{default,trace,warn,bogus}.log` + `results.json`. VM оставлена как персистентная, лишних процессов и задач не осталось.
## 2026-12-14 — Release-гейт переведён на ReleaseStatic

**Решение.** Динамический `Release` оставлен как dev-сборка (динамический CRT, запускается только на машине с VC runtime), но `gate.bat release` теперь собирает и гоняет `ReleaseStatic` — ту же конфигурацию, что уходит в тег (`.github/workflows/release.yml:74-85`). Причина: локальный release-гейт проверял не тот артефакт, а обычный `Release` в чистой VM не стартует (подтверждено VM-проверкой BRED4_LOG).

**Правки.** `gate.bat` (build + ctest + JUnit skip-check + perf → `build\ReleaseStatic`), `AGENTS.md` (формулировка release-гейта), `README.md`/`README_RU.md` (второй аргумент `test.bat`, описание `gate.bat release`), `memo/facts-windows.md:11`, `docs/PLAN.md:1560`.

**Проверка.** `gate.bat release`: Debug 74/74 + «no skipped» + perf 6/6; ReleaseStatic 74/74 + «no skipped» + perf 6/6 (release-прогон ~117 с).
## 2026-12-14 — Win32-аудит оформлен как skill

**Вход.** Пользователь предложил внешний план аудита чистого C/WinAPI (`docs/notes/winapi_c_audit_plan.md`) и спросил, стоит ли прогонять его и оформить skill. План полезен как структура классов проверок, но наполовину не про этот проект: здесь C17-ядро + Win32/C и тонкий C++ слой COM/D2D, Win7-пол и зрелые policy-гейты. Пункты про `TCHAR`, `sprintf`, реестр, `CreateThread` и общий DLL-hijacking уже закрыты сборкой и политиками; реальные риск-центры другие — COM/D2D/DXGI lifetime и device loss, worker печати, shutdown-порядок, clipboard `HGLOBAL`, границы путей/процессов.

**Сделано.** `.agents/skills/win32-audit/SKILL.md`: read-only проход из 8 шагов с критериями готовности, карта горячих файлов, инварианты (рендерер за `EditRendererVtbl`, Win7-база, GDI-печать, core без `windows.h`, герметичные тесты), severity P1/P2/P3 и выход в `docs/notes/audit_<дата>.md` плюс запись в `memo/log-windows.md`. В `memo/facts-windows.md` добавлен указатель рядом с release-skill.

**Не сделано.** Сам аудит не запускался: skill оформляет повторяемый проход, а не заменяет его. Исходный `docs/notes/winapi_c_audit_plan.md` оставлен как есть (untracked) — при необходимости его можно удалить отдельно.

**Проверка.** Skill виден в списке ZCode; файл прочитан после записи. Гейты не гонялись: правка не трогает код и сборку.
## 2026-12-14 — Разбор второй версии WinAPI-плана

**Вход.** `docs/notes/winapi_c_audit_plan_v2.md` — редакторская версия с confidence-уровнями, сохранением/round-trip, gap/undo, D2D/COM, IME, clipboard и печатью. Полезнее первой: часть пунктов точно про этот проект, но многие либо уже закрыты, либо не применимы (файл ограничен 256 МиБ, mmap нет, реестра/ShellExecute/DllMain нет).

**Взято в skill.** Достоверность `CONFIRMED`/`LIKELY`/`SUSPECT`, группировка однотипных находок, «проверено и чисто»/«не просмотрено», таблица `severity × confidence`, ТОП-3 с S/M/L. Добавлен отдельный шаг «Сохранение и целостность данных»: round-trip без правок, неизменённые строки из исходных байтов, атомарная замена, метаданные/ADS/hard links, конкурентный доступ, `WM_QUERYENDSESSION`/`WM_ENDSESSION`. В COM/D2D добавлены device-dependent vs independent, баланс `BeginDraw`/`EndDraw`/clip/transform, `Resize` с `0×0`, UTF-16-индексы DirectWrite, граница `extern "C"`; в clipboard — чтение с `GlobalSize`/`GlobalLock` без доверия NUL; в карту — контракты `flo_pool`/gap/undo/snapshot и швы `BrdEditEnv`/`VMemOps`.

**Отброшено.** Общий список `strcpy`/`TCHAR`/`strsafe`, реестр, `/sdl`/`/Qspectre`/`/CETCOMPAT`/`activeCodePage`, проверки >4 ГБ и SEH вокруг mmap — no-op или Win7-мимо. Позиционирование IME не оформлено как новая находка: это известный открытый пункт `docs/PLAN.md`.

**Проверка.** Skill обновлён; сам аудит не запускался. Исходные планы оставлены untracked.
## 2026-12-14 — Аудит Win32-слоя

**Метод.** Read-only, шесть срезов (`main/session`, `save/recovery`, `edit/input/clipboard`, `renderer/COM`, `print`, `dialogs/dark`), каждый файл среза прочитан целиком; независимые агенты + проверка каждой находки по коду. Отчёт — `docs/notes/audit_2026-12-14.md`.

**База.** `build.bat Debug` ок; `test.bat fast` 71/71 (34.65 с), policy-гейты зелёные; NX/DYNAMICBASE/HIGHENTROPY_VA присутствуют, `/guard:cf` нет (P3); ASan/Release и живой exe не запускались.

**Итог.** 3 P1: UAF в GDI-печати (`session_teardown` публикует `orphaned=1` до освобождения COM-квартиры, worker успевает `session_free`); вечный startup-recovery цикл на `NO_POOL` (`win_main.c:1847` возвращает файл в `.brd` и снова его claim'ит); toolbar разрушается из `WM_SETTINGCHANGE` во вложенном modal-loop и после пересоздания остаётся 0×0. 15 P2: молчаливая потеря Settings-write, системный Save As без папки теряет имя, recovery-карантин при OOM, end-session без проверки записи, `ReplaceFileW` без fallback, свежий dead `.claim` висит 24 ч, D3D-resize без rebind, pane 0 без редактора, UNC-stat в `WM_ACTIVATE`, mouse capture после wrap, find-попап Alt+F4, print stale message/shutdown/UI-block, clipboard overflow (SUSPECT). Полный P3-список — в отчёте.

**Отброшено.** Recovery-write size cap (пул 512 МБ < 768 МиБ), «atomic save противоречит header» (fallback документирован), IME positioning (известный пункт PLAN), D3D factory race (только UI-поток).

**Дальше.** Фиксы отдельным проходом с regression-тестами: print lifetime, crafted-snapshot startup-loop, failure-injection save/recovery. Тесты/гейты не менялись.
## 2026-12-14 — P1-трио по аудиту Win32

**Recovery.** Вечный startup-цикл на `NO_POOL` закрыт: цикл вынесен в
`win_recovery_restore_loop` (`win_recovery.c/h`), `wWinMain` передаёт claim/install/fail
колбэками, а на `NO_POOL` loop выходит, оставляя `.brd` для следующего запуска.
Регрессия — `RestoreLoop.StopsOnNoPool/ContinuesAfterInvalid/StopsWhenNoClaims`.

**Печать.** Last-holder handshake вынесен в `win_print_gdi_handoff.c/h`: UI сначала
отпускает COM-квартиру (`session_release_com`), затем публикует `orphaned=1`; worker
освобождает сессию только после этого. `session_teardown` больше не трогает `s->co_init`
после публикации. Регрессия — `Handoff.ui_releases_before_publish/worker_done_first_makes_ui_free/
reset_allows_next_job` (50/50 в `test_print_gdi_win32`).

**Toolbar.** `win_toolbar_set_dpi` больше не разрушает control: image list
пересобирается на месте (`TB_SETIMAGELIST`, `ImageList_*`), старый список
освобождается после установки нового, `win_toolbar_create` ставит image list до
`TB_ADDBUTTONS`; `apply_theme_kind` перекрашивает без `DestroyWindow`, 0×0-регрессия
уходит. Новый headless-таргет `test_toolbar_win32` (скрытый parent + реальный
toolbar) проверяет, что HWND и число кнопок переживают `set_dpi(96/120)`.

**Проверки.** `build.bat Debug` ок; `gate.bat`: 75/75 blocking, no skipped, perf 6/6.
Отчёт аудита `docs/notes/audit_2026-12-14.md` помечен статусом P1-трио.
## 2026-12-14 — VM S6: смена темы и toolbar

**Сценарий.** В `tools/accept_vm/guest/driver.ps1` добавлен S6: приложение стартует с
`doc.txt`, снимается `s6-before-light`; системная тема переключается через
`HKCU\...\Themes\Personalize` + broadcast `WM_SETTINGCHANGE("ImmersiveColorSet")`,
снимается `s6-after-dark`; возврат в light и `s6-after-light`. На каждом шаге ищется
`ToolbarWindow32`, проверяются `IsWindowVisible`, `GetWindowRect`, `TB_BUTTONCOUNT` и
`IsWindow(main)`; S6 документирован в `tools/accept_vm/README.md`.

**Результат.** `run-acceptance.ps1 -Mode smoke -Scenarios S6` — PASS 8/8. Toolbar:
HWND `721608`, rect `32,77,1016,113` (984×36), 16 кнопок — одинаковы в light, dark и
обратно; после dark иконки/фон перекрашены, после возврата снова светлые. Закрытие
`exit=0`, `flo exit: 0`, `no LEAK`. Использован свежий `DebugStatic` (12 137 984 B)
из дерева с P1-фиксами.

**Артефакты.** `C:\HyperV\WinRT\projects\bred4win32\results\bred4win32-20261212-222611-01\20261214-212402\`
(`result.json`, `driver.log`, `bred4_dbg.log`, `screens\s6-*.png`). VM оставлена
запущенной; приложение закрыто.
## 2026-12-14 — P2 data-loss: recovery, atomic save, end-session, claims

**План и аудит.** `docs/notes/plan_p2_data_loss_2026-12-14.md` (ред. 2),
независимый аудит `docs/notes/audit_plan_p2_data_loss_2026-12-14.md`
(approve-with-changes: core OOM всё ещё INVALID, `ShutdownBlockReasonQuery`
нельзя звать кросс-процессно, claim-handoff родитель→ребёнок требует grace,
политика quarantine без теста). Все блокеры/ major учтены в ред. 2.

**Core/recovery.** `BrdDocLoadStatus {OK,INVALID,POOL,OOM}` и
`brd_doc_from_file_ex`/`brd_doc_from_snapshot_ex`; `brd_snapshot.c` переведён на
`brd_malloc/brd_calloc` (OOM-инъекция). `win_recovery` получил
`NO_MEMORY`/`IO`, `win_recovery_status_retryable` (NO_POOL/NO_MEMORY/IO);
restore loop останавливается на retryable, `recovery_quarantine_claim`
делегирует helper'у (unclaim вместо `.bad`), `recovery_install` ставит
`NO_MEMORY` при отказе пула. Тесты: `LoadStatusReportsOOM`, `Retryable`,
`RestoreLoop.StopsOnNoMemory/StopsOnIo`.

**Atomic save.** Общий `win_file_commit_temp` с `WinFileCommitOps`:
`ReplaceFileW` → `MoveFileExW(REPLACE_EXISTING|WRITE_THROUGH)` fallback; параметр
`prefer_replace_err` сохраняет `ERROR_SHARING_VIOLATION` на atomic-пути и move-код
на temp-commit. Используется `win_file_write_atomic` и `win_file_temp_commit`;
тесты `CommitFallsBackToMove/ReplaceSuccessSkipsMove/NoTargetUsesMove/
BothFail...` (26/26).

**End-session.** `recovery_write_if_dirty` → bool; `WM_QUERYENDSESSION` при
отказе создаёт `ShutdownBlockReasonCreate` и возвращает FALSE, при успехе
разрушает reason; `WM_ENDSESSION` при отмене снимает reason; unblock
централизован в `recovery_forget` (save/open/new/close) с `IsWindow(g_main)`.
Логи `endsession: blocked/allowed/unblocked`.

**Claims.** `REC_CLAIM_GRACE_SECS 300`: `.claim` сначала проверяет владельца;
живой — keep; мёртвый и старше 5 мин — unclaim; молодой мёртвый — keep
(handoff-окно). Тесты `CleanupKeepsYoungDeadClaim`,
`CleanupReclaimsDeadClaimAfterGrace` (23/23).

**Проверки.** `gate.bat`: Debug 75/75, no skipped, perf 6/6. VM на свежем клоне
`bred4win32-20261214-220637-01`: S6+S7 PASS 14/14; S7 — dirty `*`,
`WM_QUERYENDSESSION`=0, лог `endsession: blocked`, save (202), заголовок чист,
повторный query=1, close exit 0, `flo exit: 0`, no LEAK; S6 toolbar
HWND/984×36/16 кнопок стабилен. Артефакты:
`C:\HyperV\WinRT\projects\bred4win32\results\bred4win32-20261214-220637-01\20261214-220721\`.
VM оставлена запущенной.
