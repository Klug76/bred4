## 2026-12-10 — Этап 5: документация и провенанс

**План и аудит.** `docs/notes/plan_docs_provenance_2026-12-10.md` (ред. 2) и `audit_plan_docs_provenance_2026-12-10.md`: четыре блокера — UCD-файлы лежат под плоскими именами (версия только в шапке), `emoji-data.txt` требует парсера `# Version:`, `string(JSON)` на CMake 3.28 не перебирает ключи объекта (manifest-чекер — Python), внешние записи манифеста проверяются по `<dir>/<name>` и у 6 из них bytes расходились с локальным файлом. Make-грамматика — локальная переформатированная копия upstream (`90ca413d`) с двумя правками `end`; сохранена, записаны `source_bytes`/`source_sha256`/`conversion`.

**Encoding-hint.** Одна генерируемая таблица `src/core/brd_file_types.{c,h}` из `tools/file_types.py` (+`tools/gen_file_types.py --check`): 11 типов, ASCII case-insensitive, BOM-политика; `brd_file_type_for_ext/path` + `brd_file_hint_for_path`. Windows `win_file_type.c` — тонкий адаптер (wide-расширение → ASCII, `_Thread_local` структура, имена `WIN_TYPE_BOM_*` и sentinel `BRD_ENC_AUTO` сохранены), mac `DocLoader` и tty `tty_cli_hint_for_path` (новый шов для теста) зовут core; `.ps1/.psm1/.psd1/.reg/.cmake` теперь UTF-8 и на mac/tty. Тесты: `test_brd_file_types` (5 кейсов, включая tie-break детектора) и `TtyCli.HintForPath`; Windows-тест не менялся.

**Manifest и проверки.** Исправлены 8 путей (`sh/`, плоские `diff/`/`git-base/`/`docker/`/`make/`), добавлен `path_semantics`, make — локальные bytes/sha + source, у 6 external-записей bytes приведены к локальным. `tools/check_grammars_manifest.py` проверяет 65 файлов (существование/bytes/sha256), ctest `grammars_manifest`. `tests/check_generated_tables.cmake` гоняет `--check` lex B/lang/font/UCD/fold/file-types (ctest `generated_tables`) и отдельно tier-A lex VM (ctest `generated_lex_vm`, slow, ~44 с); `--check` добавлен в `gen_tables.py`, `gen_fold_table.py`, `gen_file_types.py`. Все три теста регистрируются при найденном Python3, запуск `python -I -B` + `PYTHONDONTWRITEBYTECODE=1`. Чувствительность подтверждена мутациями: лишний байт в `brd_fold_table.c` → `generated_tables` красный, подмена sha в манифесте → `grammars_manifest` красный.

**UCD 18.0.** Скачаны `EastAsianWidth`, `DerivedCoreProperties`, `DerivedGeneralCategory` (extracted), `emoji-data` 18.0.0 под плоскими именами; `CaseFolding` уже 18.0.0. `gen_tables.py` читает `# Version:` для emoji, баннер `brd_unicode_tables.c` перечисляет все четыре источника; таблицы регенерированы (EAW 126, extend 390, ext_pict 156, word 821; fold 1533 пары), `test_brd_eaw`/`test_brd_width`/`test_brd_cluster`/`test_brd_search` зелёные; комментарий EAW-теста — 18.0. `tools/data/README.md` — URL/версии; `docs/third_party.md` — секция UCD с лицензией и заметкой, что `brd_width_table.c` (Consolas/fontTools) вне ctest.

**Документация.** README/RU переписаны под три фронтенда: pooled 512 МБ / документ 256 МБ / undo 32 МиБ, список C++ TU вместо «единственного», mac `./build.sh` (default Release, пути `build[/Release]/bred4.app`), Win7 GDI, downloads, tests, `memo/`. REQUIREMENTS — О2/О3/О4/О7/О9/Т1/Т16/Т17/Ф5; ARCHITECTURE — карта TU, ext-таблица, `-Werror`, CI manual, §11 (77 записей/75 блокирующих, sanitizer 65/64, Win32 24+policy), §13; PLAN — статус-блок, M8.5 «реализовано/принято частично», Win7 VM/принтеры — открыты; BUILD_LINUX — 63/63; AGENTS — пути `docs/...` и `memo/`; facts-common/macos — числа и новый провенанс-факт.

**Гейты.** Debug `ctest -LE perf` **75/75** + perf 2/2; DebugAsan **64/64**, UBSan **64/64**, TSan **64/64** (по 65 записей с perf), сборки чистые, `/Werror` нигде не сработал. Windows-прогон — после pull (общее ядро/CMake): `test.bat fast`, `gate.bat`; ожидание — +4 теста при Python (73 blocking) или +1 без Python (70 blocking). Живые приёмки этап не добавляет.
## 2026-12-11 — Этап 6: гигиена и прунинг истории

**План и аудит.** `docs/notes/plan_hygiene_2026-12-11.md` (ред. 2) и `audit_plan_hygiene_2026-12-11.md`: четыре блокера — filter-repo требует свежий/`--no-local` клон или `--force`, `--strip-blobs-with-ids` удаляет file-change (файлы в старых тегах отсутствуют, а не пустые), filter-repo удаляет `origin` (push с явным lease), force-push тегов триггерит release-workflows. Плюс пропущенный набор `src/core/lex/types/brd_lex_a_tables_*.c` (+28 МиБ), реальный пол pack (lex 91.5 МиБ, не-lex 38 МиБ) и кириллица в тестах/`tools/probes`.

**Мёртвый код и комментарии.** `PrintJobContext` без write-only `owner/ascent/font_px`; убран дубль-комментарий `win_vmem.c:14–17`; удалён неиспользуемый `win_path_equal_canonical` вместе с policy-правилом и упоминанием в ARCHITECTURE, тест `RecFixture.PathCanonical` переведён на прямой `win_path_canonical` (+`wcscmp`) без потери текущих проверок. Кириллица переведена в 7 production-файлах, комментариях тестов (cluster/codepages/detect/eaw/file/grid/save/search/sesc/soak/edit_win32/render_win32/tty_app/tty_decode) и `tools/probes/wic_probe2.cpp`; строковые data-литералы (кодировки/фикстуры) не тронуты.

**Сборка.** `CMakeLists.txt` предупреждает при `APPLE AND NOT BRED4_MAC_SWIFT` (нет GUI/smoke/`test_*_mac`/perf, счётчики ctest меньше), в санитайзер-деревьях — STATUS; `build.sh` печатает warning, если на Darwin нет Ninja.

**tty exec.** Новый `tty_exec.{c,h}`: дедлайн 30 с (`BRED4_TTY_EXEC_TIMEOUT_MS`), `setpgid`+SIGKILL группы, `WNOHANG`-reap. `tty_print_exec` — poll-чтение stdout/stderr на том же дедлайне, таймаут → exit 124 + `"timed out"`; EOF не блокирует `waitpid`. `tty_clip_exec` — без shell/popen: фиксированные argv через `fork`+`execvp` (PATH), read-probe неразрушающая, write — pipe с SIGPIPE-игнором, partial/EINTR-циклом и закрытым stderr; probe/read/write с таймаутом. Policy-исключение `popen(` и комментарии в `tty_clip_exec.h`/`check_fs_policy_tty.cmake` убраны, факт в facts-common обновлён.

**Прунинг (без LFS).** LFS отклонён после замера: 313 версий lex-таблиц — 531 МиБ распакованных, LFS не дельтит (клон стал бы тяжелее). `git filter-repo 2.47` (brew) прогнан в `git clone --no-local`; keep-set — все блобы HEAD, strip — 225 блобов/531.3 МиБ. Rehearsal: `HEAD^{tree}` = `60cec9c…` (совпал), strip-ID отсутствуют, `fsck` чист, pack 39.6 МиБ, Debug 75/75. Backup `git bundle --all` + verify. Перед push тегов tag-workflows `Release`/`macOS release` отключены `gh workflow disable`, после — включены. Push с явными lease: main `bbc48a2…→047217f…`, теги `v0.2.0`/`v0.2.1` переписаны. Рабочий репо: fetch/reset, reflog expire, gc — pack **37.5 МиБ**, `.git` 38 МБ; старый main удалён. Source-архивы старых тегов теряют генерируемые lex-файлы (release-бинарники целы); старые клоны требуют re-clone/reset — записано в `docs/BUILD_LINUX.md` и facts.

**Гейты.** Debug `ctest -LE perf` **75/75** + perf 2/2; DebugAsan/UBSan/TSan — по **64/64** (65 записей с perf), сборки чистые. Windows-прогон — после pull: `test.bat fast`, `gate.bat`, отдельно `test_print_win32`/`test_recovery_win32`; живая приёмка clipboard-фолбэка (pbpaste/xclip) не повторялась — fake-швы зелёные, реальный путь проверен code review.
## 2026-12-11 — Pull после Windows/WSL и проверка mac

**Синхронизация.** `git pull --ff-only` `57f9235..a9479c6` (8 коммитов с Windows-машины: GCC-13 фиксы tty/diag, Linux-ассет в release-workflow, проверка Ubuntu 22.04); затем коммит `64933f0` — статусные доки под этап 6/Windows/Linux (`PLAN`, `ARCHITECTURE`, `REQUIREMENTS`, `BUILD_LINUX`, `facts-common`). Удалённые коммиты уже содержали `memo/log-windows.md` и `facts-windows.md`; чужой лог не переписывал.

**Проверка mac.** `./build.sh Debug` — чисто (только прежние `ld: warning: ignoring duplicate libraries`); `ctest --test-dir build -LE perf` — **75/75** (77 записей), tty 11/11, `generated_lex_vm` 46.9 с, `test_brd_doc_stress` 13.4 с. HEAD `64933f0`.

**Итог.** Этапы аудита 1–6 закрыты на обеих машинах: Windows — `test.bat fast` 70/70, `gate.bat` 73/73 + 4/4 perf, `test_print_win32` 13/13, `test_recovery_win32` 15/15; WSL Ubuntu 24.04/22.04 — по 63/63. Остаются живые приёмки (принтеры, GDI `--out`, logout/shutdown mac, CentOS `lp`, TUI `br4`, clipboard-фолбэк) и реальный прогон release-workflow/ReleaseStatic перед публикацией.
## 2026-12-11 — Проверка release-workflow через workflow_dispatch

**Прогон.** `gh workflow run release.yml --ref main` → run `48772027200` (без тега, версия `0.0.0-dev`): `version` 6 с, `windows` 3m36s, `linux` 3m4s, `publish` пропущен (тег не ставился). Windows: `ReleaseStatic` собрался, `ctest -L core` 40/40, `-L policy` 9/9; Linux (ubuntu-22.04): 63/63, `strip` + `tar.gz` с `br4`. Артефакты `bred4-0.0.0-dev-windows-x64` и `bred4-0.0.0-dev-linux-x86_64` загружены (zip Linux-артефакта 5.31 МБ).

**Замечание.** Единственная аннотация — deprecation Node.js 20 у `actions/checkout@v4`, `actions/upload-artifact@v4`, `microsoft/setup-msbuild@v2`; на результат не влияет, обновить actions при следующем касании workflow.
## 2026-12-11 — Живая приёмка TUI br4 и дедлок pbcopy

**Стенд.** Одноразовый pty-харнесс (`/tmp/br4_term.py` + `pyte` в `/tmp/br4_py`, вне репозитория): `build/br4` под pty 120×40, `TERM=xterm-256color`, изолированные `XDG_CONFIG_HOME`/`HOME`; сценарии — `/tmp/br4_tui_accept.py`. Кадр проверяется эмуляцией экрана, не сырыми escape-последовательностями.

**Найденный дефект.** `Ctrl+A`/`Ctrl+C` в TUI не обновлял системный буфер: `tty_clip_exec.c:spawn` наследовал в ребёнке **write-конец** pipe, поэтому `pbcopy` не получал EOF и висел до 30-с таймаута; UI блокировался, `pbpaste` был пуст. Причина — переписывание clipboard-пути в этапе 6; fake-швы тестов её не видели, поймала живая приёмка.

**Исправление.** `spawn(argv, child_fd, parent_fd, child_reads)` закрывает в ребёнке `parent_fd`; `run_read` передаёт `fds[0]`, `run_write` — `fds[1]`. После правки: `pbpaste` получает `CLIPMARK-123\nsecond clip line\n`, `Ctrl+Q` выходит с кодом 0; внешняя вставка (`pbcopy` → `Ctrl+V` → Save) даёт `EXTMARK-456` в файле.

**Пройдено (pty).** F10-меню и Alt+F; Enter по пункту Open; Ctrl+F (`match 1 of 2`, `match 1 of 1`), F3, Ctrl+G, Ctrl+R; JSON-диагностика `4 err`, F8 по двум ошибкам и Shift+F8 назад; клик мышью (Ln 2, Col 4) и колесо (скролл); F6 split + Ctrl+W focus; Tab-completion в Open; File → Print to PDF (PDF 1.4); Ctrl+S, dirty-промпт `[Modified] Save changes? (y/n/Esc)`, Esc-отмена и `n`-discard; Ctrl+Q → exit 0. F9-меню и Settings Alt+Enter проверены в первом прогоне.

**Гейты.** `./build.sh Debug` чисто; `ctest --test-dir build -LE perf` — **75/75** после правки. Харнесс и `pyte` — временные, в репозиторий не входят.
## 2026-12-11 — Реальный logout на mac: session-end без диалога

**Находка.** Первый реальный logout с dirty-буфером показал обычный save-диалог и блокировал выход. В логе: `Handling Quit AppleEvent`, `workspace: power off`, но строки `quit reason:` нет — macOS 27 прислал quit AppleEvent без `kAEQuitReason`; `applicationShouldTerminate` видел `reason == nil` и шёл в `confirmDestructiveAction()`. Автоснимок при этом работал: контейнер `MCR4 0100` появлялся.

**Исправление.** `NSWorkspace.willPowerOffNotification` теперь выставляет `powerOffPending`; `MacQuitPolicy.sessionEnding(reason, powerOffPending:)` считает такое завершение session-end; `applicationShouldTerminate` пишет `quit reason: none session-ending=true (workspace power off)`, делает forced flush и возвращает `NSTerminateNow` без диалога. Коммит `67ca443`; `test_recovery_mac` дополнен тремя проверками `sessionEnding`, `ctest -LE perf` — **75/75**.

**Проверка (изолированные env, PID 6383).** Маркер `MARKER-LOGOUT-2`, сразу Log Out: диалога нет, `workspace: power off` → `quit reason: none session-ending=true (workspace power off)` → `flo exit: 0`; контейнер `rec-6383-…brd` 227 Б (`MCR4 0100`), `live.txt` не изменён. После входа relaunch (PID 7323) → prompt Restore → Save: `live.txt` получил `line2MARKER-LOGOUT-2`, контейнер удалён, лог `recovery: restored …`.

**Осталось.** Fast user switching, shutdown/restart, реальный `kAEQuitAll`; ветки Discard/Cancel на prompt восстановления.
## 2026-12-11 — Fast user switching на mac

**Проверка.** PID 7323, маркер `MARKER-FUS-1`, Lock Screen / Switch User → возврат: процесс жив, контейнер `rec-7323-…brd` (239 Б) обновлён сразу, `MARKER-FUS-1` внутри снимка, `live.txt` не изменён, строк `quit reason`/`flo exit` у PID 7323 нет. После `Cmd+S` маркер в файле, контейнер удалён.
## 2026-12-11 — Ветки Discard/Cancel на mac

**Discard.** Снимок `rec-7559-…brd` (255 Б, `MARKER-DISCARD-1`) создан через шов `BRED4_QUIT_REASON=rlgo` (лог `quit reason: logout session-ending=true`), затем запуск без шва → prompt → Discard: контейнер удалён, загружена дисковая копия без маркера.

**Cancel.** Снимок `rec-7611-…brd` (254 Б, `MARKER-CANCEL-1`) → Cancel: контейнер остался, приложение показало дисковую копию без маркера; следующий запуск снова дал prompt, Discard удалил контейнер. Диск (`live.txt`) не менялся ни в Discard, ни в Cancel.
## 2026-12-11 — Shutdown на mac и очистка /tmp при загрузке

**Проверка.** PID 7784, `MARKER-SHUTDOWN-1`, Apple menu → Shut Down: диалога нет; лог `workspace: power off` → `quit reason: none session-ending=true (workspace power off)` → `flo exit: 0`.

**Находка.** Стенд был в `/tmp/bred4-end-power-2026-12-11`; после boot macOS 27 очистил `/tmp` целиком — контейнер и `live.txt` исчезли. Для survival нужен persistent-каталог; повторяем на Restart в `~/bred4-end-restart-2026-12-11`.
## 2026-12-11 — Restart на mac: контейнер пережил reboot

**Проверка.** Persistent-стенд `~/bred4-end-restart-2026-12-11`, PID 1382, `MARKER-RESTART-1`, Apple menu → Restart: без диалога, лог `workspace: power off` → `quit reason: none session-ending=true (workspace power off)` → `flo exit: 0`. После reboot контейнер `rec-1382-…brd` (252 Б) на месте, `MARKER-RESTART-1` внутри, `live.txt` не изменён. Relaunch (PID 1375) → Restore → Save: маркер в файле, контейнер удалён, лог `recovery: restored …`. Стенд убран.
## 2026-12-12 — Terminal.app: визуальная приёмка br4

**Проверка.** `br4` в Terminal.app (125×32, `/tmp/br4_terminal/sample.json`): JSON-раскраска видна; строки CJK/emoji не разъезжаются, каретка/клик попадают; мышь (клик/колесо), Settings Alt+Enter, split (View → Split/`Ctrl+_`), `Ctrl+W` focus, `Ctrl+F` find, dirty-промпт — норма. F6/F8/F9/F10 на этой mac-клавиатуре/профиле не доставляются (fallback `Alt+F`/`Ctrl+W`, F3-алиасы `Ctrl+N`/`Ctrl+P`) — известное ограничение, код не меняется. Скриншот с цветами/ширинами — в чате; процесс закрыт.
## 2026-12-12 — Этап 2: сходимость лексера

**Подтверждение дефектов.** Оба дефекта из handoff воспроизведены тестами до правки. (1) Правка ниже головы скана при активном replay: `min_row >= lex_valid_to` не перевзводит replay, `a_old_valid_to` остаётся старым, сходимость воскрешает STALE-строки по сдвинутым индексам спанов и прыгает за правленый участок — тест падал на строке 72 (`0-6:3` против `0-3:6`). (2) Jump читал `pad[lex_valid_to]`, который прерванный проход не писал: после перевзвода посреди частичного скана `pad[old]` хранит до-правочный стек — тест падал на строке 21 (3 спана кода вместо одного комментария).

**Правки.** `brd_lex_note_content_change_range`: правка ниже головы при активном `a_converge` клампит `a_old_valid_to = min_row`; `a_spans_cache_commit_above` возвращает STALE/OLD только при `e->row < a_old_valid_to`; jump резюмится с `old - 1` по `pad[old - 1]` — обе ветки, включая старую `old == line_count`, которая объявляла документ просканированным, не пересканировав последнюю строку. Обновлён `docs/notes/lex_a_scheduler.md` (§3.1).

**Тесты.** `convergence_second_edit_below_head` (Enter ниже головы), `convergence_jump_written_pad` (перевзвод после прерванного прохода), `convergence_jump_cr_only`, `convergence_jump_undo` (undo/redo двух правок); `convergence_small_edit` поправлен: после jump последняя строка сканируется отдельным шагом, поэтому первый `scan_step` возвращает false. `test_brd_lex_a_doc` — 80/80.

**Побочный кросс-платформенный фикс.** Pull принёс P1 tty-детект (`2d96f38`): два mac-only теста (`WideAndEscapeClusters`, `MenuUndecodableNavWorks`) ждали escape-байт из жёсткого UTF-8, теперь `\xff` детектится как 1251-текст — файлам добавлен UTF-8 BOM; `BinaryOpenShowsToast` использовал 6-байтный `MZ`-заголовок, который parity-эвристика принимала за UTF-16 BE — образец заменён на DOS-header с нулями в обеих паритетах. Детект не менялся. `test_tty_app` — 171/171.

**Гейты.** `./build.sh Debug` чисто; `ctest --test-dir build -LE perf` — 75/75; DebugAsan — 64/64, санитайзер молчит. Коммиты `4644b37`, `0a1d1b7`, запушены.

**EOL-инцидент повторился.** Serena перезаписала правленые LF-файлы (`brd_lex.c`, `brd_lex_a.c`, `test_tty_app.c`) в CRLF, а в CRLF-доке `lex_a_scheduler.md` дала `\r\r\n`; поймано `git diff --stat` (полные файлы в дифе) и вычищено `perl -pi -e 's/\r$//'` / `s/\r+\n/\r\n/`. Правило facts-common п.48 подтверждено: после каждой Serena-правки сверять numstat и `file`.

**Дальше.** Этап 3 из handoff — checkpoint-гигиена производных кэшей (`insert_range_prepare/commit`, junction-вставка, смена tab).
## 2026-12-12 — Этап 3: checkpoint-гигиена производных кэшей

**Ритм.** План (`docs/notes/plan_stage3_checkpoint_2026-12-12.md`) → аудит плана независимым проходом (`docs/notes/audit_plan_stage3_2026-12-12.md`) → реализация. Аудит подтвердил все три находки и поправил план: (1) пример с 1-байтной вставкой был неверен — 1 клетка на 1 байт сохраняет пару (byte, cell); рабочий контрпример — TAB-сдвиг; (2) `rebuild_map` сеется из checkpoint напрямую, минуя guard; (3) `d->tab_size` описывает построенную карту, а не записанные landmarks — проверок tab_size недостаточно, нужна немедленная очистка marks (дыра «8→4→8»); тест tab был бы вакуумным без `set_tab_size(8)`; (4) ZWJ после `a` не сливается, ожидание 20000 неверно.

**Правки** (`b411133`). (1) `insert_range_prepare` забывает checkpoint при `ck_byte >= col` — покрывает insert_block и undo/redo range-операций, sibling-конвенция split/delete. (2) `brd_deriv_boundary_at(lb, byte)` — граница кластера: не continuation, не Extend/ZWJ/RI; проверяется в `brd_deriv_known_cell`, в ck-seed `rebuild_map` и у обоих потребителей landmarks (`brd_deriv_seed` по byte, `mark_seed` по cell) с откатом к предыдущей метке. (3) `brd_deriv_forget_marks` + вызов в `brd_doc_set_tab_size`; `brd_deriv_seed`/`rebuild_map` дополнительно сверяют tab_size. Обновлены контракты `brd_deriv.h`/`brd_doc.h` и комментарий `brd_grid.c`.

**Находка при реализации.** Emoji-ZWJ тест вскрыл, что границу теряют и landmarks: `cell_of_col` до вставки записал mark `(2,4)`, `note_edit` сохранил его (`b <= edit_byte`), после вставки ZWJ+emoji seed шёл от mark'а и давал 2 вместо 0. Поэтому предикат вынесен в общий API и проверяется у всех потребителей, а не только у checkpoint.

**Тесты** (`tests/test_brd_grid.c`, +9). `CheckpointInsertBlockForgetsShiftedTail` (TAB-контрпример, undo/redo с повторной нотификацией), `...KeepsPrefix`, `...JoiningMarkInvalidates` (U+0301, VS16), `...EmojiZwjInvalidates`, `...RegionalIndicatorInvalidates`, `...RebuildSeedValidated` (ensure_map → cell_of_col), `...LineBounds` (ck на конце строки, ck в 0), `TabChangeDropsLandmarks` (8→4: 78000 вместо 143544; запись byte 35000 → cell 70000; content_version не менялся), `TabRevertDropsMarks` (8→4→8). Все падают на коде до правки ровно предсказанными значениями (30001, 25999, 143544, known_cell=true).

**Гейты.** Debug — 75/75 (`test_brd_grid` 56/56), DebugAsan — 64/64, санитайзер молчит. Коммиты `5b34ffc` (план+аудит), `b411133`; запушены.

**Дальше.** Этап 4 из handoff — платформенные P2 пачками по подсистемам (win32/tty/mac/генераторы/diag).
## 2026-12-12 — Этап 4: платформенные P2 (mac-пакеты)

**Ритм.** План (`docs/notes/plan_stage4_platform_2026-12-12.md`), аудит плана (`docs/notes/audit_plan_stage4_2026-12-12.md`), реализация по пакетам. Аудит подтвердил находки и поправил: symlink-цепочки/ELOOP; unwrap кольца декодера + освобождение owned в close; split state/self-stop для SIGTSTP + quit при отказе raw; точная suffix-схема клика минибуфера; apache name_end на `/`; markup `row_len`; make comment-cont; css переразбор байта после `PH_SLASH`; prop_bit — single-key тесты; JSON `seen` не глушить глобально + обязательный checkpoint-тест; recovery — retire вместо adoption (multi-instance); `Int.max` — это `NSNotFound`; tmparse byte-run через UTF-8-декод + noncharacters; три состояния begin_cache.

**Пакеты (коммиты).** `ccd167f` — tty_file_io: висячие симлинки разрешаются до цели (lstat/readlink, цепочки до 40, ELOOP/EACCES → false), 4 теста. `cf397ad` — growable очередь декодера (реверс кольца при росте, close чистит очередь и owned, cap 1M): 4096 ENTER, paste через забитый префикс, app-тест 1025 строк. `b577eed` — diag: apache без self-close + name_end на `/`; markup кламп entity-спана по row_len; make continuation-скан с code/comment; css `PH_SLASH` с переразбором не-`*` байта и restore-bound. `71e5ad4` — schema: prop_bit — глобальный ordinal по eff-членам; JSON `last_over` пропускает content/name-проверки, required — только имена длиннее лимита, флаг сериализуется битом 7 `last_len`; intra-row checkpoint-тест. `cab2557` — `seq_len` uint32 (257-байтные кластеры verbatim), клик минибуфера через suffix-сдвиг. `d240bc0` — SIGTSTP: флаг-хендлер, `tty_app_suspend/resume` (leave/enter, сброс partial input/paste, полный кадр), отказ raw → failed+quit. `3d48988` — PDF: ошибка ToUnicode валит документ; ordinal-hook роста `TtyBuf` + sweep с валидацией xref. `ee29a0e` — mac: clampedByteRange (`Int.max-1` не трэпает), firstRect через `viewRect` (y-flip), recovery «Not now» → `retire` в `.notnow`. `8b5ffba` — генераторы: валидация эскейпов (`\u` ровно 4, `\x{...}` закрыт и в диапазоне, суррогаты → skip, noncharacters ok, `\U` — identity, серия `\xHH` декодируется как UTF-8), CSS BOM исправлен; begin_cache: fail хранит глубину, ретрай только с меньшей; перегенерированы блобы css/html/latex/md/php.

**Проверки.** Каждый пакет: новые тесты падали до фикса (30001 vs 30000; 512 vs 4096; 143544 vs 78000; 25999 vs 25998; 133-трэп Swift; и т.д.). Для новых API (suspend/pdf-шов/recovery-retire) проверялось поведение после; PDF — реверсом одной строки, Int — трэпом 133. Fast-гейт 72/72 после пакетов; полный Debug 75/75 (включая slow и generated_lex_vm), DebugAsan 64/64. Генераторы: `--all --check` 31/31, `test_brd_lex_a` 69/69.

**Не сделано / долг.** Win32-пакет — Windows-машине. Живые приёмки (kill -TSTP+fg, recovery prompt, IME-окно) не запускались — требуют разрешения пользователя. CSS BOM без прямого lexer-теста: файл с BOM `brd_file` срезает, а oracle-golden трактует `\xEF` как U+00EF; покрыто парсер-пробой и golden-набором. Core-P2 аудита, не входящие в этап 4 handoff'а (`BrdEditInfo.series`, Backspace в TAB, Latin-1 в `brd_edit_text`, `es_replace_tab_edit`, пустой paste-as-plain, `col_of_cell` OOM→0, `wrap_sync`, TAB-rewrap, линейный поиск оценочной строки) — долг следующего этапа. `memo/facts-common.md` A15 обновлён.
## 2026-12-12 — Живая приёмка этапа 4 (pty)

**Стенд.** Изолированный pty-харнесс вне репо (`/tmp`, на stdlib): br4 под промежуточным session-leader'ом в отдельной process group — иначе orphaned-группа отбрасывает SIGTSTP, и остановки нет (первая попытка так и повела себя; это свойство харнесса, не приложения). Окружение — свой `XDG_CONFIG_HOME`.

**Сценарии (все зелёные).** *suspend/resume:* старт даёт `?1049h/?2004h`, ECHO off; SIGTSTP → `?1049l/?2004l`, процесс в состоянии `T`, ECHO on; SIGCONT → `?1049h/?2004h`, состояние `S`, ECHO off; Ctrl+Q → exit 0. *Плотный ввод:* 1024 `\r` одним write + `X` + Ctrl+S — файл ровно `\r\n`×1024 + `X` (growable-очередь декодера не потеряла ни одного события). *Висячий symlink:* открыт через `link.txt -> real.txt`, target удалён, Ctrl+S → overwrite-confirm `y` — ссылка осталась симлинком, target пересоздан с `Xold`. *Print to PDF:* F9 → 7×Down → Enter → Enter (дефолтный путь) — PDF 1.4, `%%EOF`, все xref-смещения указывают на `<n> 0 obj`. `bred4_mac_smoke` — `smoke ok`.

**Не покрыто живьём.** GUI-приёмки (окно кандидатов IME, NSAlert recovery «Not now») требуют рабочего стола/ручного взаимодействия; покрыты юнит-тестами (`viewRect`, `RecoveryStore.retire`), wiring `AppController` — только ревью.
## 2026-12-13 — Приём handoff по новому правилу и синхронизация скилла на mac

**Приёмка pull.** `git pull` принёс `29ed700`: снимки `handoff/handoff-2026-12-12-205935.md` и `handoff/handoff-2026-12-12-234106.md` (по новому правилу `handoff/` не игнорируется и передаётся через git), канонический `tools/skills/handoff/SKILL.md` и правило в `AGENTS.md` о синхронизации скилла в user-level каталог.

**Синхронизация.** На mac `~/.zcode/skills` отсутствовал: создан `~/.zcode/skills/handoff/`, `SKILL.md` скопирован из `tools/skills/handoff/SKILL.md`, `cmp` — identical. Причина: user-level `~/.zcode/skills` в порядке обнаружения выше workspace-каталогов, проектный скилл с тем же именем был бы затенён. После каждого pull с правками скилла — повторять `cp`.

**Следующий шаг по handoff.** Этап 4 win32 закрыт (VM-приёмка 27/27, job-путь печати с PDF-принтером); дальше core-P2 из `docs/notes/handoff_audit_fixes_2026-12-12.md`, затем этап 5.
## 2026-12-13 — Core-P2 из аудита 2026-12-11 (этап закрыт)

**Ритм.** План `docs/notes/plan_core_p2_2026-12-13.md`, независимый аудит плана `docs/notes/audit_plan_core_p2_2026-12-13.md` (approve-with-changes: ложное место CP6, вакуумные тесты CP6/CP8, пропущенный UAF `line_deltas`, неопределённая политика OOM pin) — поправки внесены до реализации. Коммиты: `153f2e3` план+аудит, `335efdb` CP1, `3fea9ad` CP2–CP4, `f710faa` CP5–CP6, `d148d7b` CP7–CP9, `dd38478` ARCHITECTURE.

**CP1 — series lifetime.** `BrdEiArena`/`brd_ei_pin` (`brd_view.{h,c}`) копирует pool-backed `series`/`block_runs`/`line_deltas`; арены в `es_paste_column`, `es_block_axis_delete/enter`, `es_block_paste_rows` (dup), per-step pin в `EsNoteChain` undo/redo. Найден и закрыт UAF `line_deltas` в `es_block_indent_zone`: `free(deltas)` перенесён после notify; тест `BlockIndentSiblingReadsLineDeltas` под ASan падал `heap-use-after-free` в `brd_view.c:426` до фикса и чист после. Mac `noteEdit` — код не менялся, инвариант проверен (только heap-структуры, документ не мутируется).

**CP2–CP4.** Backspace внутри TAB/широкого глифа удаляет кластер (проверка до раннего `row == 0 && col == 0`), Ctrl+Backspace туда же; тесты на строку 0, левый край, широкий глиф. `brd_edit_text` использует общий строгий `brd_sesc_utf8_next` (вынесен из `external_next`): `E4 'a'` → FFFD+'a', `C0 80` и truncated `E2 82` → два FFFD, суррогат → один FFFD; NUL/Latin-1 больше не появляются. `es_replace_tab_edit` → bool: при отказе вставки после delete сообщает delete и возвращает false; тест детерминирован через `brd_doc_debug_set_budget(..., pool_floor=UINT64_MAX)`.

**CP5–CP6.** Пустой plain-клип по оси — no-op, по прямоугольнику — очистка без dup/padding (`force_full = plain && n > 0`); непустой plain-dup сохранён. `es_paste_column` проверяет `col_of_cell == UINT32_MAX` (раньше вставлял в 0); шов `brd_grid_debug_fail_col_of_cell_once`, тест с включённым швом падал до фикса.

**CP7–CP9.** `brd_edit_wrap_sync` считывает `CARET_VISIBLE` до tab/shape-reset (guard `wrap_doc_id` + line_count); тест с кареткой cell 25 и прямым edit'ом content_version падал до фикса. `wrap_match_old` больше не делает memchr суффикса на каждую точку: ленивый `TabProbe`-курсор, O(n) на walk; `tab_probe_bytes` в stats, split-тест 20k+TAB падал до фикса. `scan_row` — нижняя граница оценок: invalidate/insert/remove двигают её, wrap-around убран; `scan_probes` в stats; idle-тест 100 шагов давал 61 200 probes до фикса, после — 0.

**CSV.** Аудит 2026-12-11 пометил CSV-состояние лексера как P2, но многострочные quoted-поля — осознанное ограничение (`handoff_lex_csv_brackets_2026-11-12.md`), не дефект; зафиксировано в `docs/ARCHITECTURE.md` §CSV.

**Гейты.** Debug: `ctest --test-dir build -LE perf` 75/75, `-L fast` 72/72. DebugAsan: `ctest --test-dir build/DebugAsan -LE perf` 64/64, санитайзер молчит; отдельно ASan-репро UAF (см. CP1). Новые тесты — в `test_brd_view`, `test_edit_state`, `test_brd_wrap`.

**Дальше.** Windows-машина: `test.bat fast`, на конце этапа — `gate.bat` (core-правки затрагивают обе линии); затем этап 5 (policy-харденинг) по handoff.
## 2026-12-13 — Этап 5: policy-харденинг (mac-часть)

**Ритм.** План `docs/notes/plan_stage5_policy_2026-12-13.md`, независимый аудит `docs/notes/audit_plan_stage5_policy_2026-12-13.md` (approve-with-changes: резолв quoted-include через `core/`-префикс, containment через REAL_PATH, `test_now_ms` только `static inline` без `windows.h`, четыре 100 мс-проверки нельзя ослаблять до `TIMING_ASSERT`, отдельный canonical-список). Коммиты: `b7a3f53` план+аудит, `66a8fa2` реализация.

**S5A/S5B.** `core_pure` — deny-by-default: allowlist 14 системных заголовков, `<pthread.h>` разрешён только в `lex/brd_lex_vm_blob.c`, quoted-include резолвится (каталог файла → `core/`-префикс → уникальный basename) и проверяется `REAL_PATH`-containment в `src/core`; `../`, абсолютные и диск-пути отвергаются. `core_layers`: неразрешённый include теперь `FATAL_ERROR`, а не `continue()`.

**S5C.** `tests/test_timing.h` получил `static inline double test_now_ms()` (QPC-декларации из `utest.h`, POSIX `clock_gettime`); 50 прямых QPC в пяти win32-тестах переведены на него. Четыре жёстких 100 мс-проверки (`test_mru`, `test_recovery`) не переведены в `TIMING_ASSERT` — у этих тестов нет strict-входа; бюджет поднят до 2000 мс, чтобы сигнал «сеть/claim не трогали» остался жёстким. `test_hermetic`: запрещены QPC/Sleep/Win32-clipboard (включая `EmptyClipboard`), обход рекурсивный, исключения по путям (`utest.h`, `ubench.h`, `test_timing.h`, `bench_*`/`probe_*`, `test_edit_replay_data.c`).

**S5D.** Все три fs-policy переведены на owner-пути (перенос владельца в подкаталог больше не расширяет исключение); win-токены расширены (Copy/Move/_wfopen/_wstat/GetTempPath и др.), `win_path_canonical` — отдельный список из четырёх файлов; mac добавлены `Darwin.open(`, `Darwin.unlink(`, `realpath(`; tty — `readlink(`, `access(`, `fstatat(`, `realpath(`; пустые glob'ы стали fatal. `print_gdi_policy` — `GLOB_RECURSE`.

**S5E.** `gate.bat` пишет JUnit и проверяет отсутствие skipped уже в Debug; `test.bat full` — во всех конфигурациях; сообщение `check_ctest_skips.cmake` — «ctest gate». Мягкая петля `test.bat fast` не менялась.

**Selftest.** `policy_selftest` (21 ctest-кейс в одном): позитивные/негативные fake-деревья для core_pure (windows.h, чужой pthread, `../`, `core/`-префикс), core_layers, hermetic (QPC/Sleep/EmptyClipboard, bench-исключение), fs win (subdir, moved owner, canonical), fs mac (owner/moved), fs tty, плюс JUnit-парсер (0/1/нет атрибута).

**Документация.** `docs/ARCHITECTURE.md` — policy 11, счётчики (mac 78/76, Asan 65/66, win 74), JUnit в обоих гейтах, новая редакция герметичности.

**Гейты.** Debug: `ctest -LE perf` 76/76, fast 73/73; DebugAsan: 65/65; policy 11/11. Санитайзер молчит.

**Не проверено (Windows).** Компиляция пяти QPC-файлов под `/W4 /WX` (главный риск — `test_brd_doc` с `test_timing.h` без `windows.h`), `test.bat win32/fast/full`, `gate.bat`, `policy_selftest` на Windows (RELATIVE_PATH/CRLF). Debug-гейт на машине без D2D/ADS теперь красный по дизайну.
