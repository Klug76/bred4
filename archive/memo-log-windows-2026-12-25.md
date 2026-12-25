## 2026-12-23 — TTY elevated save: ручная приёмка T1–T5C и фикс протухшего notice

**Стенд.** WSL Ubuntu-24.04, `~/bred4-wsl-make` (Debug), `sudo 1.9.15p5` (`use_pty` on, пароль требуется), фикстура `/etc/bred4-elev-test/target0644.txt` (`root:root 0644`) и root-хелпер `/etc/bred4-elev-test/ext-change.sh` для внешнего изменения файла без пароля (`wsl.exe -u root -- /etc/bred4-elev-test/ext-change.sh`). Приёмка идёт заданиями в чате: T1 happy path, T2 отказ в TUI, T3 отказ в child, T4 сбои sudo, T5A/B/C конфликт с диском.

**T1–T4.** Happy path с реальным паролем: `Save with administrator rights? [y/N]` → sudo → child `Full path/Size/Action/Continue? [y/N]` → запись; файл 12 байт, `root:root 0644`, mtime новый, temp и каталог сокета убраны, `flo exit: 0`. Отмены TUI (`Enter`/`Esc`/`n`) и child (`Enter`/`n`/`Ctrl+C`) дают `Save cancelled`, `M` остаётся, sudo не пишет. Неверный пароль ×3, `Ctrl+C` на приглашении пароля и `Ctrl+Z` + `fg` — parent переживает, TUI восстанавливается, документ dirty, файл не тронут.

**T5A.** Внешнее изменение до `Ctrl+S` → `File changed on disk: y=Save Over, n=Reload, Esc=Cancel` → `y` → elevated-вопрос → `y` → child-промпт без `CHANGED` (baseline свежий после подтверждения), запись успешна, `M` снят; на диске `Palpha\nbeta\n`.

**T5B/C и дефект.** Изменение файла во время приглашения пароля sudo даёт `CHANGED` (child сравнивает baseline до промпта), файл на диске не тронут. При этом сообщение `The file changed on disk and was not saved. Press Ctrl+S again to resolve.` практически не видно: `session_message` считает `msg_hold_us` от `a->now_us`, который обновляется в начале `tty_app_iterate` и замирает на всё время sudo, поэтому на следующей итерации часы прыгают вперёд и notice гаснет в первом кадре. Фикс — обновление `now_us` в `tty_app_resume` после `enter_screen` (общая точка для elevated-флоу и job control); регрессионный тест `TtyApp.ElevateNoticeSurvivesLongSudo` двигает виртуальные часы на 60 с внутри fake-sudo — без фикса падает. WSL `ctest -LE perf` — 66/66; коммит `8948055b`.

**Win32 — аналога нет.** Тост-нотисы живут на интервальном `SetTimer` от момента показа (`win_toast.c`), при деактивации приложения (`WM_ACTIVATEAPP`) отсчёт останавливается и после возврата стартует заново, поэтому результат elevated-save получает полные 7 с активного времени; абсолютных дедлайнов у UI-сообщений в win32-слое нет (только таймауты внутренних блокирующих операций).

**Осталось.** Повтор T5C на новом бинарнике (5D), затем T6 (Save As `0600 root:root` → `Saved (elevated; verified by child)`), T7 (preflight-отказы), T8 (kill parent/child на commit), T9 (`use_pty` off), T10 (уборка/`$HOME`/терминал); после — обновить план/факты. Этот лог начат после переноса старого (>40 КБ) в `archive/memo-log-windows-2026-12-23.md`.
## 2026-12-23 — TTY elevated save: приёмка T5D–T10, `use_pty` off

**T5D.** Повтор `CHANGED` на бинарнике с фиксом часов: сообщение `The file changed on disk and was not saved. Press Ctrl+S again to resolve.` держится ~7 с (живая проверка `tty_app_resume`-фикса).

**T6.** Save As в существующий `0600 root:root` из нового документа: `Overwrite…` → окно опций (`Down`×3 на `[ Save ]`) → `Save with administrator rights? [y/N]` → child `Size: 6 bytes` → `Saved (elevated; verified by child)`; на диске `secret` (6 байт), `root:root 0600`, temp/сокета нет.

**T7A/B.** Preflight-отказы без вопроса и без sudo: `0444` → `file is read-only`; setuid → `special mode bits or security attributes`; hardlink → `multiple hard links`; immutable (`chattr +i`) → `file is immutable`; root-файл в `/tmp` → `untrusted directory`; фикстуры не тронуты. Symlink: при открытии `Requested path` не печатается — сессия канонизирует путь при загрузке (`session_abs_path`), поведение корректное; в Save As по симлинку child показал `Full path` (target) + `Requested path` (симлинк), после успеха путь сессии канонизирован.

**T8.** kill parent (`kill -9`) на child-промпте: child отменил запись по `POLLHUP` и убрал сокет-каталог, файл не тронут, процессов не осталось; шелл получил недописанную строку и нарисовал prompt у правого края — артефакт SIGKILL, лечится `reset`, данных не касается. kill child: child под root, нужен `wsl -u root -- kill -9 <pid>`; parent показал `Cannot save file: elevated save result unknown; file may have changed on disk`, dirty, записи нет.

**T9/T10.** `Defaults !use_pty` через drop-in (валидирован `visudo -c`, после прогона удалён): happy path без изменений, `Tsym` (4 байта). sudo-rs в WSL отсутствует (пункт отдельной машины). Итоговые проверки: файлов root в `/home/admin` нет, temp/сокет-каталогов нет, терминал после штатных выходов чистый; фикстуры и `/etc/bred4-elev-test` после приёмки удалены.

**Итог.** План `docs/notes/plan_tty_elevate_2026-12-22.md` (раздел 13) обновлён результатами приёмки; `memo/facts-common.md` — уточнениями про `Requested path`, `now_us` и SIGKILL. Backlog: красный текст/фон для error-сообщений статус-строки (запрос 23.12).
## 2026-12-23 — TTY статус-строка: error-бейдж и единый API сообщений

**Грилинг и ревью.** Q1–Q7: форма (бейдж, не полная красная строка и не красный текст), `bool msg_error`, ` ERROR ` 7 клеток с деградацией `! ` / без бейджа, единый API, сохранение hold-семантики, без бейджа в confirm, юнит + WSL + ручной смоук. Внешнее ревью `docs/notes/audit/audit23.12.26/br4-status-error-coloring-review.md` (чёрный на `#F44747` 6.3:1, bool сейчас, badge вместо полной строки, без `Error: `-префикса); паритет Win32 проверен — тосты текстовые, enum не требуется. План ред. 2 и аудит `docs/notes/audit_plan_tty_status_badge_2026-12-23.md` (P1: bg post-pass и 5 точек сброса; P2: cap под бейдж, пропущенный `reloaded`, узкие тесты до init; P3: SGR-значения, guard/paint, init-сообщения).

**Реализация.** В `tty_app` — `msg_error` + `tty_app_msg`/`_err`/`_hold`/`notice`/`notice_err`/`notice_v`/`msg_clear`, общая точка `msg_commit`; все 30 прямых `snprintf(a->msg…)` переведены (prompt 15, keys 11, app 3, session 1); `session_message`/`session_set_error` остаются static, добавлен `session_message_err`, error-классификация по таблице плана (CHANGED/UNKNOWN/CONFLICT/sudo/preflight/serialize/decode — error; OOM/лимиты/find/print/selection/persist — нейтральные); `render_status` рисует ` ERROR `/`! ` и ставит bg post-pass; `tty_app_badge_cells` и уменьшение cap в `session_set_error` под бейдж; confirm-ветка не тронута.

**Тесты/проверка.** `test_tty_app`: `StatusErrorBadgePaintsCells`, `StatusErrorFromOpenFailure` (реальный open-failure → бейдж), `StatusErrorBadgeNarrowsWithWidth` (20 и 7 колонок), `StatusErrorBadgeHiddenInConfirm`; `test_tty_paint`: `ErrorBadgeSgr` (truecolor `0;38;2;0;0;0;48;2;244;71;71`, 256 `0;38;5;16;48;5;203`). WSL `ctest -LE perf` — **66/66**. Ручной смоук остаётся за автором: `br4 /etc` (бейдж), Ctrl+F с отсутствующим словом (нейтральное без бейджа), сужение до <24 колонок (`! `).

**Доки.** `docs/ARCHITECTURE.md` — раздел статус-строки (API, бейдж, классификация); план — ред. 3 (отклонение: `tty_app_msg_hold` для Esc-подсказки и `msg_commit`); `memo/facts-common.md` — факт про API и бейдж.

## 2026-12-23 — Синхронизация: mac-фикс «accepted limitation» (f814af0c)

**Что пришло.** Один коммит `f814af0c` — только документация: вертикальный клип scaled-юнита (`U+1F747`, срез 0.21 px) на mac зафиксирован как **accepted limitation** (замер `inkY [-8.39, 5.80] * 0.859` против полосы `[-7, 25]`), правки в `docs/PLAN.md`, `docs/notes/plan_glyph_unit_fit_mac_2026-12-23.md`, `memo/facts-macos.md`, `memo/log-macos.md`.

**Действий на Windows не нужно.** Кода в диффе нет; монохромный Win-путь (`win_edit_renderer_d2d.c` — сегментация по font-слотам, без per-cluster ink-fit) по решению автора не трогали. Порт ink-fit на D2D — отдельная задача, не сейчас.
## 2026-12-23 — Windows autosave: периодический recovery, liveness, UX

**План, аудит, внешнее мнение.** `docs/notes/plan_win_recovery_autosave_2026-12-23.md` (ред. 1 → 3), аудит — `audit_plan_win_recovery_autosave_2026-12-23.md`. Блокеры: размер снапшота = `32 + 8·lines + body` (8, не 4 байта/строку; для 16 MiB однобайтовых строк — ~134 MiB), поэтому лимит считается как верхняя оценка `32 + 8·lines + text_bytes` (EOL входит в `text_bytes`, но не в тело), а при гигантском индексе `brd_doc_text_bytes` не вызывается; вторая блокировка — машина состояний mutex (acquire в конце `load_ex`, self-lock по имени, acquire-new-before-release-old, без release на ENOENT, `CloseHandle` на конфликте). Should-fix: `recovery_forget` сбрасывает sched/kill timer **до** раннего return (иначе Don't Save + WM_ACTIVATEAPP воскрешал отброшенный текст), `next_ms = max(now, min(due,deadline))` (иначе underflow → 49.7 дня), session end пишет forced (lock не блокирует выключение), чистые решения в модуле (precedent `win_drop_policy`), UI-кейсы. Внешнее мнение по UX: silent restore оставлен, добавлены persistent-маркер и время снимка, статус-строка про paused/failed, фоновый cap снижен 64→16 МиБ; sidecar `.lock` отклонён в пользу `Global\` mutex, Save As в конфликте — backlog.

**Реализация.** Новый чистый `win_recovery_sched.{h,c}`: `WinRecoverySched` (`active/paused/due/deadline`), `note_edit` (debounce 3 с, первый edit серии — hard 15 с), `tick`/`flush` → `NONE|DROP|PAUSE|WRITE`, `failed` (due+3 с, без busy-loop), `size_ok` снимает `paused`, `snapshot_bound`; константы 3000/15000/16 МиБ. `win_main_recovery.c`: `RECOVERY_TIMER 3` one-shot (`KillTimer` → tick → rearm), `recovery_note_edit` из `BRED4WM_DOC_CHANGED`, `recovery_flush_background` из `WM_ACTIVATEAPP(wp=0)`, `recovery_write_if_dirty` — forced без лимита, `recovery_drop_current` (delete без unblock) vs `recovery_forget` (unblock + drop + статус), `recovery_shutdown` (флаг + kill timer + release lock) в `app_shutdown` до `DestroyWindow`. Снимок: общий `recovery_write_current` (info + capture persist + placement). UI: `meta.recovered/recovered_time_ft` → `*path (recovered)` в заголовке до Save, тост `Restored unsaved changes from HH:MM`; `meta.rec_paused/rec_failed` → часть 5 статус-бара (`recovery off: large file` / `recovery failed`, ниже `changed on disk`). Liveness: named mutex `Global\Bred4Recovery-<fnv64 полного пути>`, один owning-контейнер на процесс, `OpenMutexW` в `claim_next`/`cleanup` (ACCESS_DENIED = жив), `win_recovery_lock_release` для тестов/выхода, `win_recovery_write_forced`; `time_ft` в `RecoveryInfo` из заголовка.

**Тесты/гейт.** `test_recovery_win32` 37/37: политика (границы 2999/3000, hard deadline при наборе, underflow, pause/shrink, DROP/PAUSE/WRITE, bound), liveness (write lock → claim skip → release; self-load; rewrite; смена имени; non-vacuous delete; cleanup skip; **cross-process child** через `--hold` + named event — реальные OpenMutex/DACL), `snap_len <= bound`. `test_session_win32` 41/41 (`InstallRecoveryRoundTrip` + `SaveClearsRecoveredFlag`). `test.bat fast` 80/80; `gate.bat` Debug **83/83** + perf **6/6**; `test_hermetic` зелёный, `Sleep`/часы в тестах не появились.

**GUI-приёмка.** Новый S10 в `tools/accept_vm` (standalone, `-Scenarios S10`): финальный `DebugStatic` в Hyper-V — **PASS 24/24**, два прогона (до/после последней правки); `flo exit: 0` ×5, `LEAK` 0. Сценарии: periodic-контейнер после 3 с; `Stop-Process -Force` → startup restore с `(recovered)` и временем снимка, Save очищает маркер, текст `xbase line` на диске; undo-to-clean → `recovery: dropped`, kill → без restore; Don't Save без контейнера → без воскрешения; второй экземпляр без аргументов стартует `NoName` без маркера, в логе `skipped live container`, mtime контейнера A растёт (16:05:10 → 16:05:16). Отчёт — `docs/notes/acceptance_win_recovery_s10_2026-12-23.md`; артефакты `C:\HyperV\WinRT\projects\bred4win32\results\...\20261223-200428`.

**Ограничения.** Baseline disk-conflict — size+mtime без hash (P3); контейнер plaintext под ACL профиля (как mac/tty); `Global\` squat имени чужим пользователем останавливает periodic (session end пишет forced); live-skip в Open отдаёт дисковую копию с INFO-логом; `skipped live container` на старт второго экземпляра логируется дважды (restore-loop + fan-out). Backlog: Save As в диалоге конфликта, hash baseline, NoName-различение, дедуп нескольких recovery на путь.

## 2026-12-23 — Win32: гуттер ужат до одной резервной цифры (паритет с mac)

**Аудит плана.** Подтверждено: `GUTTER_MIN_DIGITS` больше нигде не используется, тесты ширину числом не пинуют (только через `gutter_width()`), `wrap_sync_layout` вызывается на settle каретки, смене DPI/шрифта и установке документа, поэтому смена ширины на пороге декады пересобирает раскладку. Уточнение к плану: паддинг не симметричен — справа одна клетка, слева «паддинг + резерв» (номер выровнен вправо), это зафиксировано в комментарии. Найден хрупкий тест: `render.malayalam_letter_two_cells` кликал ровно в середину кластера (`origin + 3.5 * cw`, порог `x >= left + width/2`); после изменения ширины гуттера float-округление `origin + 3.5cw − origin` ушло ниже порога и тест упал. Клик сдвинут в правую половину (3.75cw) — это устранение теста на границе, не правка поведения.

**Код.** `win_edit_renderer_d2d.c`: `GUTTER_MIN_DIGITS 5` → `GUTTER_RESERVE_DIGITS 1`; `gutter_w` считает честные разряды `line_count` + резерв, ширина `(digits + 2) * cell_w`. Для файла в 1 строку полоса теперь 4 клетки (≈35 px при 12 pt/96 DPI вместо 61 px), для 1000 строк — 7 клеток (было 9). Геометрия номера (`gw − (len+1)*cell_w`) и бейджа диагностики (`gw − cell_w`) не менялась и осталась валидной при `digits ≥ 2`. Скрытый гуттер по-прежнему 1 px инсета. DPI учтён через `cell_w` (`font_px = font_pt * dpi / 72`), фиксированных px в формуле нет.

**Тесты.** Новый `render.gutter_width_rule`: количества строк 1/9/10/99/100/999/1000/9999 → `gutter_width == (digits+3)*cell_w`, скачок ровно на клетку только на порогах 10/100/1000, `pad_left == gw + 4`, скрытый режим (0 и 1 px), DPI 192 через `extra_renderer`: `cw192 ≈ 2*cw96`, ширина `7*cw192`. Гейт Debug: полный ctest 100% (fast 80, core 42, win32 31, slow 3, policy 10, без скипов), perf 6/6.

**Осталось.** mac-часть — через handoff: формула `(digits + 2) * digitW + 1 px` (digits = разряды + 1), `EditGeometry.gutterPad` (6 px) заменить на `digitW`, поправить `RowPainter` (`rightEdge`, `drawDiagBadge`) и ожидания в `test_edit_mac` (715–733) и `test_render_mac` (290, 1228, 1345, 1451), добавить проверку инвариантности 1×/2×. TTY не трогаем (`digits + 1`, минимум 3).

## 2026-12-23 — Word: три класса слово-ранов

**Симптом и причина.** Ctrl+Del из col 0 на `"\t\t\t\t\t$r=2"` удалял 5 табов и `$`: `brd_word` держал два класса (WORD и «всё остальное»), и `es_delete_word` удалял один не-слово-ран, куда попадали и табы, и пунктуация. Та же слитность давала `"// comment"` → `"// "` и `"foo;  "` + Ctrl+Backspace → `";  "`.

**Правка.** `brd_word` переведён на три класса: WORD (Alphabetic | Nd | `_` + extends), WS (ровно `0x20`/`0x09`), OTHER (пунктуация, эмодзи, byte-escapes, Unicode-пробелы); `cluster_class` отдаёт класс, `brd_word_next/prev/expand` и `run_start_before` сравнивают класс. `es_delete_word`/`es_word_move`/`es_caret_cluster_strict` не менялись: delete по-прежнему удаляет один ран, пробелы и пунктуация больше не склеиваются. Контракт и границы с VS Code — `docs/notes/plan_word_classes_2026-12-23.md`; аудит `docs/notes/audit_plan_word_classes_2026-12-23.md` (approve-with-changes, P1 нет, P2 внесены до кода). Доки — `docs/keys.md` (Ctrl+Del/Backspace, Ctrl+←/→), `docs/keys_mac.md` (⌥Delete/⌥Fn+Delete, ⌥←/→); durable-факт — `memo/facts-common.md` («Слово-раны `brd_word`»).

**Тесты.** `BrdWord.EmojiRunsAsNonWord` обновлён (пробел — отдельный ран), добавлены `WhitespaceRunsSplit`, `SpaceWithCombiningMarkIsWhitespace`; в `test_edit_state` — `DeleteWordFwdSkipsIndentPunctuation`, `DeleteWordFwdPunctuationRun`, `DeleteWordBackWhitespaceRun`, `WordRightStopsAtWhitespaceBoundary`; в `test_edit_matrix_win32` — `cdel-indent-punct`, `cdel-space-punct`, `cdel-punct-run`, `cdel-mixed-ws`, `cdel-indent-word`, `cbs-punct-space` (`k_word_delete` 10→16 кейсов, всё с undo). Остальные word/move/selection/prefill/whole-word тесты зелёные без правок.

**Win32-гейт.** Debug `gate.bat`: 83/83 + perf 6/6, skipped нет; fast 80/80. DebugStatic собран для VM.

**VM-приёмка (Hyper-V, S11).** В `tools/accept_vm` добавлен S11: свой файл `s11\worddel.txt` (`\t\t\t\t\t$r=2`), свой экземпляр, `SetForegroundWindow` + проверка фокуса edit-панели, реальные клавиши `keybd_event` (Home, Ctrl+Del, Ctrl+S; затем `foo;  `, End, Ctrl+Backspace, Ctrl+S), проверка байт на диске. Прогон `-Mode smoke -Scenarios S11,S5 -Config DebugStatic` на `bred4win32-20261219-153927-01` — PASS 13 шагов: forward `$r=2\r\n`, backward `foo;\r\n`, оба close exit 0, `flo exit: 0`, LEAK нет; скриншоты `s11-word-forward.png`/`s11-back-backward.png`, артефакты `C:\HyperV\WinRT\projects\bred4win32\results\bred4win32-20261219-153927-01\20261223-233420`.

**WSL (TTY).** Ubuntu-24.04, out-of-tree `$HOME/bred4-build`, `--clean-first` + точечные цели (14, включая `test_tty_file_io` — известный `-Werror=format-truncation` больше не блокирует): ctest `test_brd_word|test_edit_state|test_tty_|test_print_tty` — 15/15 (13 tty + core), 2.7 с. Полный `-LE perf` в WSL не гонялся.

**macOS.** Не собирался и не проверялся; handoff — следующим шагом. Ожидаемые GUI-эффекты: `⌥Delete`/`⌥Fn+Delete`, `⌥←/→`, double-click получают границу WS↔OTHER; Swift-код не менялся.

## 2026-12-24 — Проверка готовности 0.3.3: mac Release и свежий br4 в WSL

**Pull.** `9bd92e90` — mac Release-прогон: `./build.sh Release` чисто, `ctest --test-dir build/Release -LE perf --output-on-failure` — **79/79 passed** (79.05 с), strict perf 2/2 (2.25 + 0.01 с). Единственный локально не закрытый пункт матрицы снят.

**WSL Ubuntu 24.04.** Дерево `~/bred4-release-033` (Release, Makefiles) актуально; `cmake --build` — no-op, `cmake --install ... --prefix $HOME/.local` → `/home/admin/.local/bin/br4` (6 750 688 Б, sha256 `271853c9e9a3e2e232770cf0794e879d31348c5b8416aa8b6d710e9aefe7339d`, совпал с `~/bred4-release-033/br4`). pty-smoke установленного бинаря: правка `x` → Ctrl+S → Ctrl+Q — exit 0, файл `xhello\n`, в выводе нет `flo exit`/`LEAK`, созданы `find.ini`, `mru.ini`, `paths.ini`, `state.lock`.

**Error-бейдж `br4`.** Смоук: save в каталоге снятой записи (EACCES) → 90 колонок: ` ERROR ` на фоне truecolor-бейджа; 20 колонок: `!` с тем же фоном; Ctrl+F по отсутствующему слову (`not found: …`) — нейтрально, без `ERROR`/фона. `br4 /etc` до TUI пишет `br4: Cannot open file (the path is a directory)` и exit 1 (как и раньше), поэтому бейдж проверен через save-error.

## 2026-12-24 — Релиз 0.3.3: авто-recovery, TTY elevated save, word classes

**Что вошло**: периодический Windows recovery (debounce 3/15 с, 16 МиБ, `(recovered)` + время снимка, статус paused/failed, live-container mutex); Linux `br4` elevated save через sudo/UDS (TUI-вопрос, child-подтверждение, проверенная запись с сохранением owner/mode, статус `Saved (elevated; verified by child)`); три класса слово-ранов (`WORD`/`WS`/`OTHER`) для навигации/deletion во всех фронтендах; macOS Settings parity (reload-режим, per-type tab size/indent/vspace, Crosshair/Highlight Brackets); macOS fit широких/эмодзи/combining/multi-glyph кластеров в слоты; gutter по разрядам line_count + 1 запасная цифра на Windows/macOS; `br4` error-бейдж ` ERROR `/`! ` в статус-строке.

**Release notes**: новый текст из 7 пунктов в стиле «Auto-Recovery… / Saving Protected Files…» (включая пояснение `(for example, file save errors)`).

**Проверки**: `gate.bat release` — Debug **83/83** + perf **6/6**, ReleaseStatic **83/83** + perf **6/6**, skip'ов нет; WSL Ubuntu 24.04 свежее Release-дерево `~/bred4-release-033` — `ctest -LE perf` **66/66** (162.2 с); локальный mac Release — **79/79** + perf **2/2** (лог macos); `VersionInfo` `build/ReleaseStatic/bred4.exe` — **0.3.3/0.3.3**, `Bred4 text editor`; ручной pty-smoke `br4` в WSL — запись/тихий выход ok, error-бейдж 90/20 колонок и нейтральный `not found` проверены.

**CI и публикация**: tag `v0.3.3` → `3d75f042`. Release run **51432611898** — **success**; release https://github.com/Klug76/bred4/releases/tag/v0.3.3 — `Bred4 0.3.3`, prerelease, assets `bred4-0.3.3-windows-x64.exe` (6 766 080 Б, sha256 `4d4a4faa…`) и `bred4-0.3.3-linux-x86_64.tar.gz` (5 381 149 Б, sha256 `f4b764c7…`). Скачанный exe — VersionInfo 0.3.3/0.3.3, `Bred4 text editor`; архив содержит исполняемый `br4` (6 658 352 Б, `-rwxr-xr-x`), максимальный символ `GLIBC_2.34` (пол ≤ 2.35).

**Осталось**: macOS `macos-release` run **51432611606** — **failure**: оба attempt (1 и 2) job `bundle` отменены GitHub ровно через ~15 мин в очереди без шагов (`steps: []`), артефакт `bred4-0.3.3-macos` не создан; код не запускался, локальный mac Release зелёный. Повторить rerun позже при освобождении macos-latest arm64 runner (либо отдельно решить вопрос label). Открытых блокеров по Windows/Linux нет.

## 2026-12-24 — Проба тёмной темы legacy Open/Save (stc32)

**Стенд.** Отдельный `temp/dark_probe2` (не коммитится) на базе каркаса `dark_probe1`: darkmodelib 0.77.0 с боевыми дефайнами, шаблоны `IDD_OPEN_PREVIEW`/`IDD_SAVE_META` со `stc32`, комбо/чекбоксы/static/`Bred4EditCtrl`-заглушка, фикстура 12 файлов + `sub`. Прогон в VM `bred4win32-20261219-153927-01` (Win11 24H2, 26100.4349, 1024×768, 96 DPI) через scheduled task `LogonType Interactive`; системная тема проверена в светлой и тёмной (registry + перезагрузка) состояниях. Автоматика: worker ждёт `#32770`, снимает `PrintWindow` + экран, логирует дерево окон, ресайз +60×40, toggle чекбокса, dropdown, переход в `sub` (`CDN_FOLDERCHANGE`), `IDCANCEL`. Артефакты — `temp/dark_probe2/vm_out/`, контакт-лист — `docs/images/dark_legacy_dialog_probe_2026-12-24.png`, отчёт — `docs/notes/dark_legacy_dialog_probe_2026-12-24.md`.

**Варианты и результат (app Dark).** V0 baseline (как в bred4, только `ETDT_ENABLE`) — диалог полностью светлый, включая title bar, даже при тёмной системе. V1 (`AllowDarkModeForWindow` + `SetWindowTheme` по детям без цветов) — combo/скроллбары тёмные с нечитаемым текстом, shell светлый. V2 (код заметки: `SetPreferredAppMode(ForceDark)` + restore, DWM title 20, `ParentSub`, `ThemeChild`, `StyleTemplateControls`, `WM_CTLCOLOR*`) — тёмные title/стрип/preview/правая колонка, но places bar, список, заголовки, filename edit и кнопки Open/Cancel светлые; `SetPreferredAppMode(2)` вернул `prev=2` (dmlib уже ForceDark) — вызов избыточен. V3 (dmlib `setDarkTitleBarEx` + `setDarkWndNotifySafeEx` на parent/template + `ThemeChild`) — дополнительно тёмные places bar, кнопки, file type combo, заголовки (на тёмной системе), но `SysListView32` и filename edit белые. `LVM_SETBKCOLOR/TEXTCOLOR/TEXTBKCOLOR` (`--listdark`) темнит колонки кроме Name (Name остаётся белой) — лоскут. `SetWindowTheme(dlg, DarkMode_Explorer)`/`AllowDarkModeForWindow(dlg)` (`--topdlg`) эффекта не дают; `ETDT_ENABLE` даёт больше тёмного, чем off. V4 (без `OFN_EXPLORER`/шаблона) на Win11 24H2 открывает современный DirectUI-диалог, полностью тёмный на тёмной системе и светлый на светлой (следует теме Windows, не app), но теряет шаблон/превью/Encoding. Save-диалог — та же картина; app Light (V0/V2/V3) диалог не меняет, режим восстанавливается.

**Вывод.** Полностью тёмный legacy-диалог со `stc32` без хрупких хаков не получается; V2/V3 дают тёмную рамку при белом списке/filename edit и выглядят хуже текущего светлого диалога. Встроенные Open/Save оставить светлыми, тёмные — через опциональные системные `IFileDialog`. Win10 22H2 не проверялась (образа нет; поиск — после пробы); визуальная оценка автора — по контакт-листу.

## 2026-12-24 — план обновления из меню: v2

**Результат.** Обсуждены и сведены `docs/notes/app_update/bred4-update-plan.md` (v2) и обзор `bred4-update-audit.md`; план переписан под факты репозитория: ассеты версионные, все 0.x — GitHub pre-release, UI английский, `PRIVACY.md` обещает отсутствие сети, версия строго числовая (тег с суффиксом CI не пропускает), `win_elevate` уже даёт hardened-канал v3.

**Ключевые решения.** Апдейтер — Windows GUI, ручная проверка `Help → Check for Updates…`, только Release/ReleaseStatic; подпись ECDSA P-256 локально после публикации (PFX с паролем, ключ офлайн, публичный X‖Y вшит), ассеты `bred4-win64.manifest` + `.sig` (exe не дублируется, имя exe — в подписанном манифесте); установка через `win_elevate` v4 (вид запроса, payload в пайпе, цель — собственный путь дочернего процесса), без `%TEMP%` и `--apply-update`; скачивание в память, `.new`/`.old` с откатом, mutex по пути exe; notes — маркерная секция тела релиза, plain-text, CRLF; Win7 — best-effort.

**Triage аудита.** Пункты про инъекцию аргументов и подмену `%TEMP%` сняты транспортом; `WINHTTP_FLAG_SECURE_DEFAULTS` не существует (используется `WINHTTP_OPTION_SECURE_PROTOCOLS`); остальное принято (подписанный манифест как единственный источник решения, лимиты, прогресс/отмена, «restart required», защита от повторного скачивания, санитайзер notes).

**Статус.** Реализация не начата по указанию пользователя; правки `PRIVACY.md`, `REQUIREMENTS.md` (Т20), `PLAN.md` и release-skill отнесены к этапам реализации (план §16–17).

## 2026-12-24 — аудит v2 плана обновления и спека 2.1

**Обзор.** Разобран `docs/notes/audit/audit24.12.26/bred4-update-audit-v2.md`; утверждения сверены с кодом и документацией: одна константа протокола пишется в запрос и ответ с точным сравнением (`win_elevate.c:97,125,154,178`), документация запрещает `WinHttpCloseHandle` для синхронного запроса, `overwrite_files` у `action-gh-release` по умолчанию `true`, `gh attestation verify` умеет `--source-digest/--source-ref/--signer-workflow`, `brd_json_dom` не склеивает surrogate-пары. Все 16 пунктов приняты.

**Правки спеки (v2.1).** Проверка подписи и версии перенесена в дочерний elevated-процесс (payload `manifest|sig|exe`, `NOT_NEWER`, диалог из проверенного манифеста); save остаётся протоколом v3 в обе стороны, update — v4 с эхом версии в ответе; подпись привязана к build attestation CI и коммиту тега, `overwrite_files: false`; отмена — флаг + receive 2 с без закрытия хендлов из UI; добавлен гейт по `VERSIONINFO` на диске, уникальные `.new`/`.old`, lock-файл межсессионно, эскалация по отказу переименования, `.old` удаляется после показа окна; ошибки отделены от «нет обновлений»; PRIVACY перечисляет хосты ассетов; публичный ключ — 72-байтный `BCRYPT_ECCKEY_BLOB`.

**Статус.** Реализация не начата; план обновлён, документы реализации (`PRIVACY.md`, `REQUIREMENTS.md` Т20, `PLAN.md`, release-skill) отнесены к этапам 1 и 7.

## 2026-12-24 — приёмка обновления: старая сторона и разделение проверок

**Решение.** Первый релиз с апдейтером не имеет «старой стороны» среди опубликованного (`0.3.3` апдейтера не содержит). Зафиксированы три рецепта: A — две подряд настоящие версии (0.3.4 → 0.3.5, проверяет реальный путь и кросс-версионную совместимость, цена — лишний релиз); B — искусственная старая сборка (`project(VERSION 0.3.2)` локально, без коммита, `ReleaseStatic` против настоящего подписанного релиза, повторяемо); C — локальный HTTPS-стенд на dev-сборке (`BRED4_UPDATE_ENABLE=1`, `BRED4_UPDATE_API`, самоподписанный сертификат в VM) для отказов.

**Разделение.** B happy path (папка пользователя и `Program Files` с одобрением UAC) — вручную пользователем. A — при реальном релизе. Остальное (C-отказы, отказы путей, гейт по версии и второе окно, `.old`, отмена на медленном канале, elevation-путь при UAC off, скрипт подписи и attestation, notes/диалоги) — агент в одноразовом клоне Hyper-V (`vm-ui-test`/`tools/accept_vm`), итог в `docs/notes/acceptance_update_<дата>.md`. UAC-одобрение и UAC-отмена остаются ручными: secure desktop не автоматизируется и крадёт фокус в headless-клоне (факт из skill `vm-ui-test`).

**Статус.** Реализация не начата; §15 спеки обновлён (§15.1 рецепты, §15.2 матрица «кто проверяет»), этап 7 уточнён.

## 2026-12-24 — автоматизация UAC в VM: проба и рецепт

**Проба.** Одноразовые клоны Hyper-V, гостевая проба `Start-Process -Verb RunAs` и watcher. Подтверждено: `Msvm_Keyboard.PressKey/ReleaseKey` из обычной консоли хоста (Hyper-V Administrators) доставляют клавиши на secure desktop; `Esc` отменяет, `Alt+Y` и `Left`+`Space` одобряют; `Enter` отменяет, потому что default-кнопка в диалоге — `No`; `EVENT_SYSTEM_DESKTOPSWITCH` через `SetWinEventHook` с `WINEVENT_OUTOFCONTEXT` приходит в обе стороны из limited-токена; `OpenInputDesktop` даёт `Default` либо `NULL` + `ERROR_ACCESS_DENIED (5)`, имя `Winlogon` не читается даже elevated-токеном.

**Грабли.** Нужен message pump (`PeekMessage`/`DispatchMessage`) и heartbeat 200 мс; событие приходит и на блокировку экрана — нужен guard по состоянию приложения (в логе есть `start`, нет `exit=`); промпт появляется примерно через 0.3 с после `RunAs`, клавиша через ~0.4 с после события; `GetVirtualSystemThumbnailImage` (`Msvm_VirtualSystemManagementService`) отдаёт сырой RGB565 + 4 служебных байта, копировать построчно по `BitmapData.Stride`, запрошенное разрешение не выше `Msvm_VideoHead` (иначе код 32775).

**Спека.** §15.2 переведён на агентскую автоматизацию UAC для consent-prompt, добавлен §15.3 с рецептом и результатами пробы; credential-prompt остаётся ручным. Логи и снимки — `C:\HyperV\WinRT\projects\uacprobe2\results`.

## 2026-12-24 — этапы 1–2 апдейтера: контракт подписи и core

**Этап 1.** `release.yml`: build attestation (`actions/attest-build-provenance` v2, пин по SHA), job-permissions `id-token`/`attestations`, `overwrite_files: false`. `tools/update_keygen.ps1` — самоподписанный ECDSA P-256, зашифрованный PFX, заголовок с 72-байтным `BCRYPT_ECCPUBLIC_BLOB`; `tools/sign_release.ps1` — `gh attestation verify` с привязкой к репозиторию, workflow, коммиту тега и ref, сверка `VERSIONINFO`, детерминированный манифест, raw r‖s, upload без перезаписи. Проверено: на 0.3.3 скрипт падает на отсутствии attestation (как задумано); PS 5.1 не видит `GetECDsaPrivateKey` как extension method — вызов через `ECDsaCertificateExtensions`, а `SignData` без P1363-перегрузки отдаёт нужные 64 байта.

**Этап 2.** `src/core/brd_update.{c,h}`: разбор и сравнение `X.Y.Z` (суффикс старее), выбор релизов из GitHub-JSON (draft, мусорные теги, порядок, лимит 8, дубликаты), notes по маркерной секции с очисткой в plain text и CRLF, валидация манифеста (schema/product/arch/asset/size/sha256). `brd_json_dom`: склейка surrogate-пар, `brd_json_root`, `brd_json_scalar` (числа текстом; `brd_json_str` числа не отдаёт — на этом поймал первый прогон). `test_brd_update` — 16 кейсов, `test.bat fast` 81/81.

**Статус.** Этапы 1–2 закрыты. Дальше этап 3 (меню, WinHTTP-проверка, диалог); для этапа 4 нужен реальный ключ: `tools/update_keygen.ps1 -HeaderOut src/platform/win32/win_update_key.h` — пароль и offline-бэкап на стороне пользователя.

## 2026-12-24 — этап 3 апдейтера: меню, WinHTTP-проверка, диалог

**Код.** `win_update.{c,h}`: доступность фичи (Release/ReleaseStatic, в Debug — dev-гейт `BRED4_UPDATE_ENABLE`), WinHTTP-запрос списка релизов (`AUTOMATIC_PROXY` с fallback, TLS 1.2/1.3, receive 2 с, общий дедлайн 15 с, лимит 1 МиБ, UA `Bred4/<ver>`, `Accept: application/vnd.github+json`), модальный прогресс с Cancel, разбор через `brd_update`, диалоги «последняя версия» / «доступна версия» / ошибки с кнопкой `Release page`. `IDM_HELP_UPDATE` (801), пункт в Help, `IDD_UPDATE_PROGRESS` в rc. Политика FS: `win_open_url` в `win_file_io.c` (только `https://`, `ShellExecuteW`) с записью в `check_fs_policy`; единственный вызывающий — `win_update.c`.

**Проверка.** `build.bat Debug` зелёный, `test.bat fast` 81/81 (policy включён). Линковка была заблокирована запущенным `build\bred4.exe` — пользователь закрыл; промежуточно собирал во временном `build_verify`, после проверки удалён.

**Дальше.** Этап 4: манифест и подпись, скачивание exe в память, проверки PE/`VERSIONINFO`, диалог `IDD_UPDATE` с notes.

## 2026-12-24 — этап 4 апдейтера: подписанный манифест

**Код.** `brd_update_release_signed` — релиз без `bred4-win64.manifest` и `.sig` пропускается. `win_update`: после выбора кандидата качает манифест (лимит 64 КиБ) и подпись (≤1 КиБ) по `releases/download/<tag>/...`, проверяет ECDSA P-256 вшитым ключом через BCrypt, разбирает манифест и решает по версии **из подписанного манифеста**. 404 на ассетах — тихий пропуск кандидата (до 5 попыток); ошибка подписи/полей — диалог с версией, а не «обновлений нет».

**Проверка.** `build.bat Debug` и `test.bat fast` 81/81 (включая новый кейс `BrdUpdateSigned`). Позитивный путь проверится на первом подписанном релизе: у 0.3.3 ассетов подписи нет.

**Дальше.** Этап 5: диалог `IDD_UPDATE` с notes, скачивание exe в память, установка без elevation (уникальные `.new`/`.old`, lock-файл, гейт по `VERSIONINFO` на диске; проверка `VERSIONINFO` скачанного файла — после записи `.new`, перед переименованием).

## 2026-12-24 — этап 5 апдейтера: диалог, загрузка и установка без elevation

**Код.** `IDD_UPDATE` (версии, read-only notes из маркерной секции, кнопки Update/Cancel/Release page); прогресс-диалог с полосой и процентом. Скачивание exe в память с лимитом из манифеста, проверка размера, SHA-256 и PE x64; гейт по `VERSIONINFO` файла на диске; lock-файл `<exe>.update.lock` (`CREATE_NEW|DELETE_ON_CLOSE`, ожидание 5 с); запись `<exe>.new-<hex>` с `FlushFileBuffers`; повторная проверка `VERSIONINFO` уже записанного файла; уникальный `<exe>.old-<hex>` и переименования с откатом. Ошибки разделены: access denied / busy / already installed / verification / HTTP.

**Проверка.** `build.bat Debug` и `test.bat fast` 81/81. Позитивный E2E ждёт первого подписанного релиза; установка в `Program Files` пока честно сообщает о нехватке прав.

**Дальше.** Этап 6: `win_elevate` v4 — вид запроса, проверка манифеста и подписи в дочернем процессе, `NOT_NEWER`, эскалация по `ACCESS_DENIED`, золотые тесты v3-протокола.

## 2026-12-24 — этап 6, часть 1: общий верификатор и замена exe

**Код.** `win_update_verify.{h,c}` — проверка подписи манифеста, SHA-256, PE x64 и `VERSIONINFO` файла вынесены из `win_update.c` в общий модуль: он понадобится и родителю, и elevated-ребёнку. `win_file_replace_exe` в `win_file_io.c` — lock-файл, уникальные `.new`/`.old`, flush, переименования с откатом; `install_worker` вызывает его вместо локального танца. Проверка `VERSIONINFO` записанного `.new` убрана осознанно: байты уже связаны подписанным хешем, а `VERSIONINFO` на диске проверяется до загрузки.

**Проверка.** Debug + `test.bat fast` 81/81. По пути неверный диапазон в скрипте удаления снёс кусок `win_update.c` — файл откачен из последнего коммита, правки повторены точными маркерами.

**Дальше.** Этап 6, часть 2: протокол v4 (save=3 / update=4, `kind`, echo версии в ответе), проверка blob в дочернем процессе, эскалация из `install_worker` по `ACCESS_DENIED`.

## 2026-12-24 — этап 6, часть 2: протокол v4 и установка с elevation

**Код.** Протокол `win_elevate`: `save = 3` в обе стороны, `update = 4` с полем `kind`, ответ эхом версии запроса, `NOT_NEWER` (exit 16); v3-запрос/ответ не изменились байт-в-байт, v4-запрос = magic+ver+kind+тот же заголовок. Дочерний процесс читает 12 байт, выбирает декодер, для `kind=update` не ждёт путь, разбирает blob `u32 man_len | manifest | sig | exe`, проверяет подпись вшитым ключом, поля манифеста, размер, PE и `VERSIONINFO` собственного файла, показывает подтверждение с версией и ставит через `win_file_replace_exe`; неизвестная версия — диалог «Bred4 was updated. Restart the application.». Родитель: `win_elevate_run_update_modal` (общий `run_job_modal`), v4-запрос без пути, ответ с версией 4, после успеха сверяет хеш своего exe с ожидаемым. `win_update`: при `ACCESS_DENIED` на записи собирает blob (манифест и подпись перекачиваются, ребёнок всё равно проверяет их сам) и вызывает модальный update-путь.

**Проверка.** `build.bat Debug` и `test.bat fast` 81/81. Новые тесты: v3-запрос остаётся 140 байт с версией 3, v4-roundtrip и отказ на чужом `kind`, `NOT_NEWER` в маппинге exit-кодов, SHA-256/PE-вектора, отказ проверки подписи при нулевой/короткой подписи.

**Дальше.** Этап 7: E2E на первом подписанном релизе (0.3.4 → 0.3.5), агентские VM-прогоны отказов (нужен локальный HTTPS-стенд), документы (`PRIVACY.md`, `REQUIREMENTS.md` Т20, `PLAN.md`, release-skill).

## 2026-12-25 — P1/P2 остатка: URL ассетов из API и проверка VERSIONINFO

**P1.** `brd_update_asset_url` в core: берёт `browser_download_url` нужного ассета из JSON, требует `https://`, отсекает управляющие символы и переполнение. `win_update` держит `WinUpdateRelease` (tag, манифест, три URL) и больше не собирает адреса сам; установка и эскалация используют сохранённые URL; dev-override `BRED4_UPDATE_API` без `https://` игнорируется с записью в лог. Тесты core на найденный/отсутствующий/не-https/короткий буфер.

**P2.** `win_file_version` переехала из `win_update_verify` в `win_file_io`; `win_file_replace_exe` принимает ожидаемую версию, после записи и flush проверяет `VERSIONINFO` `.new` до переименования (суффикс отвергается), при несовпадении — `ERROR_INVALID_DATA`, цель не тронута, `.new` удалён. Helper чистит `<path>.old-*` перед записью. `version.lib` добавлен таргетам, компилирующим `win_file_io.c`. Тест `ReplaceExeChecksVersion`: несовпадение версии и успешный путь.

**Проверка.** `build.bat Debug`, `test.bat fast` 81/81 (policy и hermetic включены).

**Дальше.** P3: `restart required` в меню, очистка `.old` при старте после показа окна, запись состояния в лог.

## 2026-12-25 — P3: restart-required в меню и очистка .old

**Код.** `win_update_startup` вызывается после показа главного окна: чистит `<exe>.old-*` и пишет в лог версию на диске. После успешной установки (прямой и elevated) версия запоминается в сессии, пункт Help меняется на `Check for &Updates... (restart required)`, повторный клик показывает сообщение и в сеть не ходит. `win_main_menu_help()` отдаёт подменю Help по сохранённому HMENU, а не по индексу.

**Проверка.** `build.bat Debug` и `test.bat fast` 81/81. Ручной критерий (смена пункта после установки) требует стенда или релиза — установку иначе не вызвать.

**Дальше.** P4: `tools/sign_manifest.ps1`, HTTPS-стенд в VM, прогоны отказов.

## 2026-12-25 — P4: локальная подпись и HTTPS-стенд

**Инструменты.** `tools/sign_manifest.ps1` — манифест и подпись по локальному exe, сверка `VERSIONINFO` с версией, `SecureString`-параметр пароля для программных прогонов. `tools/accept_vm/update_stand/`: `make_cert.ps1` (localhost, RSA 2048, PFX+CER, сутки), `make_release.ps1` (раскладка `dist/<tag>` + GitHub-образный `releases.json` с `browser_download_url` на стенд и маркером notes), `guest_server.ps1` (импорт PFX/CER, `netsh sslcert`/`urlacl`, `HttpListener` на `https://localhost:8443`), README.

**Проверка на хосте.** Стендовый релиз собран временным ключом: манифест 221 Б, подпись 64 Б, self-verify; JSON содержит три URL и маркер notes. Сервер и клиент проверяются в VM отдельным прогоном.

**Дальше.** VM: сервер в госте, клиент Debug с dev-гейтом, сценарии отказов (подпись, хеш, не-PE, 404, даунгрейд, отмена, нет места).

## 2026-12-25 — приёмка апдейтера на HTTPS-стенде

**Стенд.** Клиент 0.3.3 `ReleaseStatic` с тестовым ключом и прошитым URL стенда, «новая» 0.3.4 `ReleaseStatic`, манифест подписан `tools/sign_manifest.ps1`; в госте `HttpListener` на `https://localhost:8443` с самоподписанным сертификатом. Прогон в одноразовом клоне `updstand-20261225-013542-01`, диалоги — сообщениями (`WM_COMMAND`/`TDM_CLICK_BUTTON`).

**Результаты.** Отказ по подписи: `manifest rejected (v0.3.4)`, версия осталась 0.3.3, `.old` не появился. Happy path: `manifest v0.3.4 verified` → `v0.3.4 available` → `installed v0.3.4` → `install complete` → `installed 0.3.4, restart required`; на диске 0.3.4, `<exe>.old-<hex>` создан и удалён следующим стартом; установленный бинарник запускается (`on disk 0.3.4`).

**Грабли.** Debug-сборка в чистой VM не стартует (нет debug-CRT) — стенд собирается `ReleaseStatic`; процессы, запущенные из WinRM-сессии, не живут — сервер поднимается scheduled task'ом; пароль PFX нужно передавать явно; старый `result.json` и зависшие процессы ломают повторные прогоны.

**Артефакты.** Отчёт `docs/notes/acceptance_update_stand_2026-12-25.md`; харнесс `tools/accept_vm/update_stand` (`run_stand.ps1`, `stand_driver.ps1`, `send_seq.ps1`); снимки, логи и сборки — `C:\HyperV\WinRT\projects\updatestand`.

**Дальше.** Program Files + UAC (одобрение через WMI-клавиши и отмена), остальные отказы из §15.2, визуальная проверка `(restart required)`.

## 2026-12-25 — матрица UAC и отказов апдейтера

**Результаты.** `uac-approve` (Program Files): `installed v0.3.4 (elevated)` + `restart required`, `.old-*` создан. `uac-cancel`: `elevated install cancelled`, версия 0.3.3. `badhash` (байт exe испорчен после подписи): `install verification failed`. `missing-exe`: `HTTP 404`. `downgrade` (в списке только v0.3.2): `up to date`. Меню после установки — `Check for Updates... (restart required)`, снято скриншотом.

**Грабли.** Сервер ищет `root\releases.json`, а не `root\good\`; readiness через TLS ломался рассинхроном часов клона — синхронизация `Set-Date` и проверка слушающего порта вместо HTTPS; UAC-подтверждение и подтверждение elevated-ребёнка требуют разных кнопок (`Alt+Y` на secure desktop, `Yes` в TaskDialog).

**Артефакты.** Отчёт `docs/notes/acceptance_update_stand_2026-12-25.md` дополнен матрицей; `tools/accept_vm/update_stand/stand_matrix.ps1` в харнессе; снимки — `C:\HyperV\WinRT\projects\updatestand\run-uac\shots`.

**Дальше.** Из приёмки остались: отмена во время скачивания (медленный канал), нехватка места, не-PE payload (unit-тест), credential-prompt UAC. Реальная цепочка attestation+ключ — на релизе 0.3.4 → 0.3.5.

## 2026-12-25 — P5: документы апдейтера, выпуск отложен

**Решение.** Автор выбрал закрыть только документы (P5): выпуск с апдейтером отложен, версия не выбиралась. Остаток приёмки (§15.2) и E2E по реальной цепочке attestation+подпись — после решения о релизе.

**Документы.** `PRIVACY.md`: утверждение «не делает сетевых запросов» заменено на явную проверку по клику — один запрос к `api.github.com`, загрузки с `github.com`/`objects.githubusercontent.com`, только метаданные HTTPS, ничего из документов; дата 25.12. `REQUIREMENTS.md` — Т20: весь контракт (подпись ECDSA P-256 и notes-маркер, установка без elevation и через `win_elevate` v4, `(restart required)`, Win7 best-effort, офлайн-ключ и attestation) со статусом «реализовано, принято на стенде; остаток и E2E — после релиза». `PLAN.md` — статус на 25.12 (0.3.1–0.3.3, апдейтер) и раздел M10: реализация, приёмка, документы, остаток. Release-skill: preflight с ключом и его бэкапом, notes-маркер в теле релиза, раздел «Sign the update manifest» (`sign_release.ps1`, четыре ассета, attestation только с релиза после 24.12), pitfalls (неподписанный релиз невидим апдейтеру; ключ не пересоздаётся; подписывается только CI-ассет тега) и обновлённый Definition of done.

**Хвосты.** Закоммичены правки `stand_driver.ps1` (кнопка `Yes` в TaskDialog elevated-ребёнка, снимок меню Help) — использовались в матрице 25.12, но оставались в дереве. Черновик `docs/notes/getopenfilename-dark-theme.md` в репозиторий не входит: он перекрыт отчётом пробы `dark_legacy_dialog_probe_2026-12-24.md`; файл не тронут, решение об удалении — за автором.

**Проверка.** Правки только в Markdown и release-skill, код не менялся: `test.bat fast` 81/81 (Debug, policy и hermetic включены). `gate.bat` не гонялся — собирать нечего.

**Дальше.** По решению автора: остаток матрицы отказов (отмена на медленном канале, нехватка места, не-PE unit, отказы путей, второе окно) и/или релиз с апдейтером и E2E. До релиза — офлайн-бэкап PFX `%USERPROFILE%\.bred4\update-signing-key.pfx` и пароля.

## 2026-12-25 — P3 аудита Win32: план, аудит плана, S1–S6

**План и аудит.** `docs/notes/plan_p3_2026-12-25.md` (v3) и `audit_plan_p3_2026-12-25.md`: все 21 пункт P3 сверены с кодом 25.12 (часть находок уже была закрыта: multi-file DnD, close у cmdlist-таргета). Независимый аудит плана дал 3 P1 (арифметика temp-имени, маски sweep, правило сброса суррогатов), 18 P2 и 7 P3; план переписан. Замеры по ходу: `FILE_BASIC_INFO.ChangeTime` не меняется при перезаписи и `SetFileTime`, поэтому строгость stat держится на volume/index, а внутристрочная правка того же размера с восстановленным mtime — принятое ограничение; хеш-схема короткого temp-имени давала выигрыш в пару символов и заменена на детерминированное `.b4<leaf>.tmp` (path+7, до 252); `CreateDirectoryW` держит лимит `MAX_PATH-12` (248) — тестовые каталоги до 247.

**S1–S6.** Файловый слой: temp-имена, sweep, volume/index в `WinFileStat`; настройки: per-field 3-way merge, `.bad` для битого `settings.ini`; legacy-фильтр: пара целиком; goto-резолвер; preview чистится на всех ошибках; D2D: guards `out == NULL`, mutex фабрики, HWND 0×0 = `S_OK`, PNG-дампы в wrap отказывают и клампятся 16384; печать: free dev-handles только при `SUCCEEDED`, PRINT без DC — лог и тост; суррогаты: high/low/прочее и сброс на keydown; DnD: тост о пропущенных длинных путях; recovery: валидатор claim, child-env 0/1/-1, `unclaim` на отказах spawn; старт: `app_shutdown` на ранних отказах, guard layout; `/guard:cf` в compile+link (CFG-таблица 221 функция, DebugAsan собирается).

**Тесты.** `test.bat fast` 81/81 после каждого этапа; новые кейсы в `test_file_io_win32` (длинные пути 245/253, sweep, stat/identity), `test_session_win32` (подмена файла с теми же size/mtime), `test_prefs_win32` (merge, cap, `.bad`), `test_dlg_filters_win32` (пара-атомарность, goto), `test_edit_win32` (суррогаты через `win_edit_debug_char`), `test_render_win32` (PNG dims, `out == NULL`, HWND 0×0), `test_recovery_win32` (валидатор claim, child-env), `test_win_drop_win32` (текст о пропущенных). Документы: `ARCHITECTURE.md` (temp/sweep/stat, PNG), `win_file_io.h`, `win_recovery.h`.

**Дальше.** Следующая задача по решению автора — подсветка всех совпадений; остаток приёмки апдейтера и релиз — отдельно.
