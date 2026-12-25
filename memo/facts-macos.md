# Факты: macOS (bred4)

Новый доп-target: на не-Windows хосте собирается только ядро (портативный
C17) и портативные тесты; GUI остаётся Win32-слоем.

## Сборка и тесты

```sh
cmake -G Ninja -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure
```

- Платформенный слой (`src/platform/win32`, приложение `bred4`, edit/render,
  clipboard и recovery-тесты) включается только при `WIN32`.
- `VMEM_SRC` на не-Windows — `tests/posix_vmem.c` (mmap/mprotect/madvise).
- Страница пула `FLO_PAGE_SIZE` привязана к ОС: 16 КиБ на Apple Silicon
  (`__APPLE__ && __aarch64__`), иначе 4 КиБ — guard-страницы и decommit-единицы
  не должны делить страницу с живыми данными. `flo_alloc_static` держит слот
  sentinel-маркером (`FLO_SLOT_RESERVED`), `flo_live_state` его пропускает,
  `flo_free_handle` освобождает неиспользованный слот (14.12).
- **C11 threads (B3, 07.12):** Apple clang определяет `__STDC_NO_THREADS__` и
  не имеет `<threads.h>`; `brd_lex_vm_blob.c` под этим guard'ом использует
  pthread (`pthread_once`/`pthread_mutex_t`), потокобезопасность кэша
  грамматик сохраняется; тесты идут через pthread-шим
  `tests/test_threads.h` (те же `thrd_*` имена), поэтому `threads.*`
  выполняются и на mac. После pull'а
  Windows-коммитов нужна **полная** пересборка: инкрементальный ctest может
  гонять объекты, собранные до pull'а (mtime), и не увидеть несовместимость
  (так `threads.h` всплыл только после `git pull --rebase`).
- **Пробы стоимости A′ (07.12):** `probe_pool_prepare`/`probe_pool_prepare_dbg`
  (pool-level, включают `flo_pool.c`) и `probe_doc_pool` (doc-level) — цели
  `EXCLUDE_FROM_ALL`, вне ctest; методика и числа —
  `docs/notes/probe_pool_prepare_2026-12-07.md`.
- `test_render_glyphs` — чистый C с core-заголовками, собирается и на macOS;
  policy-тесты (`core_pure`, `fs_policy`, `test_hermetic`) сканируют исходники
  и ОС-независимы.
- Флаги `/W4 /utf-8 /WX` и MSVC-runtime — только MSVC; на clang/gcc наши
  цели собираются с `-Wall -Wextra -Werror` (vendored `ubench.h` —
  исключение, только `bred4_bench`).
- CI: `.github/workflows/macos-core.yml` — macos-latest, Debug, **один job**: блокирующий `ctest -LE perf` (73 fast + 3 slow = 76), затем non-blocking шаг `ctest -L perf` (2, `--repeat until-pass:3`, `continue-on-error` на шаге, `if: always()`) — промах бюджета даёт красный шаг при зелёном job/run; timeout 30 мин, `concurrency` cancel-in-progress. Push/PR-триггеры **с 19.11 временно отключены** (остался `workflow_dispatch`): mac-разработка идёт на одной машине, проверка — локальный gate; причина — очередь macOS-раннеров приватного репо. Прогоны 49265315109 и 49273453634 (текущий HEAD, 14.12) зелёные (очередь ~5 мин, job ~4m24s). Windows CI — `release.yml`, только теги `v*`/вручную; ручной прогон 48772027200 (11.12) был, `windows` 3m36s; win32-тесты в CI не входят — Windows-линия проверяется локальным `gate.bat`.
- **Linux CI** (добавлен 24.11; 28.11 был `disabled_manually`; **14.12 включён для dispatch**): `.github/workflows/linux-core.yml` — `runs-on: ubuntu-24.04` (пин ради glibc-пола 2.34 у Debug-артефакта), Ninja, `workflow_dispatch` (push/PR-блок закомментирован), `concurrency` cancel-in-progress. Джобы: `core` (61: core+policy+tty, `-LE "perf|slow"`, артефакт `br4-linux-x64`), `slow` (3), `perf` (1, `--repeat until-pass:3`, `continue-on-error` на шаге), `sanitizers` matrix asan/ubsan/tsan (по 64: `-LE perf`, slow входит). Финальный прогон 49272849207 (14.12) — **6/6 success 3m04s** (core 32 с, slow 2m18, perf 22 с, asan 2m14, ubsan 2m14, tsan 2m59). GCC 13 вскрыл pre-existing `-Werror=format-truncation` в `tests/test_tty_file_io.c` (пути через `td_path`, 20400e8); UBSan — `memcpy`/`memcmp` с NULL и длиной 0 (`tty_session.c`, `test_brd_doc.c`, 3fcbc26). **TSan-слепая зона glibc:** C11 `thrd_create`/`call_once`/`mtx_*` ходят во внутренние pthread-символы мимо перехватчиков TSan → новый поток без TSan-состояния (SEGV в `__tsan_func_entry`) и ложные гонки кэша; под `__SANITIZE_THREAD__` `brd_lex_vm_blob.c` и тестовый `test_brd_doc` (`BRED4_TEST_PTHREAD_SHIM`) используют pthread напрямую (20b7c98, f5326e9). Запуск — `gh workflow run linux-core.yml --ref main`; автозапусков нет. Артефакт — Debug, не stripped, ~6 МБ; glibc ≥ 2.34 (Ubuntu 22.04+/Debian 12).
- **Тулчейн CentOS-машины — devtoolset-8 (gcc 8.3.1):** его `-Wformat-truncation` слабее в range-анализе через вызовы (не видит границ, выведенных из `static`-функции без инлайна в Debug) — такие места CI на gcc 14 не ловит. Политика: чинить локально клампом/явной границей, проверку не отключать; список всех ошибок за один проход — `cmake --build build -- -k 2>&1 | grep -E "error:" | sort -u`.
- **Статус-сообщения tty** (24.11): `a->msg` + `a->msg_hold_us`; ошибки и уведомления с hold ставятся только через `session_message` в `tty_session.c` (до 24.11 — `session_error`) — он даёт hold `TTY_MSG_HOLD_US` (7 с, паритет win `BRED4_TOAST_MS`), `needs_paint` и переживает mouse-release после клика в меню; `tty_app_iterate` снимает сообщение по дедлайну, `app_idle_ms` просыпается к нему. Обычные сообщения («reloaded» и ошибки без hold) живут до следующего ввода. Новые ошибки — не писать `snprintf(a->msg, ...)` напрямую, иначе кадр не запросится и сообщение исчезнет на первом же событии. Тост занимает всю нижнюю строку (без `[No Name]` и позиции каретки), файловые ошибки — в win-формате W10: `Cannot open file (причина): путь` — фиксированная английская причина в скобках у lead'а, путь режется слева с `…` (с 28.11 вместо `strerror` — он локализуется по LC_MESSAGES; причины даёт `tty_file_error.{c,h}`: errno→`BrdFileErrorKind` + фразы, зеркала `win_file_io.c`/mac `FileErrors.swift`; unmapped → `system error <N>`; направления read/write различаются параметром); в `TTY_MODE_CONFIRM` строка отдаётся вопросу (`q`, затем msg), клик по нижней строке снимает сообщение сразу. Рендер сам обрывает по границе экрана без эллипсиса, `a->msg` — 160 байт.
- **MRU-меню tty: сокращение длинных путей (24.11):** `tty_render_path_brief(path, room, out, cap)` в `tty_render.c` повторяет правила GUI-функции `win_path_brief` (`win_file_io.c`, её зовёт `mru_fill_menu` с `MRU_MENU_PATH_CHARS=65`): влезает — как есть; иначе корень + `…/` + хвост (хвост растёт целыми компонентами до 60% бюджета, лист всегда целиком); лист не влезает — корень и конец листа (расширение выживает); room ≤ 3 — суффикс. Отличия от win: бюджет в клетках, разделитель `/`, многоточие `…` (1 клетка, резерв 2 вместо 4). Панель MRU ограничена `TTY_MENU_PATH_CELLS=40`, `render_row` зовёт brief с `width-3`; широкий глиф на границе префикса не разрезается (`cell_prefix`). Тесты: `TtyApp.OpenRecentBriefsLongPaths` (клетки строки меню: `/` в начале, `…` на 17-й клетке, basename; проверен мутацией — старый голый суффикс падает), `TtyApp.PathBriefRules` (влезает / 60%-хвост / лист не влезает / суффикс / CJK-граница). **С 24.11 тот же brief и в статусной строке** (`render_status`): путь рисуется `tty_render_path_brief` в бюджет `cols - dl - 2`, детали — вторым `tty_render_text_utf8` с колонки `cells + 2` (общий буфер `text[1152]` убран, `pbuf` — `sizeof a->sess.path + 8`); старый обрез по байтам с ведущим `…` ушёл. Регресс — `TtyApp.StatusPathUsesTheBriefRules` (путь начинается с `/`, `…` не в клетке 0 и сразу перед `/`, basename и `UTF-8` видны; мутацией проверено, что старый суффикс падает).
- **Счётчик find в статусной строке (24.11):** `match N of M` больше не `a->msg` (тот занимал всю строку и прятал `Ln, Col`) — отдельное поле `char find_info[32]` в `BrdTtyApp`, рисуется первым элементом tail в `status_details`: `path  Ln 3, Col 5 | UTF-8 | LF | - | Text | match 1 of 2`. Ставит его только `tty_minibuf_find_again`; снимается на keyboard/text/paste-событии и на mouse-*press*, при открытии find/replace (`tty_minibuf_search_begin`) и при смене документа (`tty_app_install`). **Mouse-release не снимает** — клик по пункту меню выполняет действие на press, и следующий за ним release гасил счётчик через кадр (автор: «промелькнёт и сразу исчезает»). Регрессы — `TtyApp.FindCountKeepsTheCaretPositionVisible` (строка содержит `Col` и `match 1 of 2`, после стрелки счётчика нет) и `TtyApp.FindNextFromTheMenuSurvivesTheMouseRelease` (клик по Search → Find Next + release; проверен мутацией: с безусловной очисткой падает).
- **Ловушка wrap-API:** `brd_wrap_byte_cell`/`brd_wrap_cell_col` возвращают **false** для строк без переносов (одна визуальная строка, breaks нет) — потребитель обязан падать на `brd_grid_cell_of_col`/`brd_grid_col_of_cell`. В `tty_render.c` (`caret_screen`) fallback забыли: под wrap курсор рисовался в колонке 0 на всех коротких строках (баг всплыл при переходе «мега-JSON → XML»). Core `edit_cell_of_col`, win `view_cell_of_col`, mac `cellOf` — с fallback; новые потребители обязаны тоже.
- **Инвариант вывода tty (24.11):** ни одна клетка не пишет в терминал C0/DEL/C1 — предикат `tty_paint_cp_safe` (tty_paint), общий для `fill_entry` и `tty_render_text_utf8`. Контролы документа: C0/DEL — `^X`/`^?` DIM (core даёт две клетки), C1 — `×` DIM, NUL — пустая клетка. В debug-сборках `paint_check` в `paint_run` делает abort при утечке — новый источник клеток обязан проходить через предикат. Предыстория: painter пишет `seq` клетки сырыми байтами, и бинарник отдавал терминалу `BEL`/`SO`/`SI`/`FF` (charset shift, прокрутка). Painter ставит CUP перед каждой клеткой с `seq`, включая ASCII, поэтому файловые `ESC[` не выполнялись; правки painter'а это не должны сломать. Тост бинарника — `Binary file shown as text.` при `is_binary` и не-UTF-16 (win parity).
- **Декодер и X10-мышь (24.11):** голый `CSI M` — X10-отчёт, три следующих байта глотаются (`x10_left`); SS3 `ESC O M` (keypad) и параметризованный `CSI … M` текст не трогают. DCS не глотать: `ESC P` — это ещё Alt+Shift+P. Тело DCS-ответа по-прежнему вставляется как текст (запросов, рождающих DCS, br4 не шлёт).

- **tty encoding в MRU (15.12, E1):** `BrdMruEntry.encoding` заполняется
  фактической BOM-resolved кодировкой после open/save/Save As
  (`mru_set_encoding`: копия entry, чтобы view/lang не сбросились).
  Plain Open (`tty_session_open_file`) — auto-detect и перезапись entry;
  Open Recent с валидной stored — `brd_file_from_mem_force` (BOM
  matching consumed); AUTO/невалидное — auto. `tty_session_reload` =
  `reload_as(s->encoding)`; `reload_as(AUTO)` — re-detect и затем
  текущая. Open Recent при dirty-буфере хранит `pending_open_path` +
  `pending_open_enc`, не индекс MRU (Save As сдвигал индексы — аудит
  P1.1). `tty_session_commit_mru` без `state.lock` диск не пишет.
  Тесты — 7 новых в `test_tty_app` (forced CP866 vs auto UTF-8, plain
  Open, reload/as, save encoding, dirty Open Recent + Save As, UTF-16
  BOM, commit без lock). **E2 (15.12):** File → Reload As — динамическое
  подменю `Auto-detect` + `brd_enc_list`; dirty-confirm хранит
  `pending_reload_enc` и после `y` зовёт `reload_as`; обычный Reload идёт
  тем же путём с текущей кодировкой. Тесты `ReloadAsMenuForcesEncoding`,
  `ReloadAsConfirmUsesSelectedEncoding`; старые меню-тесты сдвинуты
  (Save/Save As — строки 6/7, Reload — `r`+Enter, Exit — строка 10).
  **E3 (15.12):** Save As после пути (и overwrite-confirm, если цель
  существует) показывает `TTY_MODE_SAVE_OPTS`: Encoding
  (`brd_enc_list`, без Auto), BOM (UTF-8/UTF-16, иначе `n/a`), EOL
  As-is/LF/CRLF/CR, `[ Save ]`; `save_as_commit` временно применяет
  opts к сессии, `tty_session_save` пишет `s->eol_policy`, при ошибке
  восстанавливает path/encoding/BOM/EOL; same-path Save As оверлей не
  показывает. Тесты `SaveAsOptionsEncodingBomEol` (UTF-16LE+BOM+LF,
  побайтово), `SaveAsOptionsCancelAndBomPolicy`, обновлённый
  `SaveAsExistingTargetConfirms` (CP1251). **E4 (15.12):** Settings →
  `Margin X`/`Margin Y` (мм, 0..50, шаг 1; Right/Space/Enter/клик +1,
  Left −1, кламп без цикла) на странице Print; load/commit ключей
  `print_margin_x_mm/y_mm` уже был, print берёт значения при вызове.
  **E5 (15.12):** Settings — страницы Global/Current type/Print (Tab и
  Shift+Tab, рамка 40×10, close-row по текущей странице); Global
  получил мастеров `Syntax`/`Diagnostics`, Current type — `File type`
  (extension или `untitled`), `Syntax` (Auto/Off/язык), `Diagnostics`
  (Default/On/Off). Модель — `settings_syntax`/`settings_diag` +
  `TtyTypePref type_prefs[32]`; `tty_session_apply_policy`: per-file MRU
  > per-type > master/auto (diag: per-type > master; язык diagnostics —
  per-file > per-type > auto). Persist — mac-совместимый `[syntax]`
  (`syntax`/`diagnostics` = 0|1, `syntax.<ext>`, `diag.<ext>`) с
  read-merge-write: чужие `diag_tips` и win `[diagnostics] type.*`
  сохраняются, устаревший `[diagnostics] diagnostics=` чистится;
  `[print]`-булевы теперь `0|1`, on/off по-прежнему читается. View →
  Syntax checkmarks — `tty_session_syntax_choice` (per-file, затем
  per-type). Тесты `PrintMarginsSettingsAdjust`,
  `SettingsTypePageOverrides`, `LanguageAndDiagPolicyPrecedence`,
  `SettingsPreserveForeignSyntaxKeys`. **E6 (15.12):** Current type →
  `Tab size` (1..16), `Indent` (Auto/Spaces/Tabs), `Virtual space`;
  `TtyTypePref` получил `tab_size`/`indent`/`vspace` (0/−1/−1 = default),
  `tty_session_indent` считает effective prefs от
  `brd_indent_defaults` по языку, `apply_policy` зовёт
  `brd_doc_set_tab_size`/`brd_doc_set_indent_mode`/`brd_edit_set_vspace`
  обеим панелям и `tty_app_relayout` при смене tab (wrap_sync сам
  сбрасывает breaks и держит каретку). Persist `[indent]`: `tab.<ext>`,
  `indent.<ext>=spaces|tabs`, `vspace.<ext>=1|0` (on/off читается);
  commit сохраняет win-ключи `@syntax`, mac GUI при save может потерять
  `tab.*`/`indent.*` (пишет только известные поля). Тесты
  `IndentOverridesApplyAndPersist`, `TabSizeRewrapsAndKeepsCaret`.
  **E7 (15.12):** find/replace декодируют `\n`/`\\`
  (`brd_sesc_unescape_ui`) в запросе, live-подсветке и замене; замена с
  LF идёт через `brd_doc_replace_block` (не replace_matches). Replace
  All: многострочные совпадения — search only, при ≥16 —
  `TTY_CONFIRM_REPLACE_ALL` (n/Esc → phase2 без правок). Find in
  Selection: `find_range` + `find_range_ver`, Alt+S capture STREAM
  (BLOCK/пусто — отказ), повторный — off, маркер ` Sel`; снимок
  сбрасывается по `content_version`, смене документа/панели. Тесты
  `FindPatternNewlineAndReplacement`, `FindInSelectionScopesAndToggles`,
  `FindRangeInvalidatedByEdit`, `ReplaceAllConfirmsLargeRuns`,
  `ReplaceAllSmallRunAndMultiLineRefusal`; keys.md обновлён.
  **E8/E9 (16.12):** recovery в tty решён отдельным полным этапом после
  E9 и handoff (не accepted limitation); дизайн — в handoff
  2026-12-16. E9: REQUIREMENTS **T18**, ARCHITECTURE «tty-редактор»,
  keys.md; финальный гейт Debug **76/76**, strict perf **2/2**,
  DebugAsan tty **11/11**, `fs_policy_tty`/`test_hermetic` зелёные.
  Живая приёмка Terminal.app/WSL — за автором. План/аудит —
  `docs/notes/{plan_tty_parity,audit_plan_tty_e1}_2026-12-15.md`.

- **TTY recovery — TCR4 v1 (16.12, T19):** app-модуль
  `src/platform/tty/tty_recovery.{c,h}` (store + scheduling + два
  оверлея). Формат: 132-байтный заголовок (magic `TCR4`, version 1,
  header_size, CRC32 по заголовку с обнулённым полем, timestamp, pid,
  flags, session_start, encoding, lang, eol_policy, path_len,
  `BrdViewPersist`, disk baseline, snapshot_len) + UTF-8 path (≤4095) +
  `BDR4` v2 из `brd_doc_snapshot`; читатель — `brd_doc_from_snapshot_ex`.
  Пороги записи 16 MiB periodic / 64 MiB suspend — **не** предел
  формата: reader принимает до `TTY_REC_MAX_CONTAINER` =
  2×`BRD_MAX_FILE_SIZE`+64 KiB. Каталог
  `${XDG_STATE_HOME:-~/.local/state}/bred4/recovery` 0700 (файлы 0600),
  `BRED4_RECOVERY_DIR` заменяет его целиком; имя
  `rec-<pid>-<start>.tcr`, занятое → `-2`, `-3`…; claim — `flock` на
  `<container>.lock` на всё время жизни, scanner делает `LOCK_NB` и
  пропускает залоченные; cleanup идёт **до** claim и orphan-lock снимает
  только если `LOCK_NB` удался (lock живого инстанса не трогает).
  Запись атомарная: `mkstemp` + `fchmod 0600` + header/payload двумя
  записями + `rename` поверх имени; приватный reader — `O_NOFOLLOW` +
  `S_ISREG`, симлинк-контейнер не пишется/не читается (P1.3 аудита).
  Планировщик: `note_edit` → `due=now+3s`, `deadline=now+15s` (первая
  правка серии), `tty_recovery_tick` в конце iterate; periodic ≤16 MiB
  (`recovery paused: document >16 MiB` один раз), suspend ≤64 MiB,
  SIGINT/SIGTERM/SIGHUP/EOF — без лимита; ошибка записи оставляет dirty,
  `due=now+3s`, notice один раз, выход не блокирует (stderr после
  alt-screen через `tty_recovery_print_signal_error`, suspend — notice
  после resume). Save/диск-открытие/New/Reload/discard-quit и undo к
  clean удаляют контейнер (при неудаче `retire .done`); `tty_app_install`
  дропает старый контейнер и сбрасывает `recovered`, restore ставит его
  после install; `tty_session_dirty(a)` = `brd_edit_dirty(doc,
  saved_once || recovered)` — восстановленный буфер dirty до Save.
  Restore: source-claim `LOCK_NB`, load, `brd_cells_max_prime`,
  install, encoding/BOM/eol (и `brd_doc_set_paste_eol`), язык контейнера
  > MRU через `tty_session_apply_policy`, view, baseline,
  `tty_scan_prime`, затем flush в свой контейнер и только после успеха
  удаление источника. UI: `TTY_MODE_REC_PROMPT` (3 кнопки; Esc =
  Cancel/Not now, Enter = Restore; DIVERGED без файла — 2 кнопки) и
  `TTY_MODE_REC_LIST` (Enter/d/Esc, мышь/колесо, `d` →
  `TTY_CONFIRM_RECOVERY_DELETE`); `File → Recovery...` после Open
  Recent, `en_recovery` = `rec_avail`, probe при открытии меню; dirty —
  `TTY_CONFIRM_RECOVERY_OPEN`. Startup: `main` вызывает
  `tty_recovery_startup_prepare` до enter_screen (ошибка CLI без
  контейнера по-прежнему в stderr/exit 1), `startup_begin` после
  enter_screen. Cleanup: `.done` сразу, `.tmp` >24 ч, `.bad` >30 дней,
  version ≠ 1 → `.unsupported`, битое → `.bad`; валидные не удаляются.
  Тесты: `test_tty_recovery` 8 (roundtrip/CRC/version/lock/order/
  cleanup/symlink), recovery-кейсы `test_tty_app` (debounce, 15 с cap,
  undo-clean, paused/resume, write retry, signals/EOF/suspend, startup
  single/match/diverged/missing, list restore/delete, in-app open,
  encoding/lang/view, menu). Гейт 16.12: Debug **77/77**, strict perf
  **2/2**, DebugAsan tty **12/12** (вкл. test_tty_recovery),
  `fs_policy_tty`/`test_hermetic` зелёные; живая приёмка Terminal.app
  пройдена 16.12 (SIGKILL/SIGTERM/SIGHUP, SIGTSTP через `kill -TSTP` +
  `fg`, закрытие окна Terminal, restore → Save, Not now,
  список/меню, два инстанса); WSL — за автором. В br4 Ctrl+Z — Undo
  (CUA), suspend только внешним SIGTSTP.
  New-файлы recovery — LF; `tty_app.c/h` и `tty_session.c` в репо LF.
  Реализация внесла правки P1 аудита: cleanup→claim, source-claim
  restore/delete, `O_NOFOLLOW`, лимит чтения ≥ signal-снапшота, retry
  после ошибки, `recovered`-хелпер, `eol_policy`/`apply_policy` на
  restore. Остаток: `File → Recovery...` доступен только при открытом
  меню probe (вне меню `rec_avail` может быть устаревшим — не
  используется).

- **Декодер и X10-мышь (24.11):** голый `CSI M` — X10-отчёт, три следующих байта глотаются (`x10_left`); SS3 `ESC O M` (keypad) и параметризованный `CSI … M` текст не трогают. DCS не глотать: `ESC P` — это ещё Alt+Shift+P. Тело DCS-ответа по-прежнему вставляется как текст (запросов, рождающих DCS, br4 не шлёт).
- **Dirty при открытии бинарника — закрыто, причина найдена (24.11):** терминал автора — **PuTTY**, он отвечает на `ENQ` (0x05) своей строкой answerback — `PuTTY`. Старый painter отдавал `ENQ` из файла терминалу; ответ приходил на stdin и вставлялся в документ, а каждая перерисовка снова отправляла ещё видимые `ENQ` — лавина: 243 ответа/1215 байт за 0.44 с (трейс `br4-read.txt` на шаре). `BEL` из файла давал бипы. С фиксом контролов `ENQ` рисуется `^E` и до терминала не доходит; регресс держит фикстура `ControlUnitsNeverReachTheTerminal`. **Живая приёмка CentOS (24.11, автор): писков нет, dirty нет.** **Бипы при открытии бинарника = `BEL` из файла ⇒ запущена сборка до фикса** (пересобрать и `./install.sh`, иначе в PATH остаётся старый `~/.local/bin/br4`); диагностика stdin — `strace_br4.sh` на шаре; полный снимок — `docs/notes/handoff_mac_tty_2026-11-24b.md`.
- **Esc-выход — двойной (mcedit parity, 24.11):** в NONE первый Esc снимает выделение или показывает `press Esc again to quit`; выход/dirty-confirm — второй Esc в течение `TTY_ESC_QUIT_US` (1.5 с). Пара сбрасывается любым другим событием; «пара открыта» — отдельный `esc_wait`, а не `esc_us != 0` (время 0 валидно). Тесты, ждущие выхода, кормят два Esc.
- **sh-скрипты (24.11):** `build.sh [Debug|DebugAsan|Release]` (Debug → `build/`, DebugAsan → `build/DebugAsan/` с `-DBRED4_ASAN=ON`, Release → `build/Release/`, Ninja при наличии, в конце `test_core`; smoke выполняется с `ASAN_OPTIONS=detect_leaks=0`), `clean.sh` (сносит `build/`), `install.sh [PREFIX]` (Release-дерево приоритетнее Debug, default `~/.local`, `cmake --install`). Unix-аналоги `build.bat`; на mac тоже работают.
- **ASan на mac (25.11; канон с 30.11):** `BRED4_ASAN=ON` работает и под clang — третий конфиг `./build.sh DebugAsan` (дерево `build/DebugAsan`, паритет с win `build.bat DebugAsan`), гейт `ctest --test-dir build/DebugAsan -LE perf` (тесты получают `ASAN_OPTIONS=detect_leaks=0` через CMake ENVIRONMENT; LSAN выключен — фикстуры не освобождают пулы by design). Swift-таргеты в Asan-дереве **не создаются** (`if (APPLE AND ... AND NOT BRED4_ASAN)`): инструментированный C-статик не линкуется в не-Asan бандл; Asan-гейт = C+tty набор (47 тестов с 30.11, включая `test_brd_doc_stress` 23 с под Asan). Флаги — генексы `$<COMPILE_LANGUAGE:C,CXX>`/`$<LINK_LANGUAGE:C,CXX>` (не травят swiftc при возврате Swift-таргетов). Старый обход отдельным деревом `build/Asan` с ручными C-флагами больше не нужен. Так поймали use-after-free в undo `REPLACE_BLOCK` (неверное направление обхода). Побочно: чистый конфиг на новом SDK вскрыл латентный `sprintf` под `-Werror` в тестах (заменён на `snprintf`) — чистое дерево обязано собираться.
- **mac Debug-гейт после TTY-аудита (26.12):** `./build.sh Debug` + `ctest --test-dir build -LE perf` — **81/81**; новые `tty_diag`/`tty_signal`, `#if __APPLE__` ветка `copy_xattrs_best_effort` и `test_brd_update` собираются и зелёные. На mac `tty_session_save_as`/commit канонизирует путь через `realpath` (`/var` → `/private/var`) — ожидания путей в тестах сравнивать через `tty_file_canonical`/`realpath`. Тесты с `tty_app_init` обязаны изолировать `BRED4_RECOVERY_DIR` (`test_tty_app`/`test_tty_scan` main): при недоступном `~/.local/state` T7-заметка «recovery disabled» перекрывает статусную строку.
- **TTY raw на mac (26.12):** `cfmakeraw` в macOS оставляет `IGNBRK` (0x1) в `c_iflag`, поэтому `term_raw_enter` (`tty_term.c`) явно сбрасывает/выставляет всю raw-маску, которую проверяет `termios_is_raw`; регресс `TtyTerm.RawModeOnPty` (fork+`posix_openpt`, raw-флаги + восстановление termios, `PENDIN` маскируется). Live-pty смоук `br4` (xterm-256color, ввод/Save/Ctrl+Q, alt-screen/termios/exit 0) — Debug и Release зелёные.
- **mc: F4 открывает vi вместо br4 (24.11):** `use_internal_edit=false` сработал, но `EDITOR` не виден mc — на CentOS login-shell bash читает `.bash_profile`/`.profile`, а не только `.bashrc`; ещё варианты: `br4` нет в PATH у mc или mc запущен до правки (держит старое окружение). `mc_br4_setup.sh` теперь пишет export в оба файла (zsh — `.zshrc`, bash — `.bashrc` + `.bash_profile`/`.profile`), при нужде добавляет `~/.local/bin` в PATH; `check_mc_setup.sh` (read-only) показывает шелл, PATH, `use_internal_edit` с секцией, rc-файлы и что видят свежие `bash -lc`/`bash -ic`. Оба скрипта — в корне дерева и на шаре.
- **mc как лаунчер br4 (24.11):** скрипт `mc_br4_setup.sh` в корне дерева. Ключ — `use_internal_edit=false` в секции **`[Midnight-Commander]`** (не `[Misc]`: та секция про кодепейджи/форматы; в старых сборках имя могло отличаться), значение — `false` (mc так и пишет; `0` тоже читает, но `false` канонично). `export EDITOR=br4` — в rc **текущего шелла** (`$SHELL`: zsh → `~/.zshrc`, bash → `~/.bashrc`, иначе `~/.profile`). Путь ini — `mc -F` → `[User data]` → `Config directory` (fallback `~/.config/mc`, затем `~/.mc`). **mc перезаписывает ini при выходе** — запускать скрипт при закрытом mc, иначе значение откатится. Проверено на mac (mc 4.8.32 Homebrew): ini стал `false`, `.zshrc` получил export; F3 остаётся mcview.
- **Буфер tty (24.11):** копирование публикуется из `env_clip_set` (tty_app.c): store → OSC 52 set → `tty_clip_exec_write` (pbcopy/xclip) — Terminal.app OSC 52 не поддерживает, наружу доносит только exec-тул; покрывает и copy, и cut. Вставка: `tty_keys_paste_flow` — в NONE внутренний store приоритетнее, иначе OSC 52-запрос → 300 мс → `pbpaste`; в PROMPT Ctrl+V вставляет store напрямую (`tty_minibuf_paste`), пустой — обычный флоу. Тесты обязаны ставить стаб `tty_clip_exec_set_backend` глобально (иначе тест дёрнет реальный pbcopy).
- **Раскладка и клавиши (24.11):** приложение видит символ, не физическую клавишу — поэтому (а) подтверждения принимают `н`/`т` наравне с `y`/`n` (`handle_confirm`), (б) Alt-буквы нормализуются ЙЦУКЕН→QWERTY через `tty_key_qwerty_letter` (Alt+Z/F/C/W/O/A работают в русской раскладке), (в) декодер собирает `ESC` + UTF-8 как один TEXT-событие с ALT (`seq_utf8`) — иначе Alt+кириллица разваливалась на ESC и байт. Ctrl-буквы от раскладки не зависят (C0-коды). Новые Alt-биндинги проверять тестами на `ESC`+кириллицу.
- **Terminal.app и Alt-комбинации:** по умолчанию «Use Option as Meta key» ВЫКЛ — Option+Z вставляет `Ω` вместо `ESC z`, то есть все Alt-биндинги tty (wrap, Settings, флаги find-промпта, BLOCK-выделение, прокрутка) не работают. Решение 24.11: автору включить галочку в Terminal → Settings → Profiles → Keyboard (для активного профиля). Код при этом не меняется — биндинги уже поддержаны и покрыты тестами декодера; проверка `cat -v` + Option+Z должна дать `^[z`. Побочный эффект Meta: Option-буквы перестают печатать спецсимволы (например, dead keys на US-раскладке) — для терминального редактора это ожидаемо.
- **Terminal.app не отправляет Ctrl+Home/End и Ctrl+стрелки** (проверено `cat -v`: пусто; macOS забирает Ctrl+стрелки на Spaces/Mission Control), Option-комбинаций на PC-клавиатуре автора нет. Решение 24.11: края документа — только меню Search → Go to Start/End of File (новые клавиши не вводить). Шаг по словам Ctrl+←/→ в такой связке тоже недоступен — не полагаться на него в приёмке.
- **Shift+стрелки в терминалах (24.11):** extend требует `CSI 1;2A..D`; приложение тут ни при чём — это доставка. **PuTTY** (Windows, исходник `windows/window.c` в зеркале `github/putty`): `format_arrow_key(..., shift_state & 2)` передаёт только Ctrl — Shift у стрелок отбрасывается (Ctrl+стрелки он кодирует как `ESC O A..D`, т.е. SS3, а для br4 это голые стрелки; Alt добавляет префиксный `ESC`); `format_small_keypad_key` модификаторов не принимает вовсе (Shift+Home/End/Ins/Del = обычные клавиши), Shift+PgUp/PgDn PuTTY забирает на прокрутку. Итог в PuTTY: нет extend, шага по словам, Alt+скролла и Alt+Shift-блока — выделение только мышью (drag/Shift+клик). **Terminal.app** (`/System/Applications/Utilities/Terminal.app/Contents/Resources/keyMappings.plist`): Shift+←/→ → `ESC[1;2D/C`, Shift+Del → `ESC[3;2~`, а Shift+↑/↓ записей не имеют и приходят **голыми** `ESC[A/B` (проба 24.11: Shift отбрасывается, а не прокручивается). Лечится в Settings → Profiles → Keyboard → «+»: Action `Send Text`, Text `\033[1;2A` (Shift+↑) и `\033[1;2B` (Shift+↓) — поле Send Text пишет управляющие символы восьмеричными escape'ами (ESC = `\033`). Windows Terminal, xterm и iTerm2 модификаторы шлют штатно (у WT Shift+стрелки не заняты: прокрутка — `Ctrl+Shift+↑/↓`).
- **F3/F6 на mac-терминалах не доставляются** (24.11): дубли — `Ctrl+N`/`Ctrl+P` = Find Next/Previous, `Ctrl+W` = Focus Other Pane (без split включает, как F6), плюс View → Focus Other Pane. F3/Shift+F3/F6 оставлены алиасами. Ctrl+Shift+буква в Terminal.app неотличим от Ctrl+буквы — пары через Shift не делать.
- **Поиск tty гейтится пустым документом** (24.11, win parity): ядро `brd_doc_has_text` (`line_count > 1 || line_len(0) > 0`) — общий предикат «есть текст»; Find/Replace/Go to Line/Next/Prev недоступны на пустом (пункты меню плюс guard в `tty_keys_exec_action` с сообщением `document is empty`, включая Ctrl+F/F3/Ctrl+R/Ctrl+G). Win пока использует свой `win_session_has_text` — при правках win-линии перевести на core-хелпер.
- **Оверлеи tty** (24.11): Help → About — модальный бокс (`TTY_MODE_ABOUT`, `tty_settings.c`, версия из `BRED4_APP_VERSION` compile-definition; закрытие Esc/Enter/клик). Settings — `SETTINGS_SEL_COUNT = items + 1`: последняя строка `[ Close ]` выбирается ↑/↓ и закрывает по Enter/Space/клику; Esc и клик вне панели идут через тот же `settings_close` (commit `[tty]`). Новые модальные оверлеи делать по этому образцу (`box_at`, dim-бар, явная кнопка закрытия).
- **Минибуфер tty** (24.11): Tab/Shift+Tab — цикл кандидатов вперёд/назад (первое нажатие без панели — LCP/загрузка), при показанной панели Up/Down двигают выделение и подставляют кандидата, без панели Up/Down — история find/replace; Esc двухступенчатый (панель → диалог). Пока режим модальный (PROMPT/CONFIRM/SETTINGS), меню-бар рисуется `theme.dim` и клики по нему игнорируются — не делать бар «кликабельным» в модальных режимах без отдельного решения.
- **MRU-ключи — абсолютные пути** (24.11): ядро (`brd_mru`) сравнивает пути как строки, поэтому платформа обязана канонизировать их до `brd_mru_touch`. tty делает `realpath` (`mru_canon`/`mru_touch_path`) при open/save и канонизирует+дедуплицирует (`brd_mru_rekey`/`brd_mru_dedupe`) при загрузке mru.ini; относительные записи старых сборок чистятся на старте. Win/mac GUI и так получают абсолютные пути из диалогов. Очистка — File → Open Recent → `Clear List` (последний пункт; `TTY_ACT_MRU_CLEAR` → `tty_session_clear_mru` перезаписывает mru.ini пустым списком; `brd_mru_serialize` с count=0 даёт валидный пустой файл).
- **Policy-скрипты и CMake-политики:** `tests/check_fs_policy*.cmake` запускаются как `cmake -P` и не наследуют версию политик — `IN_LIST` (CMP0057) без явного `cmake_minimum_required` работает только на CMake ≥ 3.31 (у автора на 3.28 `fs_policy` падал). В оба скрипта добавлен `cmake_minimum_required(VERSION 3.28)`; новые policy-скрипты так же обязаны его иметь. CI (`ubuntu-latest`, CMake 3.31) и mac (4.5) эту разницу не ловят.
- **Доставка на CentOS-машину (24.11):** на шаре `bred4-src.tar.gz` (снимок `main`, стабильное имя), `unpack_bred4.sh` (распаковка в `~/bred4-src`, чистит `._*`), а также одиночные `fix-*.patch` + `apply_fix.sh` (применяет все патчи из своего каталога к дереву: `git apply` при наличии git, иначе `patch -p1 -N -s`; идемпотентен). Обновление: патч на существующее дерево + `./build.sh Release`, либо новый архив в новый каталог. `git bundle` не годится (git 1.8 не читает v2/v3); при наличии сети — `git clone https://<PAT>@github.com/Klug76/bred4.git`. Гид — `docs/BUILD_LINUX.md`. **С 24.11 архив собирается `git archive HEAD -- . ':(exclude)archive'`** — только отслеживаемые файлы (прежний tar-снимок вёз мусор `.cache/clangd`, `.zcode/plans`, `tools/__pycache__`); текущий архив (24.11, после Ctrl+T-защёлки): sha256 `52a58328…b61fb550`, 11 492 369 байт, 1064 записи, снимок `main` `e9bdb55`, в нём `tools/probe_keys.{c,sh}`; прежний `2956e810…a5f2f40f` (`ee3b042`, 984 файла) устарел. Патчи (source-only, plain unified diff, только `src/platform/tty/`): `fix-2026-11-24-find-erase.patch`, `fix-2026-11-24-tty-controls.patch`; на дереве из нового архива оба дают skip. `apply_fix.sh` (переписан 24.11, sha256 `3db3c3d7…523ea7d6`) различает `applied` / `already applied` / `DOES NOT APPLY` (строгая обратная проверка; no-git ветка — `patch -p1 -N -s -F0`, без fuzz, иначе дрейф ложно считается наложенным). `._*` рядом с файлами шары — AppleDouble её сервера, не трогать/чистить по необходимости.
- **Живая приёмка tty — CentOS 7.9 (glibc 2.17), машина автора:** CI-бинарник там не запускается, нужна локальная сборка. Код портируем (2.17 хватает), но нужны CMake ≥ 3.28 и gcc ≥ 8 (C17) — база CentOS 7 (gcc 4.8.5, cmake 2.8.12) не годится: devtoolset-8 из vault-репозиториев + CMake pip-колесом. Шара: с mac `/Volumes/netdir/bred4/`, на CentOS — `/netdir/files/bred4/`: `bred4-src.tar.gz` (~11 МБ, git-archive), `unpack_bred4.sh`, `apply_fix.sh` + `fix-*.patch`; удалены архивы d/e и `BUILD_CENTOS7.md`. Прямая распаковка дерева на шару по SMB нежизнеспособна (AppleDouble, ~2 с/файл) — возить только архивом, собирать его с фильтрами macOS-мусора (`--exclude='._*' --exclude='.DS_Store' --exclude='__MACOSX' --exclude='.AppleDouble' --exclude='*.dSYM'` и пр.). **SMB-сервер шары хранит метаданные macOS как AppleDouble**: `._<имя>` создаётся для каждого файла, записанного на шару (и с mac, и при распаковке туда с Linux); в архиве их нет — распаковывать только на локальный диск, чистить `find <dir> -name '._*' -delete`.
- **Установка tty.** С 24.11 в `CMakeLists.txt` есть `install(TARGETS bred4_tty RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})` под `if (NOT WIN32)` (цель называется `bred4_tty`, `br4` — только `OUTPUT_NAME`): `cmake --install build [--prefix "$HOME/.local"]`. GUI-цели в установку не входят; install-правило для `bred4_mac` отложено до стабилизации Release (решение 25.11), для Dock-запуска — симлинк `~/Applications/bred4.app` → `build/bred4.app`; ассетов `br4` не требует, настройки — `${XDG_CONFIG_HOME:-~/.config}/bred4/settings.ini` (общий файл с GUI, tty правит только секцию `[tty]`).
- `-Werror` включён для своего кода: `bred4_warnings_as_errors` добавляет `-Werror` для не-MSVC (MSVC уже имел `/WX`); вендорный `ubench.h` (bench-цели) от проверок освобождён, как и раньше.
- **Правки core-заголовков, читаемых Swift, автоматически пересобирают Swift-.o (28.11)** — раньше правило `Swift_COMPILER__*` трекало только .swift-исходники: C-часть собиралась с новым раскладом структуры, Swift — со старым → layout-mismatch, `SIGTRAP` «Not enough bits…» (21.11, `saved_version/has_saved`). swiftc депфайлы не эмитит, а Ninja-правило CMake их не читает, и `OBJECT_DEPENDS` на .swift-исходниках Swift-эдж не хонорит — план-тайм-инъекции нет. Механика фикса: хук в **`build.sh`** перед `cmake --build` — если любой заголовок `src/core/**`/`src/platform/mac/bridging` (или modulemap) новее штампа `<dir>/.core_headers.stamp`, все `*.swift.o` удаляются **до планирования** Ninja (без гонки с уже запланированными линками; первый вариант с witness-таргетом в CMakeLists уронил `bred4_mac_smoke` — компил-эдж пропущен, линк запланирован, объект удалён посреди сборки). Ограничение: прямой `cmake --build`/`ninja` мимо build.sh остаётся stale-object-подверженным. Проверено: touch заголовка → `dropped N Swift objects` + пересборка, без изменений — инкрементальная.

- **Serena переворачивает EOL**: редактирование LF-файла сереновскими
  инструментами записывает его целиком в CRLF (дифф = весь файл) — 24.11
  так перевернулись 16 tty/tests-файлов и попали в коммиты; нормализованы
  коммитом `629f5f7`. Перед коммитом после правок Serena — контроль
  `git ls-files --eol <файлы>` и `git diff --numstat` на перевороты.
  CRLF-файлы
  (CMakeLists.txt) Serena сохраняет как есть; угадавшая неверно цель —
  `tests/check_fs_policy_tty.cmake` (реально LF).
- **TCC (20.11):** репо лежит в `~/Documents` → первый доступ любого инструмента к дереву даёт разовый промпт «Документы», адресованный ответственному приложению (Terminal/iTerm при своих прогонах ctest, ZCode при агентских; policy-тесты и бенчи читают `src/**`/`assets`). Повтора нет до сброса; если нажато «Не разрешать» — Системные настройки → Файлы и папки, либо `tccutil reset SystemPolicyDocumentsFolder [bundle-id]`. Temp-файлы тестов — в `/tmp`, не защищены. Радикальный фикс — вынос репо из Documents (заденет `.serena/project.yml` и workspace ZCode; не делалось).

- **M9.8 — bundle, иконка, native-меню (выполнено 19.11):** `bred4_mac` собирается как `MACOSX_BUNDLE` → `build/bred4.app` (`Contents/MacOS/bred4`, `Contents/Resources/bred4.icns`); Info.plist — свой шаблон `src/platform/mac/app/Info.plist.in` (`com.bred4.app`, версия из `PROJECT_VERSION` и `BRED4_APP_BUILD`, `LSMinimumSystemVersion` из `CMAKE_OSX_DEPLOYMENT_TARGET` с fallback 14.0, `NSHighResolutionCapable`, `NSPrincipalClass`; **CFBundleName/CFBundleDisplayName — `Bred4`** с 18.12: отображаемое имя в меню/About/Dock, бандл `bred4.app` и exe `Contents/MacOS/bred4` не менялись). Тестовые таргеты и ctest не затронуты. Иконка: master `res/bred4_1024.png` + `res/bred4.icns`, регенерация — `swift tools/make_icon_mac.swift <master.png> <out.icns>` (CoreGraphics рисует 1024, `iconutil` собирает iconset). С 25.11 mac-иконка — только страница с линиями, без красной вкладки с «4» (читалась как бейдж непрочитанных); Win32 `res/ico1.ico` не менялся. После смены `.icns` Dock может держать старую иконку: `lsregister -f <bundle>`, `rm -rf $TMPDIR/../C/com.apple.iconservices`, `killall Dock`; одного `killall Dock` недостаточно. App-меню нативное (About, Settings… ⌘,, Services, Hide/Hide Others/Show All, Quit) и строится в `applicationWillFinishLaunching`; меню Tools удалено. Запуск — `open build/bred4.app --args <file>` (только с разрешения автора); GUI-приёмка 19.11 пройдена (Dock-иконка, About с иконкой/версией, Settings из app-меню, Quit).

- **M9.8b — перф-гейты и tag-сборка (выполнено 19.11):** `tests/test_perf_mac.swift` + `tests/mac_perf.swift` — offscreen-рендер и скрытый view без окон: h-scroll мега-строки, v-scroll, ввод, paste/undo, полный lex-скан. `test_perf_mac` (fast;core) печатает baseline; `test_perf_mac_strict` (LABELS perf, `BRED4_STRICT_TIMING=1`, TIMEOUT 300) проверяет бюджеты — запуск `ctest -L perf --repeat until-pass:3` (в блокирующий гейт не входит). Debug-baseline: hscroll 10.4 мс, vscroll 7.6 мс, typing median 6.0 мс, paste 64 КиБ 13.6 мс, lex 2.35 МБ за 210 мс (10.7 МБ/с). `BRED4_APP_VERSION` = `${PROJECT_VERSION}` (tag-override — `BRED4_APP_VERSION_OVERRIDE`), `BRED4_APP_BUILD` — cache (1), из них Info.plist. `.github/workflows/macos-release.yml` — по тегам `v*` или вручную: Release Ninja, `ctest -LE perf`, `ditto`-zip `bred4-<version>-macos.zip`, upload-artifact; бандл не подписан. Release-проверка 19.11: сборка и ctest 44/44, strict perf 0.45 с; исправлен Release-only дефект `test_render_mac` (side-effect внутри Swift `assert` не вычислялся в `-O`).

- **M9.8c — cell-first при неизвестном счёте клеток (выполнено 19.11):** stale-мега-строка больше не трактуется как «за EOL». `brd_grid_col_of_cell` использует bounded-счётчик + goal-окно и не вызывает unbounded `brd_grid_line_cells`; `UINT32_MAX` — «не разрешено», `line_len` — только при доказанном конце (счётчик или последняя запись окна). В mac `colOfCell`/`colOfCellWrapped` возвращают optional; `setCaretCell` при неизвестном счётчике ставит по byteCol, клетке 0 или окну, при отказе не двигает каретку; `placeCaret`/вертикальная навигация/wrap Home-End (по `start_byte`/`end_byte`)/tooltip/IME-координаты обрабатывают nil. Тесты: `test_brd_grid` (`col_of_cell_mega_line_stays_bounded`, `col_of_cell_stale_mega_line_refuses` — walk-stats без whole-line счёта, stale → `UINT32_MAX`), `test_edit_mac` (`testMegaLineCellFallbacks`: cell 0 → колонка 0, cell 5 → 5, неразрешимая клетка не двигает каретку, byteCol приоритетнее, vspace cell 0 без padding), perf `mega_caret` (0.01 мс). Unbounded fallback `lineCells` оставлен для edit-путей (clipboard/axis/history) — навигация его больше не использует; 20.11 пункт закрыт анализом: пути ограничены кэшем скаляра `cells` (1 проход O(line) на строку×версию) и deriv-эвикцией, деградация до устаревших cells отвергнута (см. handoff 20.11 §6.3). Проверка: Debug 44/44, strict perf, Release 44/44 + strict perf.

- **M9.9 — backlog-полировка 1 (выполнено 19.11):** File → Close идёт по responder chain (`performClose:`, target nil) — `⌘W` закрывает Settings/панель, а не всегда окно документа; dirty-флоу документа не менялся. Save As: аксессуар `NSSavePanel` с popup из `brd_enc_list` и чекбоксом BOM; `MacSession.save(to:encoding:bom:)` принимает override, после записи сессия усыновляет кодировку/BOM/path; UTF-16 принудительно с BOM, cp1251/cp866/koi8-r без BOM; `SaveBomPolicy` (14.12) хранит выбор пользователя, пока чекбокс выключен (UTF-8 on → 866 off → UTF-8 снова on). Autoscroll при протяжке мышью: таймер 0.05 с, вертикально/горизонтально, drag/BLOCK тянется за край viewport; в тестах — `debugAutoscrollStep`/`debugEndDrag`. Тесты: `test_view_mac` (viewport двигается, выделение растягивается, внутри области скролла нет), `test_session_mac` (UTF-16 BOM round-trip, cp1251 байты, сессия усыновляет метаданные). Живая приёмка 19.11: Settings закрывается `⌘W`, панель Save As показывает Encoding/BOM; autoscroll живьём CUA не удержал drag дольше тика — покрыт headless-тестом.

- **M9.10 — IME-долги 1 (выполнено 19.11):** отмена состава откатывает всю composition-группу через history (возвращает текст, выделение и pre-caret из `group_pre`-снимка) и удаляет redo-хвост новым `brd_history_discard_redo`/`brd_doc_discard_redo` — нетто-нулевой undo-записи не остаётся, отменённый состав не redoable. `EditState.replaceText(byteRange:with:)` + маршрутизация `replacementRange` в `EditView.insertText` вне состава: delete + `composeInsert` в одной группе (autocorrect/dictation); `insertText` внутри группы не используется, потому что его newline/Tab-команды закрывают внешнюю группу. Тесты: `test_brd_history` (discard redo), `test_edit_mac` (cancel без записи, с prior edit, поверх выделения; replaceText ASCII/multiline/newline; `setMarkedText(replacing:)` с пустым диапазоном/снапом к кластеру), `test_view_mac` (routing). Клаузулы IME, live dead keys и `selectedRange` внутри состава — backlog; `replacementRange` применяется при старте состава через `setMarkedText(_:replacing:)`.

- **Фикс: RI-флаги и `join_col` (19.11):** стрелка влево залипала на конце флага (`🇯🇵`) в `foo4.txt`: `brd_cluster_cp_joins_left` контекстно-свободен и считает первый RI «присоединяющимся слева», из-за чего `brd_doc_join_col` сдвигал каретку с позиции перед флагом в его конец, а шаг влево возвращал назад. Теперь `join_col` при срабатывании предиката проверяет `brd_doc_snap_col(doc,row,col) == col` (граница кластера) и двигает вперёд только точку ВНУТРИ кластера; для обычного текста поведение прежнее. Тесты: `test_brd_doc::JoinColKeepsFlagClusterBoundary`, `test_edit_mac::testEmojiFlagCaret` (вся emoji-строка foo4 проходит влево до колонки 0 строго монотонно). Crosshair: `View → Crosshair`, по умолчанию off, заливка 5–6 % alpha (едва заметна), состояние persist в `settings.ini` (`crosshair`).

- **Фикс: autoscroll во все стороны (19.11):** работал только вниз/вправо, потому что `EditGeometry.row/cell` клиппят отрицательные координаты в 0 — курсор выше/левее viewport давал `row/cell == v_scroll/h_scroll`, и `dy/dx < 0` не выставлялись. `row`/`cell` получили параметр `clamped`; `performMouseDragged` берёт точку с `clamped: false`, цель drag'а по-прежнему клампится к видимому краю. Тест `test_view_mac::testDragAutoscroll` покрывает вниз, вверх, влево и «внутри области — без скролла».

- **Флейк `cannotResolveTempPath` — решён через CMP0157 NEW (18.11):** `cmake_minimum_required(VERSION 3.28)` оставлял политику CMP0157 в OLD, и CMake склеивал компиляцию и линковку в один вызов `swiftc -emit-executable ... -incremental`; драйвер делал временный `<target>-1.swiftmodule`, а состояние в `.priors` переживало запуски, из-за чего link-step ссылался на незарегистрированный путь. Это объясняет падения при `-j 1` и лечение удалением `.priors`. Теперь перед `project()` стоит `cmake_policy(SET CMP0157 NEW)` (под `if(POLICY ...)`, CMake < 3.29 остаётся на OLD), режим задаётся `CMAKE_Swift_COMPILATION_MODE` (Debug — `incremental`, Release/прочее — `wholemodule`), и CMake генерирует отдельные `swiftc -c ... -incremental -output-file-map` и link-команду без временного модуля. Устаревшие `-incremental/-wmo` в `CMAKE_Swift_FLAGS_*` старых build-каталогов снимаются в CMakeLists. Проверено: все шесть Swift-таргетов в одной сборке, инкрементальная пересборка после правки, fresh out-of-tree build (`/tmp/bred4-fresh-check`), ctest 40/40. Ninja-пул `bred4_swift_link=1` оставлен как страховка. CI `macos-core` Swift-таргетов не собирает.

## Инструменты и окружение машины

- **Serena MCP** (глобально, user scope): uv 0.13.9 → `~/.local/bin/uv|uvx`, Serena 2.1.0 → `/Users/gladiator/.local/bin/serena` (`serena-hooks` рядом). PATH на `~/.local/bin` подключён через `~/.zshrc:6` → `. "$HOME/.local/bin/env"`; сессия терминала, открытая до правки, файл не видит — `source ~/.zshrc` или новая вкладка. Конфиг ZCode MCP: `~/.zcode/cli/config.json` → `mcp.servers.serena` (stdio, `--context=zcode --project-from-cwd`, timeout 60s). Конфиг Serena: `~/.serena/serena_config.yml` (web-дэшборд отключён: `web_dashboard: false`). Статус сервера: Settings → MCP в ZCode; после правки конфига — перезапуск сессии. Для bred4 `.serena/project.yml` есть (gitignored, локальный; язык cpp, `line_ending: crlf`); clangd: `/usr/bin/clangd` есть, LSP-бэкенд для C++ готов.

- **Computer Use (mac, приёмка GUI):** CUA не привязывается к консольному исполняемому файлу без bundle id — AX-дерево читается, но `typeText`/`click` отказывают, window-capture пуст (`has_image: false`). Обход: минимальный .app в temp-каталоге (`Info.plist` с `CFBundleIdentifier` и `CFBundleExecutable`, копия бинаря в `Contents/MacOS`, `open -n App.app --args <file>`). Состояние на 23.12: модификаторные аккорды через CUA работают (`cmd+s`/`cmd+q`, `alt+forwarddelete`, `alt+backspace`, `alt+Right`), координатный клик — только со `strategy: "event"` (auto/a11y и клик по индексу элемента для custom view — no-op, курсор на месте); AX-клики по пунктам меню по-прежнему ненадёжны. Снимки: `screencapture -x -R x,y,w,h` (полный экран и `-l <window_id>` падают, регион работает); CUA-скриншот окна ресемплит пиксели (сдвиг до ~0.13 px), для пиксельных замеров — `screencapture`.

- **Serena и CRLF:** Serena пишет файлы настроенным `line_ending` (глобально `native` → на mac LF, что переворачивало CRLF-файлы репо целиком; upstream-issue oraios/serena#2288 — режим уже существует, создан по ошибке). С 20.11 в bred4 `.serena/project.yml` выставлен `line_ending: crlf`; значения lf/crlf/native, режима «сохранять как в файле» нет, а репо смешанный — LF-файлы, отредактированные Serena, перевернутся в CRLF. Настройка читается при активации проекта — действует с новой сессии Serena (перезапуск ZCode 20.11); в живой сессии со старым конфигом после правок проверять `git diff --numstat` и возвращать окончания скриптом (практика — `memo/log-macos.md`, 20.11).

- **Karabiner-Elements 16.3.0** (установлен и работает): переключение EN/RU по Ctrl+Shift — правило (8 манипуляторов, `select_input_source` по `input_source_id`) вживлено в `~/.config/karabiner/karabiner.json`; копия для GUI-импорта: `assets/complex_modifications/ctrl-shift-layout.json`. Нюанс: срабатывает при отпускании второй нажатой клавиши первой. Виртуальная клавиатура — `virtual_hid_keyboard.keyboard_type_v2: ansi` (23.11 исправлено с `iso`: через неё идут все нажатия, ISO давал §/± на клавише слева от «1» в EN — ISO-вариант ABC; физика ANSI, тип по устройствам в `/Library/Preferences/com.apple.keyboardtype.plist`, 40=ANSI/41=ISO/42=JIS). Диагностика: `/var/log/karabiner/core_service.log`, CLI `/Library/Application Support/org.pqrs/Karabiner-Elements/bin/karabiner_cli` (`--list-connected-devices`, `--lint-complex-modifications`). Имена клавиш Karabiner: пробел = `spacebar`.

- **CMake 4.5.0**: официальный universal-бинарь в `~/.local/opt/CMake.app` (релизный tar.gz в `~/.zcode/tmp/cmake-dl/`, SHA-256 сверен с `cmake-4.5.0-SHA-256.txt`), симлинки `cmake` и `ctest` → `~/.local/bin`; рядом `ninja` 1.13.2 (релизный zip ninja-build, официальных checksums у релиза нет — HTTPS GitHub + смоук-запуск). brew не использован (macOS 14 без бутылок → сборка из исходников). В неинтерактивных shell агента — полный путь. Mac-сборка ядра и Swift-таргеты — только генератором Ninja.

- **Swift-тулчейн**: **Xcode 27.2** (Build 27B52, `xcode-select` → `/Applications/Xcode.app`) и Swift **6.4.2** (`swiftc` из CLT, target `arm64-apple-macosx27.2.0`); macOS **27.2.1**.

- **gh (GitHub CLI) 2.104.0**: бинарный install в `~/.local/bin/gh` (brew не использован — на macOS 14 без бутылок тянет сборку из исходников, прецедент uv; релизный zip в `~/.zcode/tmp/gh-dl/`, SHA-256 сверен с официальными checksums). Авторизован: аккаунт Klug76, HTTPS, токен в keyring (scopes: repo, workflow, gist, read:org). В интерактивном терминале — `gh`; в неинтерактивных shell агента — полный путь.
- **Unified log на этой машине:** в zsh `log` — встроенная math-функция (падает с «too many arguments»), системный лог читать только `/usr/bin/log show|stream`. `MacLog` пишет в subsystem `com.bred4.app`: чистое закрытие сессии — `.notice` (info-записи не переживают процесс), утечка пула — `.fault`; OOM — `.fault` + stderr.

- **Свежее переклонирование в занятый каталог**: `git clone` требует пустой каталог — вынести в `~/.zcode/tmp/bred4-keep/` незакоммиченное, при необходимости очистить каталог, клонировать, вернуть. Для уже склонированного репо вместо переклонирования: `git fetch` + `git reset --hard origin/main` + `git clean -fd` (сносит незакоммиченное — осторожно). Корневой `memo.md` версионируется — при очистке не удалять, вернётся с клоном.

- **Git-процесс (пожелание пользователя):** коммиты пушить в origin сразу после создания, в ответах не предлагать и не обсуждать push; сообщения коммитов — на английском (AGENTS.md). Identity: `user.name` = `user.email` = `oleg.bulychov@gmail.com` (глобально на Mac — как в истории репо с Windows).

- **mac GUI — линия M9 на общем ядре правки (срез T5.3, 26.11):** весь
  mac-код живёт в `src/platform/mac/` (`app/`, `edit/`, `render/`, `io/`,
  `bridging/`, `smoke/`), Windows-файлы не трогаются; стек — Swift + AppKit
  + CoreText, рендер без C-vtable (`RowSource`/`RowPainter` поверх
  `brd_grid`/`brd_lex`), бандл `bred4_mac`, тесты `test_*_mac`. Планы:
  `plan_macos_ui_2026-11-18.md` (M9), `plan_macos_t5_3_2026-11-25.md`
  (перевод на `BrdEditState`, срезы M0–M8).

- **Печать M8.5 mac (03.12; S5-партия 08.12):** `print/` — `PrintJob`
  (один общий `BrdPrintSnapshot` на job, layout'ы-per-geometry, LRU(3)
  по `BrdPrintGeom` с освежением хитов, main-thread only), `PrintView`
  (imageable-страйпы,
  `knowsPageRange`/`rectForPage`/`draw`), `PrintController`
  (operation-first, `operation.printInfo`, async sheet, Page Setup на
  app-owned `NSPrintInfo`), `PrintAccessoryController` (B&W/Page
  numbers/margins, KVO). `CoreTextGrid` общий с экраном; `mac_vmem` — production
  VMemOps. Панель: File → Page Setup… (⇧⌘P)/Print… (⌘P), preview,
  system Color не перекрашивает наш контент; диапазон 99–99 даёт
  модальный alert AppKit (в автотест не включать). PDFKit вставляет
  пробел между CJK-кластерами (per-cluster draw) — тест сравнивает без
  пробелов. GUI-приёмка 03.12 на `print_wrap_pages.txt`: 10 страниц,
  landscape, range 2–2 → 1 лист/`2 / 10`, `flo exit: 0`. N-up 2 All →
  5 листов, range 2–3 → 1, footer абсолютный; Page Setup 150 % меняет
  preview, но **не PDF** (100/150 дали одинаковые координаты, разница
  только CreationDate); Scale to Fit B5 499×709 — текст и footer
  извлекаются `pdftotext`/PDFKit (Q5 закрыт). Полный PDF 37 страниц
  (2000 строк) в Debug — 643 мс, 17.4 мс/страница (`testFullPDFBaseline`);
  F4-группировка run не требуется. С открытой sheet Quit/red-close
  игнорируются, File New/Open/Reload/Save/Save As/Page Setup/Print
  disabled (`validateMenuItem` + `printController.isActive`); Cancel →
  `done success=false`, повторный Print работает, `flo exit: 0`.
  **Остаток M8.5 закрыт 07.12 (кроме реального принтера):** тёмная тема —
  панель тёмная, превью/PDF остаются белой бумагой; Split — печать из
  второй панели даёт те же 10 страниц; lifecycle — Quit при открытой sheet
  игнорируется, File New/Open/Reload/Save/Save As/Page Setup/Print/Close
  disabled (Close All остаётся живым), после Cancel всё возвращается,
  `flo exit: 0 live blocks, 0 bytes`. Остался физический принтер (Q10).

- **Печать S5 (08.12):** main-thread контракт — `precondition(
  Thread.isMainThread)` в `PrintJob.update/destroy`, `PrintView.sync`,
  `PrintController`, sheet идёт с `canSpawnSeparateThread=false`.
  `abort()` (quit / install / closeSession) освобождает job и флаг
  занятости; поздний `didRun` сверяет операцию по идентичности, `deinit`
  контроллера — запасной владелец. **`NSPrintOperation` не имеет API
  отмены** (AppKit владеет sheet): после abort view отказывает в draw
  (`sync` → false). Политика «снапшот по открытию» (Т16/ARCH §13) — только
  лог, сравнения версий нет. Геометрия в диагностике считается с
  `job.tabSize`. Spans страницы кэшируются в `PrintJob.pageSpans` (один
  кэш на текущий layout, сбрасывается при смене layout; панель превью
  перерисовывает ту же страницу), `PrintPainter.PageContext` получает их
  готовыми — хит ~0.1 µs против ~8 µs прямого `brd_print_page_spans`
  (Debug, 120 строк). Тесты: `testSnapshotApi`, `testJobSharesSnapshot`,
  `testJobLRURefresh`, `testSpansCache`. Живая приёмка 08.12 (18 pt, `Dummy_PDF_Printer`):
  панель 10 стр.; range 2–2 → PDF 1 лист A4, footer `2 / 10`; Page Setup
  Landscape → 842×595, footer `1 / 10`; Cancel → повторный Print; тёмная
  тема — панель тёмная, превью/PDF белая бумага; Split — печать из второй
  панели те же 10 стр.; `flo exit: 0 live blocks, 0 bytes`. При открытии
  панели AppKit даёт второй `operation.printInfo` с чуть другим imageable
  (лог `relayout 72x25` → `74x25`) — лишний relayout по геометрии,
  пагинация та же.

- **Поля печати mac (15.12):** те же ключи `[print]
  print_margin_x_mm/print_margin_y_mm` (0..50, default 20/15) и общий
  `brd_print_margins_fit`; `PrintPageGeometry` хранит `insetX/insetY` и
  `textW/textH` (пагинация по текстовой области, `imgW/imgH` остаются
  полным imageable), `PrintPainter` сдвигает тело и футер, слишком
  широкий футер не рисуется (лог один раз на job). `NSPrintInfo` margins
  остаются 0 — поля врезаются в imageable. Поля L/R/T/B в
  `PrintAccessoryController` (ввод обновляет job/settings сразу,
  пересборка превью по Enter/kill focus, Return не запускает печать) и в
  Settings; при Page Setup scale ≠ 100% поля масштабируются вместе с
  контентом. Accessory с 16.12 — два ряда, по `NSStackView` на ряд с
  `alignment = .firstBaseline` и `spacing = 6`: чекбоксы сверху, Margins
  отдельной строкой; поля шириной 34 pt. Высота view = контент (48 pt)
  + 36 pt слака (`foldSlack`): AppKit строит высоту листа от view
  (view 48 → лист 493, view 86 → 530), но секция accessory обрезает
  ~29 pt над нижней кромкой view на первом лэйауте — без слака Margins
  открывается под фолдом (лист 495) и сам лист не дорастает (до правки
  помогал только ручной раздвиг до 530). Слак держит оба ряда выше фолда,
  лист сразу открывается 780×530. AX-рамки у обрезанного контента
  существуют, видимость доказывает только пиксель-скрин.
  Лейбл рисует текст от верха ячейки, bezel-поле ниже, поэтому только
  baseline-выравнивание держит подписи на линии текста полей (ручные
  frame'ы давали +4 pt и резали ':' в «Margins (mm):»). Тесты: `testMarginsParse`, `testGeometryWithMargins`,
  `testMarginsClamp`, `testJobLRUInsets`, `testPageCountGrowsWithMargins`,
  `testPainterMargins`, `testFooterSkip`, `testViewContractMargins`,
  `test_print_accessory_mac`,
  `testSettingsPrint`. План/аудит —
  `docs/notes/{plan,audit_plan}_print_margins_mac_2026-12-15.md`; живая
  приёмка 15.12: 40/30 и 0/0 совпали с imageable + заданное, «ввёл и
  сразу PDF» дал 30/25, `flo exit: 0`; остался физический Win7 (Q10).

- **Painter на core-хелперах строк (07.12):** `PrintPainter` собирает
  ряд `brd_print_row_clusters`, стиль берёт из `BrdDisplayCluster.style`;
  собственный `applyStyles` и прямой `brd_glyphs_build` удалены, бридж
  `bred4core.h` включает `core/brd_print_row.h` (план/аудит —
  `docs/notes/{plan,audit_plan}_print_mac_row_helpers_2026-12-07.md`).
  Новый кейс `testWrappedRowSpans` (20 колонок, блок-комментарий через
  continuation-row) держит line-scoping и срез; гейт Debug 64/64 +
  strict perf, Asan 52/52. Живьём: A4 PDF 10 стр. (txt) и 3 стр. (C),
  цветных пикселей 48 850 из 60 850 чернильных, ч-б — 0 хроматических.

- **E24-1 — page-local кэш формы кластера (14.12):**
  `CoreTextGrid.UnitShape` (глифы/advances/runs) + `UnitShapeCache`
  (ключ `ShapeKey { ObjectIdentifier(font); [UniChar] }`, cap 8192,
  закрывается при переполнении); `drawClusters`/`drawUnit` принимают
  `cache: …? = nil`, `PrintPainter.drawPage(ctx:context:)` создаёт кэш на
  страницу, внутренний overload — `cache: nil` для parity/A-B. Fallback-
  кластеры (CTRun-шрифт ≠ базовому по `CFEqual`) не кэшируются: удержание
  per-line `CTFont` дороже повторного шейпинга; экранный `RowPainter` —
  `nil`-путь. Замеры Debug: `print_page` 5.1–5.2 мс против 13.6–13.8 без
  кэша (**2.6×**), `print_page_prose` 7.9 против 21.3–21.6 (**2.7×**),
  production PDF 9.1 мс/стр против 15.7 в базе аудита (~1.7×), CJK/all-
  unique 10.5 против 10.2 (**0.97×**, нейтрально; без per-page warm-up
  первый рисунок платит разрешение fallback-шрифтов). Экран:
  `render_hscroll` 10.1–10.8 (база 10.45), `render_vscroll` 22.8–23.5
  (база 22.4) — шум. Тесты: `ShapeCacheHitsAndCap`,
  `ShapeCacheFallbackBypass`, `ShapeCacheIntegration`,
  `PainterCacheParity` (побайтовое совпадение unicode/styled с nil-кэшем);
  strict — ratio `cached ≤ 0.75 × uncached` + бюджеты 12/30/100 мс.
  План/аудит — `docs/notes/{plan,audit_plan}_e24_1_print_shape_cache_2026-12-14.md`.

- **E24-2 — батчинг `CTFontDrawGlyphs` (14.12):**
  `CoreTextGrid.GlyphBatch` (internal, page-local) копит глифы/позиции
  в переиспользуемых массивах; позиции — формула `drawShape` по всему
  `UnitShape`, срезы позиций по тем же индексам на каждый run;
  `ObjectIdentifier` + `CFEqual` для шрифтов, пустой `flush` — no-op.
  `drawClusters`/`drawUnit` — `batch: GlyphBatch? = nil` (смена style
  флашит до `setFillColor`); `nil`-путь `RowPainter` не изменён.
  `PrintPainter`: 2-арг и 3-арг (`cache:`) создают свежий batch; 4-арг
  `drawPage(ctx:context:cache:batch:)` с `nil` — legacy для A/B; финальный
  flush после строк до `drawFooter`. Тесты: `GlyphBatchParity` (матрица
  cache × batch, unicode/ZWJ GB11/styled/rows-footer), `GlyphBatchSplits`
  (mono 1 вызов/10 глифов, styled 16 глифов, GB11 glyphCount>1,
  синтетические сегменты стиля 2 вызова, пустой flush), `GlyphBatchMultiRun`
  (двух-рунный `UnitShape`), `GlyphBatchPDFExtraction` (PDFKit-строка
  идентична, пробелы сохранены). Замеры Debug: `print_page` batched 3.52
  против legacy 5.38 мс (1.53×, paired 0.66), cached/uncached 3.46/11.62
  (3.36×); `print_page_prose` 5.23/8.28 (1.58×); `print_page_cjk` 9.19/10.82
  (1.18×); `print_page_pdf` 5.70/19.61 (3.44×, paired 0.29); production
  `testFullPDFBaseline` 3.9 мс/стр (146.0 мс/37) против 9.4–12.4; `sample`
  PDF `CTFontDrawGlyphs` 12/71 (~17 %) против 213/311 (~68 %). Strict:
  bitmap `paired ≤ 0.90`, PDF `paired ≤ 0.85`; кэш ratio 0.75 и бюджеты
  12/30/100 сохранены. Гейт: Debug, ctest 76/76, strict perf 2/2.
  Живая приёмка 14.12 (NSPrintPanel → PDF, `Dummy_PDF_Printer`):
  `print_wrap_pages.txt` 10 стр. A4 (footer `1 / 10`…`10 / 10`, маркеры
  A/B), `mixed.c` 1 стр. с syntax colors (кириллица/CJK/ZWJ-emoji,
  визуально чисто), оба `print: done success=true`, после Quit
  `flo exit: 0 live blocks, 0 bytes`.
  План/аудит — `docs/notes/{plan,audit_plan}_e24_2_print_draw_batch_2026-12-14.md`.
  Release под Swift 6.4.2 (21.12): заполнение `scratch` переведено на
  `withUnsafeMutableBufferPointer` — прямой `scratch[index] = …` в цикле ронял
  `swiftc -O -wmo` на SIL verification (`read-only scope invalidated by a local
  write`, `CoreTextGrid.GlyphBatch`), валил всю Release-сборку Swift-целей.

- **Оболочка EditState.** `EditState` (`edit/EditState.swift`) — оболочка
  над `BrdEditState`: владеет заимствованным `BrdDoc`, env-трамплинами
  (`on_caret`, `on_doc_note`, `clip_get/clip_set`), clipboard-бэкендом,
  viewport-полями и виртуальными часами. Вся правка (каретка/выделение/
  скролл/wrap/undo/find/persist/BLOCK/clipboard) — в core; расширения —
  `+Movement`, `+Editing`, `+Clipboard`, `+Block`, `+History`, `+Persist`,
  `+Composition`, `FindController`. `setCaretCell` — мост над core
  `brd_edit_set_caret_cell` (30.11: отказ на неразрешимой клетке переехал
  в core, контракт «unknown ≠ EOL»); хвосты T5.4 закрыты все: clipboard
  — core `brd_clip` (30.11), Asan — `BRED4_ASAN` под clang (30.11).

- **Ядро правки после C1 (07.12):** `brd_edit_state.c` больше нет.
  Публичный `brd_edit_state.h` + `brd_edit_state_internal.h` (общие
  хелперы и `EsTxn`); TU: `brd_edit_core.c` (txn/typing/deletes/commands/
  lifecycle), `brd_edit_move.c` (helpers/caret/scroll/reveal/movement),
  `brd_edit_wrap.c`, `brd_edit_block.c`, `brd_edit_clip.c`
  (clipboard+paste), `brd_edit_find.c`, `brd_edit_persist.c`. Хелпер,
  выходящий за пределы TU, обязан иметь префикс `es_`: Win32-слой
  (`win_edit_view.c`) определяет глобальные `wrap_on`,
  `edit_cell_of_col`, `scroll_to_rows/cells`, `col_of_cell`,
  `clamp_scroll`, `ensure_caret_visible`, `wrap_caret_cell/visual`,
  `sel_snap_of` и линкуется в тот же `bred4.exe` — без префикса
  duplicate symbol, который mac-гейт не видит. Переносы сверены
  byte-identical; Debug 64/64, DebugAsan 52/52 (07.12, после C1–D3).

- **Swift↔C импорт:** opaque typedef (`FloPool`) → `OpaquePointer`;
  `BrdDoc`/`BrdFile` — нормальные типы; C-enum (`BrdEncHint`) — глобальные
  константы; expression-макросы (`BRD_MAX_FILE_SIZE`) не импортируются
  (Swift-дубли); `CTRunGetFont` недоступен — шрифт из атрибутов;
  `CGContextShowGlyphs` игнорирует размер CTFont — `CTFontDrawGlyphs`;
  владение `raw_buf` в `brd_file_from_mem*` переходит файлу и на отказе;
  хвостовой EOL → trailing empty line; `max_cells` после prime — верхняя
  оценка.

- **Швы и monkey:** `EditView+Debug.swift` — `mac_edit_debug_*` (фокус без
  окна, `debugAdvanceMs` = виртуальные scan/blink/seal, клавиши без
  NSEvent, клики/драг/колесо/зум, stream/BLOCK/каретка, wrap/vspace,
  fake-clipboard `debugInstallClipboard`); тесты идут без
  NSApplication/окна. `test_monkey_mac` — оп-стрим base/block/split с
  инвариантами кластерных границ и undo-to-file. `test_hermetic` запрещает
  в тестах `NSPasteboard`/`NSApp.`/desktop-фокус.

- **IME/composition:** `EditView` — `NSTextInputClient`; marked text —
  реальный текст документа в одной undo-группе (`EditState+Composition`:
  `setMarkedText/commitMarkedText/unmarkText/cancelMarkedText`,
  низкоуровневые `brd_doc_*`, т.к. core-команды закрывают внешнюю группу;
  виртуальный паддинг входит в marked-диапазон). Координаты протокола —
  байтовые смещения документа с anchor-кэшем; `keyDown`: F8 и
  Command/Control раньше IME, Esc отменяет состав или снимает выделение;
  `⌥Delete`/`⌥Fn+Delete` — слово; `NSTextInputContext` активируется в
  `becomeFirstResponder`/деактивируется в `resignFirstResponder`,
  `invalidateCharacterCoordinates` после команды. Рендер: `PaintRow.cellBase`
  (wrap-продолжения не сдвигаются на `start_cell`), `markedCell0/1` +
  подчёркивание. `replacementRange` применяется: вне состава —
  `replaceText`, при старте состава — `setMarkedText(_:replacing:)`
  (клампы, снап к границе кластера, удаление внутри группы); пустой
  диапазон стартует состав в своей позиции. Потеря key окна редактора —
  `discardComposition()` (`inputContext.discardMarkedText` + unmark), но
  только когда key забрала наша панель Find (`NSApp.keyWindow ===
  findPanel`); окно кандидатов IME — другой процесс, его key состав не
  трогает (иначе кандидаты закрываются, Return уходит в редактор).
  periodic recovery снимает снапшот без commit'а состава, background/
  sessionEnd коммитят и закрывают input-сессию; find/replace-действия
  (`runFind`/`replaceAction`/`replaceAllAction`) коммитят состав до
  работы. `substring` отдаёт EOL и
  пустые строки байт-в-байт (частичные CRLF), escape-байты и UTF-16-
  координаты протокола остаются приближением. Известное: клаузулы IME не
  подсвечиваются; `selectedRange` внутри состава не рендерится;
  wrap-нота composition/replace — `brd_edit_wrap_note`.
  Живая приёмка 14.12 (Kotoeri Hiragana через TIS, восстановлено):
  окно кандидатов после `firstRect` — у строки 1 под строкой, у строки 25
  рядом с ней (вертикальное зеркалирование не воспроизводится).

- **Язык и диагностика:** `MacSession` владеет политикой: `brd_lang_detect`
  (путь + 16 строк/4096 байт, binary→NONE), master
  `syntax`/`diagnostics`/`diag_tips`, per-extension `syntax.<ext>` (0=Off,
  >0=BrdLang) и `diag.<ext>` (0=default/1=on/2=off); ext-ключи санируются
  (`safeExtension`: control/`=` → `_`, пустое → `untitled`), при загрузке
  пустой/невалидный суффикс дропается (14.12), `brd_lex_attach` +
  `brd_diag_attach_limit` (JSON strict/jsonc/jsonl, CSV-диалекты, лимит
  100), Save As пересчитывает язык. F8/⇧F8 → `brd_edit_cmd`
  `NEXT/PREV_ERROR` (select+reveal+finish); `goToDiagnostic` возвращает
  Bool. Зигзаги/гуттер/`N err`/tooltip — платформа; scan-таймер 15 мс
  (`brd_lex_pin_rows`, `brd_lex_scan_to`, `brd_lex_republish_rows`,
  `brd_diag_scan_step`), lex-chunk адаптивный 4..64 КиБ, repair вытесненных
  tier-A строк (`lexVisibleMissing`). Пины — owner-слоты с LRU-вытеснением
  (`seq`; >4 живых owner'ов теряет самый старый, 14.12); `a_oom` от отказа
  `a_buf_ensure` ретраится на следующей правке (`a_oom_retry`), cap/stack —
  latch; шов `brd_lex_debug_fail_a_buf` (debug-only, no-op в Release).
  **WARN-диагностики (22.12):** `RowPainter.Theme.warn` (light #BF8803,
  dark #CCA700), `DiagMark.severity`/`PaintRow.diagSeverity` (error
  приоритетнее), warning-зигзаг вычитает error-интервалы клеток,
  бейдж gutter красный/жёлтый по severity всей логической строки,
  статус `N err`/`M warn` через `MacSession.diagCounts` (`brd_diag_counts`,
  `diagCount` остаётся общим для меню/F8), tooltip предпочитает error.

- **Хром/статус:** гуттер с номерами (ширина = `(digits + 2) × digitW`
  + 1 px правило, `digits` = разряды `line_count` + 1 резервная цифра;
  паддинг — одна клетка с каждой стороны; по умолчанию ВКЛ), невидимые
  (`win_edit_glyphs_build`), crosshair, зум 6..72 pt, темы light/dark,
  статус-бар из 5 частей (`Ln/Col` через `brd_grid_char_col`,
  `U+XXXX`/`byte 0xNN`, кодировка+BOM, EOL/Mixed, `×N`/`bin`) с AX-value.
  Настройки — `SettingsStore` (`settings.ini` v1 через `brd_ini_*`:
  line_numbers/invisibles/crosshair/highlight_brackets/font_pt/theme/wrap/indent).
  View-тоглы invisibles/crosshair читают активную панель (fallback
  `session.state`) и применяются ко всем панелям (14.12). Окно Settings
  (22.12) получило display-чекбоксы Line Numbers / Word Wrap / Show
  Invisibles (высота 460): `displayChanged` пишет те же поля store и зовёт
  `onChange` → `settingsChanged` разносит их по всем панелям через
  `EditView.applyDisplay(lineNumbers:wrap:invisibles:)`; View-тоглы зовут
  `settingsWindow?.syncViewToggles()` для обратной синхронизации
  чекбоксов.

- **SettingsStore merge (15.12):** `update` считает field-level
  `SettingsPatch` (скаляры + set/remove для vspace/syntax/diag по
  расширениям) и `save` делает read-merge-write под
  `settings.ini.lock` (`flock`, ожидание 250 мс), atomic replace; чужие
  поля другого инстанса сохраняются, «последняя правка поля» побеждает.
  Lock/write failure оставляет патч в `pending` до следующего успешного
  save; no-op update не переписывает файл. Тесты —
  `testSettingsMerge` в `test_session_mac`: два stale-инстанса,
  margins/theme/font, словари, удаление, no-op, lock-unavailable + flush.
  Незнакомые секции/ключи по-прежнему не сохраняются: writer пишет только
  известные mac-секции (форматы не стабильны).

- **Файловый контур:** `MacSession` — владелец `pool → file → doc`, пути,
  кодировки/BOM/EOL, saved-маркера (`brd_doc_mark_saved` только после
  успешной записи) и `exitReport` пула; `EditView` заимствует сессию
  (`attach`/`detachSession`), `AppController` владеет сессией/меню/
  диалогами. File-меню: New ⌘N, Open ⌘O, Open Recent, **Reload** (текущая
  кодировка), **Reload As ▸** (Auto-detect + `brd_enc_list`), Save ⌘S,
  Save As ⇧⌘S, Copy Full Path (30.11, win parity: путь документа в
  NSPasteboard, серый без пути), Close ⌘W; dirty-флоу Save/Cancel/Don’t
  Save, `closeConfirmed` от двойного вопроса. Сохранение —
  `brd_doc_serialize` (кодировка/BOM файла, `BRD_EOL_NONE`), затем
  `FileWriter` (POSIX temp+rename в каталоге цели, `fchmod` по mode цели
  без setuid/setgid, fsync файла и каталога, `realpath` для симлинка,
  xattr best-effort; ACL/владелец/hardlink не переносятся), статистика
  замен алертом. Перед записью `MacSession.saveChecked` сверяет текущий
  stat с baseline, если `target` — тот же файл (строка или `stat`
  dev+ino через `MacFileStat.sameFile`: case-вариант, симлинк, хардлинк;
  `overwrite` пропускает), и
  бросает `MacSaveConflict.changed/.removed`; `AppController` показывает
  Cancel/Reload from Disk/Save Over или Cancel/Save Over, Reload
  прерывает save и оставляет окно открытым (win-паритет).
  заголовок — имя/Untitled, `representedURL`, `isDocumentEdited`. MRU —
  `MruStore` (`~/Library/Application Support/Bred4/mru.ini`, `brd_mru_*`,
  Open Recent, touch на open/save); с 30.11 пункты Recent подписаны
  `PathBrief.brief(path, 65)` (win-правила с `…/`: корень + хвост целыми
  компонентами до 60%, лист целиком, конец листа при переполнении; бюджет
  в Character'ах), `toolTip` — полный путь, alert открытия тоже с brief;
  тест `testSessionMac.testPathBrief`. Меню-parity 30.11: Edit →
  Convert Indentation ▸ To Spaces/To Tabs + Trim Trailing Whitespace
  (core `BRD_EDIT_CMD_*`, серые по `brd_doc_has_text`) и Next/Previous
  Undecodable Byte (серые по `session.escapeCount`, иначе beep).
  **Disk state (30.11):** `MacFileStat` (`FileState.swift`: state
  ok/missing/inaccessible, size, mtime sec/nsec) снимается с того же
  `FileHandle`/`fstat`, которым прочитаны байты (`DocLoader.load`, один
  retry при разъехавшихся size/mtime); baseline живёт в `MacSession.disk`
  и обновляется после save. **Reload:** новая сессия на тот же путь
  (create-before-close), undo сбрасывается; каждая панель снимает
  `brd_edit_capture_reload` и восстанавливает `brd_edit_restore_reload`
  с floor-viewport (`wrapViewport`, как win `win_edit_wrap_viewport`), без
  `finishCaret` — неактивная панель не reveal'ит каретку; активная панель
  сохраняется. **Активация:** `windowDidBecomeKey` +
  `applicationDidBecomeActive` → `MacDiskPolicy` (чистый файл — auto
  reload, dirty — Reload/Discard vs Keep Changes; missing — alert без
  Reload; inaccessible — тихо); `lastDiskNotice` (stat-снимок) не даёт
  спросить дважды, `diskCheckInProgress` + `modalWindow` гасят
  реентерабельность. **Recent encoding:** `MruStore.encoding(for:)`
  возвращает последнюю кодировку пути, `openRecent` открывает через
  `_force` (невалидная/AUTO/−1 → auto); mojibake при внешней
  перекодировке — осознанный win-паритет. `MacLog.event` — notice в
  unified log + stderr для reload/конфликтов/фактической кодировки.
  `fs_policy_mac`: чтение — `DocLoader.swift`, stat — `FileState.swift`
  (и `FileWriter.swift` для mode/realpath), запись — `MacSession.swift`
  (и `FileWriter.swift`), панели — `AppController.swift`, app state —
  `MruStore.swift`/`SettingsStore.swift`/`RecoveryStore.swift`;
  read-токены включают `resourceValues(` (14.12).
  Файловые ошибки (27.11): `MacSession.openChecked`/`saveChecked` отдают
  `NSError` наверх (`open`/`save` — совместимые обёртки), `AppController`
  показывает причину через `FileErrors.reason`; маппер `FileErrors.swift` —
  единственное место NSError→`BrdFileErrorKind` (underlying POSIX errno →
  NSCocoaErrorDomain → OTHER; направление read/write влияет только на
  EIO/unknown-фолбэки), тексты причин повторяют win-тосты
  (`win_file_io.c`), unknown → `system error <N>`; `ELOOP` → `BAD_NAME`
  (dangling symlink на save); `openRecent` забывает запись только для
  gone-класса (`FileErrors.isGone`/`MacRecentPolicy`: NOT_FOUND,
  PATH_NOT_FOUND), сеть/доступ/устройство путь сохраняют (14.12); alert: lead не меняется
  (`Could not open “name”.`), причина — в `informativeText`;
  `localizedDescription` не использовать (локализация ОС). Литерал 641
  вместо `NSFileWriteNoSuchFileError` — константа не импортируется в Swift.

- **DnD файла в окно (15.12, включая мульти-drop и P3-хвост):** contentView
  окна — `FileDropView` (`registerForDraggedTypes([.fileURL])`, `onDrop`,
  `canAcceptDrop`); drop идёт через `AppController.handleDrop`
  (`install`/recovery/dirty-промпт/MRU/заголовок/панели). `FileDropPolicy`
  классифицирует файлы и папки: папки пропускаются с notice («folder
  skipped»), файлы — N=1 в текущем окне, N=2–3 в новых окнах (пустое
  NoName забирает первый, MRU `touchBatch`), N≥4 — sheet `DropListSheet`
  (чекбоксы, cap 32, warning при ≥16, Select All/Cmd+A), N>512 — отказ;
  same-file (`MacFileStat.sameFile`) → алерт/`reloadDocument`; файл,
  открытый в другом окне, активирует owner без дубля. Drop при
  печати/модалке/без сессии игнорируется; `numberOfValidItemsForDrop`
  ставится только для 1...512 (без «0 items»). Drop-дети спавнятся с
  `activates=false` и `orderFront`; после Cmd+Tab клавиатура сразу в
  редакторе (проверено 15.12). Лог `drop:`/`open dropped:` (notice).
  Тесты `FileDropView`/`FileDropPolicy`/`DropBatchPolicy`/`DropListSheet`
  в `test_view_mac`/`test_session_mac`; CMake и `fs_policy_mac` owners
  обновлены. Живая приёмка 15.12: фаза 1 (same-file/folder), фаза 2
  (N=2 окна, sheet, MRU, Cmd+A), P3-хвост (4 файла → sheet + Cmd+Tab в
  drop-ребёнка).

- **Recovery и неблокирующий end session (30.11).** `RecoveryStore.swift` —
  контейнер `rec-<pid>-<unix>.brd` в `Application Support/Bred4/Recovery`
  (override `BRED4_RECOVERY_DIR`) вокруг `brd_doc_snapshot`: magic `MCR4`,
  version 2 (заголовок с CRC32 `[28,32)` через `brd_crc32_*`; v1 без CRC
  читается), UTF-8 path (только абсолютный), encoding/BOM/EOL,
  `MacFileStat`-baseline, `BrdViewPersist`; mkstemp+fsync+rename,
  снимок v2 с CRC32 (v1/legacy-v2 читаются), битый/чужой — `.bad`,
  `AppController` показывает alert о невосстановленном буфере, newest по
  времени заголовка, путь из заголовка не stat’ится. Снимок живёт ⇔
  dirty: debounce 3 с (`paneNoteEdited`), немедленно на
  resign-active/power-off/session end; save/reload/Don’t Save
  удаляют, `closeSession` — нет. `MacSession(recovered:path:)` —
  `recovered=true`, `dirty=brd_edit_dirty(doc, true)`, `has_saved=false`,
  `recoveryURL`/`recoveryView`; кодировка/BOM/EOL/disk из заголовка,
  `brd_cells_max_prime` после snapshot. `MacQuitPolicy` (`QuitPolicy.swift`)
  читает `kAEQuitReason` в `applicationShouldTerminate`: `rlgo`/`shut`/`rest`
  → синхронный flush + `NSTerminateNow` без диалога, `quia` пока обычный
  quit; шов `BRED4_QUIT_REASON` (4-char code). macOS может прислать quit
  AppleEvent **без** `kAEQuitReason`; тогда `NSWorkspace.willPowerOffNotification`
  выставляет `powerOffPending`, и сессия всё равно завершается без диалога
  (`sessionEnding(reason, powerOffPending:)`, 11.12). Обычный `⌘Q`/Close —
  прежний Save/Cancel/Don’t Save. Restore — `openWithRecovery` для CLI/Open/Recent:
  stat запрошенного пути (класс 2) vs baseline → Restore/Discard или
  Restore Buffer/Open from Disk/Cancel; no-arg — Restore/Discard по
  метаданным (baseline `missing` + появившийся файл → changed на первом
  Save). Пороги `MacRecoveryPolicy` по причине: 16 MiB (timer), 64 MiB
  (resign-active/reload-failure), session end без порога (14.12); жёсткий
  cap контейнера — `RecoveryStore.maxBytes`. Тест `test_recovery_mac`
  (fast;core); `RecoveryStore` в `state_owners` `check_fs_policy_mac.cmake`.
  Живая приёмка 30.11 и 07.12: обычный Quit (Save/Don't Save/Cancel),
  disk-changed (Open from Disk/Save Over/Reload from Disk), lifecycle
  снимка и `quia`-шов пройдены; 09.12: битый CRC-снимок → alert,
  `.bad`, открытие диска, v1-снимок восстановлен; 11.12: реальный logout —
  без диалога, `quit reason: none session-ending=true (workspace power off)`,
  контейнер на месте, Restore → маркер → Save → файл, контейнер удалён;
  fast user switching — процесс жив, снимок на resign-active, без quit, Save
  удаляет контейнер; Discard/Cancel на startup prompt — контейнер удаляется/
  сохраняется, после Cancel prompt повторяется; 11.12 shutdown — без диалога,
  лог session-ending; **macOS 27 очищает `/tmp` при загрузке** (стенд и
  контейнер исчезли), поэтому survival проверяется в persistent-каталоге;
  restart — контейнер пережил reboot, Restore → Save. 14.12 (после E22-6):
  Cancel/«Not now» на diverged prompt → `recovery: retired
  rec-….brd.notnow`, дисковая копия открыта, следующий запуск без
  stale-offer; шов `BRED4_QUIT_REASON=rlgo` и реальный logout из Apple-меню
  — без диалога (`quit reason: none session-ending=true (workspace power
  off)`), контейнер пережил logout, Restore → Save → маркер, контейнер
  удалён, `flo exit: 0`. Системный logout/restart/shutdown не присылает
  `kAEQuitReason`: AppKit-паттерн — quit без причины +
  `NSWorkspace.willPowerOffNotification` (`docs/notes/macos-quit-events.md`);
  reason-ветка `rlgo`/`shut`/`rest` — резервная, шов `quia` проверяет
  классификатор; пункт «реальный kAEQuitAll» закрыт как не требуемый.

- **Живая приёмка GUI из агента (30.11).** Запуск `build/bred4.app` напрямую
  из Bash-инструмента (`Contents/MacOS/bred4 …`) даёт **лишний инстанс через
  LaunchServices** без env/args (`app<application.com.bred4.app…>`, PPID 1) —
  он перехватывает keystroke и пишет снимок в реальный
  `~/Library/Application Support/Bred4/Recovery`. Запускать GUI-приёмку только
  `open -n --env KEY=V --env … build/bred4.app --args <file>` (один инстанс,
  env доходит). System Events с AX-кнопками NSAlert: `name/title/description`
  пустые, `click button N`/`perform action "AXPress"` не срабатывают — Save
  Over/Don’t Save нажимать вручную; меню (`click menu item "Save" …`) работает.
  `⌘Q`/`⌘S` через `keystroke` зависят от раскладки (в русской не доходят) —
  меню надёжнее.

- **Vspace/BLOCK/ось:** cell-first каретка (`setCaretCell`, `caret_voff`,
  bounded `lineCells` 65536), vspace только при выключенном wrap;
  per-extension `[indent] vspace.<ext>`, View → Virtual Space. BLOCK —
  клеточный прямоугольник (Option+Shift+стрелки, Alt+drag, Shift+click),
  copy/delete/typing/Tab одной series-записью, undo возвращает блок; copy
  пишет plain + `vscode-editor-data` (`version:1,isBlock:true,multicursorText`),
  paste N==M/1 и full-дубль N≠M, column paste с добивкой/EOF/split таба,
  plain ⌘⇧V. Zero-width ось — `blk_c0==blk_c1`; End/Home схлопывают любой
  BLOCK в ось; Enter расщепляет все строки; отрисовка caret-bar на строку.
  Overwrite — Edit → Overwrite Mode (⌥⌘O), `OVR` в статусе, замена
  кластера, virtual=insert, overwrite-paste. BLOCK в MRU не сохраняется.

- **Clipboard:** copy/cut/paste — core (`brd_edit_copy/cut/paste_bytes`)
  через `MacClipboardBackend` (`SystemClipboard`: NSPasteboard +
  `vscode-editor-data`, `hasClipboard`); с 30.11 конверсия
  internal→external (escape→U+FFFD, EOL→LF), JSON-билдер
  `vscode-editor-data` и парсер маркера — общие core-функции
  `brd_clip_external_bytes`/`brd_clip_vscode_json`/`brd_clip_vscode_is_block`
  (`src/core/brd_clip.{c,h}`, тест `test_brd_clip`; Swift-дубли
  `externalClipBytes`/`vscodeJSON` удалены, JSON приходит в backend
  готовым от `brd_clip_vscode_json`); парсер-кап 64 КБ — win-паритет
  (раньше mac капа не имел); cut при неудачной упаковке не удаляет;
  пустой клип без выделения и на оси — no-op `false`; индент-конверсия
  вставки — core/win-паритет (вторая запись undo); `selectedText()`
  буфер не пишет.

- **Wrap/split/persist:** раскладка, анкор и скан — core
  (`brd_edit_set_wrap`/`wrap_sync`/`scan_step`/`wrap_note`); платформа
  держит `measureViewport` (extents до кадра) и две конвенции viewport
  (layout floor, reveal/scan floor+1). Split — `NSSplitView`, вторая
  панель с собственным `BrdEditState` над общим документом, старт с вида
  первой через `brd_edit_copy_view_from`; fan-out — ноты (`onDocNote` →
  `brd_edit_apply_foreign`). MRU-persist — `brd_edit_capture_persist`/
  `restore_persist` (+`HAS_SOURCE`; под wrap логическая строка верха и
  `h_scroll=0`, wrapped restore пинит каретку к верху).

- **Find:** `FindController` — навигация `brd_edit_find_next` (с 30.11:
  частичный скан, wrap/select+reveal в core) + `brd_edit_find_total` при
  `BRD_FIND_TOTAL_UNKNOWN` — total из core-кэша `BrdFindCountCache`
  (ключ — doc/version/flags/range/байты паттерна, сеется collect'ом и
  полным поиском), поэтому next/prev больше не делают полный проход;
  `current` — computed `brd_edit_find_hit`, `findClear` при смене
  query/flags/range (чистит и кэш счёта); подсветка —
  `brd_edit_find_collect` (capped 20000, `total` полный, сид кэша),
  replace — платформенный (`replaceSpan`/`replaceMatches` + P0 +
  `brd_edit_wrap_note`), replace-all — полный `brd_find_collect`. Набор
  дебаунсится 150 мс (`AppController`), Find Next/Replace применяют его
  досрочно; статус `N of M`. Панель — 4
  строки (Find/Replace/Case/Whole Word/Selection, кнопки); `\n`-соглашение
  в обоих полях, Cmd+Enter; Find in Selection — `BrdFindRange`, wrap
  внутри range, сброс на правку/смену панели/Esc; multi-line матч —
  search-only.

- **Гейты mac (T5.3; с M8.5-печатью 03.12; актуально на 14.12, после T1):**
  Debug `ctest -LE perf` **76/76** + strict perf 2/2; DebugAsan
  `ctest --test-dir build/DebugAsan -LE perf` **65/65**, UBSan-дерево
  **65/65**, TSan-дерево **65/65** (Swift-таргетов в санитайзер-деревьях нет;
  `test_print_mac` там не входит); Release `build/Release` — сборка
  чистая (T1, 540 шагов; 10.12 — 71/71, после этапа 5 не перепроверялся),
  strict perf (07.12, до C1–D3; `test_brd_doc_stress` 3.74 с);
  ASan — `build/Asan` с `-fsanitize=address` для C-таргетов
  (`BRED4_ASAN` — MSVC-only); утечки Swift↔C — `leaks --atExit --
  ./build/test_*_mac` (на этой машине процесс «not debuggable», виден
  только счётчик; `test_print_mac` стабильно 450/74 448 Б до и после
  S5 — шум harness/PDFKit, `test_render_mac` 0); OOM — `MacLog` (os_log
  + stderr) через `brd_oom_set_hook`, при закрытии сессии —
  `flo exit: N live blocks` (ненулевое = утечка пула). Решение 07.12:
  mac-zip остаётся workflow-artifact (`macos-release.yml`), в GitHub
  release не публикуется; бандл не подписан/не нотаризован,
  публикация — отдельный этап с подписью.

- **Снесено в T5.3 (не возвращать):** Swift-машины правки/движения/BLOCK/
  оси (`EditState+Axis.swift`, `axisApply`, `forceCell`, `blockStarted`),
  clipboard- и paste-движки, `onEdit`, Swift-порт wrap-ноты
  (`wrapNoteEdit`/`wrapApplyEdit`/`seriesField`), платформенные
  `wrapLayout`/`wrapDocId`/`wrapScanDone`, wrap-anchor хелперы,
  `DocumentDirty`/`noteSaved`/`refreshDirty`, `selectMatch`, собственная
  find-навигация (`brd_find_next`-путь), `clampToDocument`,
  `visualRow(ofRow:col:)`, `debugTotalRows`, `axisEnd`/`axisHome`,
  `openReplaceGroup`, `blockAnchorRow`/`blockAnchorCell`, `ensureVisible`.


- **TTY-мышь на core-жестах (07.12, C3):** `tty_keys.c` строит
  `BrdEditHit` (`tty_mouse_hit`) и зовёт `brd_edit_click`
  (CLICK/EXTEND/WORD/LINE), `brd_edit_drag_to`, `brd_edit_drag_end`;
  `mouse_point`/`mouse_select_word` удалены. Gutter остаётся
  платформенным: core `CLICK_LINE` не двигает каретку, а gutter-click
  ставит её в конец строки. `pane_view_copy` — `brd_edit_set_wrap` +
  `brd_edit_copy_view_from` + четыре display-флага. Осознанный
  паритет: drag после двойного клика расширяет по словам; тройной
  клик оставляет каретку на конце слова (`TripleClickSelectsLine`
  ждёт 5).

- **UBSan-конфиг (07.12, D2):** `./build.sh UBSan` → `build/UBSan`
  с `-DBRED4_UBSAN=ON`; Swift-цели там не создаются, гейт
  `ctest --test-dir build/UBSan -LE perf` (51 тест). Флаги — genex'ы
  C/CXX (`-fsanitize=undefined -fno-sanitize-recover=all`),
  MSVC/ASan-комбинация отсекаются FATAL_ERROR.

- **TSan-конфиг (09.12):** `./build.sh TSan` → `build/TSan` с
  `-DBRED4_TSAN=ON`; Swift-цели не создаются, гейт
  `ctest --test-dir build/TSan -LE perf` (59 тестов, ~107 с; стресс
  76 с). Флаги — genex'ы C/CXX (`-fsanitize=thread
  -fno-omit-frame-pointer`), MSVC/ASan/UBSan-комбинации отсекаются
  FATAL_ERROR. Первый прогон нашёл ленивую гонку `page_size()` в
  `tests/posix_vmem.c` (два потока писали статик) — поле `_Atomic
  long`; полный ctest её маскировал, поэтому зарегистрирован отдельный
  ctest-кейс `test_brd_doc_threads` (`--filter=threads.*`), который
  стартует workers до инициализации общего состояния. Потоковые тесты
  на mac идут через pthread-шим; Windows-печать (GDI job thread, WinRT
  pool) в TSan-гейт не входит — у MSVC TSan нет.

- **tty: защита данных (09.12):** Save As и Print to PDF при
  существующей цели спрашивают `Overwrite <brief>? (y/n/Esc)` в
  `TTY_MODE_CONFIRM` (отдельный `confirm_target`, `confirm_goal` не
  подменяется); `n`/Esc возвращают в промпт с набранным путём. Путь,
  совпадающий с текущим (`sess.path` уже канонический; canonical
  только для явно введённой цели), вопроса не задаёт; MRU/path-history
  не статятся и не резолвятся. Ctrl+S на Untitled открывает Save As.
  File→New живой (`TTY_ACT_NEW`, dirty-confirm `TTY_CONFIRM_NEW`).
  PDF всегда открывает страницу (`page_begin` до рядов), поэтому
  пустые/таб-страницы не теряются; футер явно чёрный. Конфиг-коммиты
  (`settings/find/mru/paths`) идут под общим `<dir>/state.lock`
  (`flock`, `tty_file_io`), лок нереентрантный. Живая приёмка 09.12:
  pty-драйвер `/tmp/br4_safety/tools/drive.py` — **21/21** (Save As
  existing y/n, Ctrl+S Untitled, New dirty, PDF existing y/n, same
  path); Terminal.app — кадр `Overwrite .../exists.txt? (y/n/Esc)`,
  после `n` файл цел, `flo exit: 0`.

**Terminal.app live acceptance (12.12).** `br4` в Terminal.app (125×32):
JSON-раскраска, ширины CJK/emoji без разъезда, мышь (клик/колесо),
Settings Alt+Enter, split через View → Split/`Ctrl+_`, `Ctrl+W` focus,
`Ctrl+F` find, dirty-промпт — норма. F6/F8/F9/F10 на этой mac-клавиатуре/
профиле не доставляются (известное ограничение; fallback `Alt+F`, `Ctrl+W`;
F3-алиасы `Ctrl+N`/`Ctrl+P`). pty-приёмка 11.12 дополнительно закрыла
меню/F-клавиши/диагностику/completion/Print to PDF и выявила дедлок
`pbcopy` (исправлен).

**Тестовая инфраструктура (10.12).** Swift-тесты mac линкуют
`bred4_glyphs_test` (`FLO_DEBUG_MODE=2`, verify-цепочка), кроме
`test_perf_mac` — он на production `bred4_glyphs` ради perf-бюджетов;
признак линковки в Release — символ `text_verify` (у не-perf тестов
есть, у `test_perf_mac` нет). `fs_policy_mac` регистрируется на `APPLE`,
поэтому выполняется и в Asan/UBSan/TSan. `utest --fail-on-empty`
обязателен для всех `--filter=`-записей ctest. Ассеты в блокирующем
наборе не skip: grid-тест ищет `assets/perf/sample_minified.js` и падает
без него, Windows render/edit возвращают 78 (77 остаётся environment
skip'ам). `test_hermetic` сканирует `tests/*.h` и clipboard/exec-токены;
`test_tty_clip` не читает живой клипборд. С этапа 5 (10.12) — ctest
`generated_tables` (lex B/lang/font/UCD/fold/file-type `--check`),
`generated_lex_vm` (slow, ~44 с) и `grammars_manifest` (65 файлов,
bytes/sha256); все три требуют Python3.

**TTY elevated-save на mac (23.12).** Реализация Linux-only
(`tty_elevate.c`/`tty_file_io.c` под `#if defined(__linux__)`, на mac
stub'ы); `test_tty_elevate` на mac гоняет общие POSIX-тесты SHA-256
(`Sha256Fd` без Linux-guard) и codec, Linux-часть
(`Write*`/`Preflight*`/`Readback*`) исключена; `TtyApp.Elevate*`
проходят. TMPDIR на mac — `/var/folders/...`, `sess.path` после
открытия канонизирован в `/private/var/...`, поэтому в тестах
сравнивать с `realpath(orig)`, а не с исходной строкой пути
(`ElevateSaveAsRollsBackPathOnCancel`).

**Slot-fit mac (23.12).** `CoreTextGrid.UnitShape` хранит natural-позиции
глифов (`CTRunGetPositions`), `advance` (`CTLineGetTypographicBounds`) и
ink-bounds (`CTLineGetBoundsWithOptions(.useGlyphPathBounds)`; пустой ink →
fallback `[0, advance]`). `slotFit(advance:inkMin:inkMax:boxW:)` (старый
`slotFit(advance:boxW:)` делегирует с ink `[0, advance]`): при
`advance <= boxW` центрирование по advance, при переливе ink ≤ boxW —
минимальный сдвиг, ink > boxW — масштаб `boxW/inkW` + сдвиг по inkMin;
`boxW < advance <= boxW + 0.5` — снап-допуск (ASCII 1x/3x/зум/печать не
масштабируются), `advance > boxW + 0.5` — масштаб `boxW/max(advance, inkW)` +
клип; `advance == 0` — fit по ink (центр/масштаб). Общий путь для одно- и
много-глифовых юнитов (GB11-компоненты `ZWJ+эмодзи`, combining-кластеры):
`drawShape`/`GlyphBatch.append` ставят глифы по natural offsets, scaled-ветка
делает `flush` до `saveGState`/клипа и прячет трансформ вокруг `(x+offset,
baseline)`. Закрыты ink-only 152 кодпойнта (`U+0104`, `#`, `U+20DE` и др.) и
~0.16 px перелив GB11 (AppleColorEmoji ink 26.156 при advance 26): компонент
`ZWJ+👩` теперь совпадает с центрированным `👩`. Тесты: `testUnitSlotFit`
(арифметика, ink-shift/scale/zero-advance/wide-ink, `U+0104`/`U+20DE`/
`x◌́`/GB11 parity, scaled `M`/`😂`/`U+0604`, `∀`), `testGlyphBatchParity`
(GB11/combining/wide fallback), `testGlyphBatchMultiRun`. Вертикальный клип
scaled-юнита может срезать ~0.21 px у `U+1F747` — **accepted limitation**
(решение автора 23.12; не чиним, пока нет реальной жалобы/переделки
вертикального клипа).

**Settings parity mac (23.12).** Per-type Indentation:
`[indent] tab.<ext>=1..16`, `indent.<ext>=spaces|tabs` (`auto` при чтении
снимает override), `vspace.<ext>=1|0` (читает `on|off`); дефолты —
`brd_indent_defaults` по эффективному языку (`session.language`, иначе
`autoLanguage`), значение-дефолт снимает ключ (`setTabSize`/`setIndentMode`/
`setVspace`/`setIndent`, `clearTypeOverrides`). `MacSession.applyIndent`
ставит doc `tab_size`/`indent_mode`; `EditState.repairAfterTabChange`
повторяет Win-логику BLOCK/vspace-каретки и goal; `EditView.applyIndent`
чистит row cache, делает `syncWrap`, reveal/clamp; `AppController`
`applySessionPolicies` разносит язык/indent/vspace/display по paнелям
(в `install`/`showSplit` fresh state получает resolved vspace явно).
Reload: `[settings] reload_on_activate` — **0 notify, 1 ask, 2 auto
(default)** (Win-маппинг); notify при любом расхождении (changed/missing/
inaccessible) ставит `lastDiskNotice` + лог и статус (`changed on disk`/
`file deleted`/`disk unreadable`) без alert; смена режима сбрасывает
`lastDiskNotice`. SettingsWindow: reload popup, `Tab size`/`Indent`/
`Virtual space`, `Crosshair`/`Highlight Brackets`; Apply одним update,
Remove чистит все пять override, `parseTabSize` (не число → reset, число
клампится 1..16), смена File type перезагружает контролы, высота окна по
`fittingSize`; View-тоглы синхронизируют окно. Тесты:
`testSettingsIndentStore`, `testIndentApply`, `testSettingsMerge`/
`testDiskPolicy`/`testLanguagePolicy` расширены, `testIndentSettingsApply`,
`testSettingsDisplaySync` (5 полей); `ctest -LE perf` 79/79.
После изменения layout `MacSettings`/`SettingsPatch` Swift-incremental может
оставить старые `.o` других тест-таргетов (был SIGSEGV в `SettingsStore.clamp`
из `test_print_mac`, пока его `test_print_mac.swift.o` от прошлой сборки не
был удалён): при таких правках — `ninja -C build -t clean && ./build.sh Debug`.
