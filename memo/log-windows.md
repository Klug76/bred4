## 2026-12-25 — Подсветка всех совпадений Win32: план, аудит, реализация

**Постановка.** Паритет с mac/TTY: там панель поиска подсвечивает все совпадения и отдельно текущее, в Win32 подсвечивался только текущий хит (его ставит selection через `brd_edit_select_match`). Срез — Win32-only, роли `find`/`find_current`/`selection`; текущий = заливка + замкнутый контур 1 DIP поверх selection, каждый видимый фрагмент обводится отдельно.

**План и аудит.** `docs/notes/plan_win_find_highlight_2026-12-25.md` v3 после грилла (объём, форма текущего, палитра отдельно от `sel`, авто-пересборка 200 мс с порогом 8 МиБ, текущий из `find_hit`, прагматичный контраст-гейт, HC на системных цветах) и независимого аудита `docs/notes/audit_plan_win_find_highlight_2026-12-25.md` — найдено 2 P1 (F3 при закрытой панели мог оставить неуправляемую подсветку; арифметика капа/обрезки/внеэкранных) и 11 P2 (кэш счётчика, stale-оверлей при Live off, инвалидация снимка Find in Selection, кисти PNG, замер wrap, поведение replace, противоречие HC-смеси и др.); всё закрыто в v3 до кода.

**Реализация.** S1 — темы (`find`/`find_current`/`find_edge`/`find_other_edge`/`find_edge_inset`, `memset` в `win_theme_init`, `COLOR_HIGHLIGHTTEXT` в system-stamp, `brd_d2d_target_stroke_rect`). S2 — рендерер: четыре fill kind, `set_find_matches` с передачей владения массивом, обход только видимых рядов с wrap-клипом по `start_byte`/`end_byte`, текущий первым, cap 2048 фрагментов и один WARN на дроп, буфер fill'ов `2*2048+2`, PNG-канвас без оверлея. S3 — швы панели (`win_edit_find_collect_capped`, `win_edit_find_current`, `win_edit_set_find_matches`, `win_edit_doc_id`/`doc_text_bytes`, `win_edit_find_total_range`, debug-шов оверлея) и виджет: `FIND_HL_MS 200`, `FIND_HL_CAP 20000`, guard 8 МиБ, снимок запроса (паттерн/flags/range/pane/doc_id), очистка при правке/смене панели/закрытии/расхождении текста, пересборка после Replace All, F3 при закрытом виджете не подсвечивает.

**Тесты и гейт.** `test_render_win32`: `find_matches_paint/multiline/wrap/cap/short_buffer/hc/png`, `theme_find_contrast` (свет: минимум 4.16 обычный текст на заливке, 2.29 dim на текущей; тьма: 2.79/2.04; find/sel 1.08, find/bracket 1.16 — в лог), `theme_system_find_roles` (alpha/inset без живой схемы). `test_edit_win32`: `FindCollectCappedRange` (cap 2, total 3; range 4..13 → 1), `FindCurrentClearedByEdit`, `FindOverlaySetAndCleared`, `DocIdAndBytes`. `test_find_win32` 58/58: `HighlightAfterSearchAndClose`, `HighlightAfterEditKeepsListDropsCurrent` (замена выбранного совпадения → 1 матч без контура, «1 match»), `HighlightClearsWhenTextDiverges`, `HighlightF3WithPanelClosed`, `HighlightPaneSwitchClears`, `HighlightCapAndSizeGuard`, `HighlightInSelection`. `test.bat fast` 81/81, `gate.bat` зелёный (perf 6/6).

**Документы.** ARCHITECTURE — оверлей в §6 (fill kinds, порядок проходов, палитра, cap) и в разделе поиска (жизненный цикл, 8 МиБ, снимок); REQUIREMENTS Т11 — паритет win32; PLAN — backlog-пункт про вхождения выделения переформулирован: enum поисковой подсветки занят, фича требует отдельного слоя. Лог ротирован в `archive/memo-log-windows-2026-12-25.md`, в `archive/README.md` добавлены и пропущенные ранее указатели (12-19, 12-21, 12-23).

**Осталось.** Ручная проверка HC-вида (hermetic запрещает `SystemParametersInfo`) и GUI-приёмка на VM — за автором; подсветка вхождений выделения и выравнивание mac/TTY — отдельные задачи по решению автора.

## 2026-12-25 — GUI-приёмка подсветки поиска на VM (S12) и фикс combo-edit

**Стенд.** Persistent-клон `bred4win32-20261219-153927-01` (golden win11-24h2, WinAppDriver), `DebugStatic`, `tools/accept_vm` в режиме smoke: S1,S2,S12,S5. Все действия — внутри гостя (WM_COMMAND, реальные клики, скриншоты `CopyFromScreen`), exe на хосте не запускался; клон оставлен для дневной серии.

**S12 (новая).** Find через WM_COMMAND 404, паттерн `alpha` через WM_SETTEXT + CBN_EDITCHANGE, Next через WM_COMMAND 108. Ассерты: счётчик `1 of 20`; пиксели заливки по ROI панели — светлая тема teal `#D6F5F0` 842 px, живая смена на тёмную — amber `#4A421F` 842 px при нуле stale teal, возврат света — teal 910 px, после закрытия виджета — 0 teal/amber; текст поля поиска виден на всех трёх этапах (контраст к доминирующему фону 80 px + `GetWindowText` = `alpha`). Итог: PASS, 30 шагов, `flo exit: 0`, без `LEAK`.

**Найденный дефект (pre-existing).** При живой смене системной темы edit внутри combo-поля поиска не перерисовывал текст: цвет оставался от прошлой темы (белым на белом), при этом текст в контроле был (`GetWindowText` = `alpha`, счётчик и оверлей живы) — страдала только отрисовка. Воспроизведено и в тёмной теме, и после возврата в светлую; принудительный `WM_SETTEXT` или прямой `InvalidateRect(hwndItem)` возвращали текст. Причина — `RedrawWindow(RDW_ALLCHILDREN)` из dmlib доходит до combo, но не до его внутреннего edit. Фикс: `win_find_apply_theme` после ретемы инвалидирует `COMBOBOXINFO.hwndItem` (`GetComboBoxInfo`), с комментарием; к поисковому оверлею отношения не имеет. После фикса S12 даёт 80 px текста в light/dark/light-again; `test.bat fast` 81/81.

**Артефакты.** `C:\HyperV\WinRT\projects\bred4win32\results\bred4win32-20261219-153927-01\20261225-200809\` (`result.json`, `screens\s12-*.png`, `bred4_dbg.log`); предыдущий прогон без фикса — `...\20261225-195952\` (там текст поля в dark/light-again невидим).


## 2026-12-25 — Аудит Win32-слоя: update/UAC, установка документа, save/recovery

**Постановка и метод.** Запрос «проведи аудит проекта»; read-only проход по skill `win32-audit`. Пять срезов: update/elevation, save/recovery, find-подсветка/рендерер, UI-lifecycle/clipboard/печать, плюс диалоги/prefs/CLI/DnD/MRU/state/GDI-canvas/log. Каждая находка перепроверена по коду вручную, неподтверждённые кандидаты вынесены в «Отброшено». Код не менялся.

**База.** `build.bat Debug` чисто, `test.bat fast` 81/81 за 37.71 с; `dumpbin`: CFG, DYNAMICBASE, NX, HIGHENTROPY_VA, /GS=288.

**P1 (2, оба CONFIRMED).** (1) Повышенный ребёнок апдейтера (`win_elevate.c:1791-1871`) проверяет подпись манифеста, `m.size == exe_len` и x64, но не сверяет `m.sha256` с байтами exe — при подделанном родителе и согласии на UAC произвольный exe с поддельным VERSIONINFO ставится в каталог установки с правами администратора; пост-сверка родителя идёт уже после подмены и рапортует «не установлено». (2) `win_main.c:670-677` (и те же порядки в `win_main_save.c:59-63`, `win_main_recovery.c:147-151`): `session_release` освобождает старый `BrdDoc` до `panes_set_doc`, `lex_prime` первой панели синхронно шлёт `BRED4WM_SCAN_DONE`, и вторая панель читает `doc->lex` на висячем указателе — UAF-read; латентный долг из `audit_2026-11-04.md:186` стал реальным после синхронного SCAN_DONE.

**P2 (7: 5 CONFIRMED, 2 LIKELY).** Гонка понижения версии (цель не перечитывается под локом); sweep `.old-*` до лока + проглоченный откат + невыметаемые `.new-*` могут оставить каталог без exe; неинициализированный `sid[128]` в `create_pipe` (UB, отключает elevation «в безопасную сторону»); некрываемый wait-модал до 15 мин без Cancel и проглоченный `DialogBoxParamW(-1)` с `INFINITE`-ожиданием; in-place сохранение усекает оригинал и теряет его при сбое записи (hardlink/симлинк/MAX_PATH/ACL-каталог) — контракт «failed save leaves the original intact» неверен; LIKELY: `REPLACEFILE_IGNORE_MERGE_ERRORS` может расширить DACL до каталогового, block reason создаётся после forced-снимка в `WM_QUERYENDSESSION`.

**P3 (12).** CoInitializeEx без CoUninitialize в WinRT-direct (CLI); неполный self-guard в `d2d_set_find_matches`; capped-collect без flags/query sync (лишний полный пересчёт); find-destroy не чистит оверлей; остатки упавшего temp не выметаются при open; `file_parent_dir` отвергает корни; `win_state_read` схлопывает missing/unreadable/oversized → сброс prefs; ReplaceFileW без backup [SUSPECT]; ReleaseCapture из WM_CAPTURECHANGED; preview WM_PAINT без BeginPaint при `g_sess == NULL` [SUSPECT]; двойной delete box при отказе CreateWindowEx [SUSPECT]; гигиена update/elevation (утечки на недостижимом отказе энкодера, мёртвые E_ACCESS/E_BUSY, ребёнок до `win_log_init`, pipe-путь без префикса, непроверенный exit code, суффиксные манифесты, TLS-пол не навязывается).

**Закрыто и повторно не заявляется.** Все P1/P2 аудита 2026-12-14 (GDI-handoff, startup-recovery loop, toolbar, Settings-save, Save As name, quarantine, end-session TRUE, fallback ReplaceFileW, dead `.claim`, D3D resize, pane 0, UNC stat, wrap-capture, Alt+F4 find, поколения print, clipboard cap) — проверены на месте; «Отброшено» фиксирует два кандидата с ложной арифметикой буфера и short-write-контрактом.

**Отчёт.** `docs/notes/audit_2026-12-25.md`: 2 P1, 7 P2, 12 P3, таблица severity×confidence, ТОП-3 и пять тестов/инструментов (fault-injection записи, подписанный blob с чужим payload, ASan на install→panes, VM-сценарий конкурентного апдейта).

## 2026-12-25 — План фиксов по аудиту Win32

**Состав.** Источник — `docs/notes/audit_2026-12-25.md` (2 P1, 7 P2, 12 P3). План — `docs/notes/plan_audit_fixes_2026-12-25.md`, этапы S1–S7 с картой «находка → этап», изменениями, тестами, гейтом, рисками и оценкой; код не менялся.

**Решения.** S1 — ребёнок апдейтера сверяет sha256 payload с подписанным манифестом до диалога/записи, предикат вынесен под test seam; S2 — инвариант «панель не держит документ вне сессии»: `panes_detach_doc()` до всех `win_session_install_*`, `SCAN_DONE` через `PostMessage`, новый `doc_swap_policy` с fake-tree selftest и ASan-интеграционный тест производственной последовательности; S3 — перечитать версию цели под локом установки, sweep `.old-*`/`.new-*` только под локом и при существующей цели, не удалять `.new-` при неудачном откате, backup-имя для ReplaceFileW; S4 — in-place сохранение с копией-бэкапом и восстановлением, цикл на short write, DACL цели на temp, sweep при open, корни в `file_parent_dir`, tri-state `win_state_read`; S5 — убран неинициализированный sid, Cancel у wait-модала через cancel-event в pipe-wait, дедлайн подтверждения в ребёнке, проверка `DialogBoxParamW == -1` и `GetExitCodeProcess`; S6 — block reason до forced-снимка; S7 — сводный проход P3 (CoUninitialize, self-guard find-массива, flags sync, очистка оверлея, capture, preview paint, WinRT box, гигиена CLI/update).

**Тесты и гейт.** Каждый этап: `build.bat Debug` + `test.bat fast`; ASan на S2/S4; `gate.bat` после S3–S7 и итоговый; VM-сценарии отмены elevation, end-session и конкурентного апдейта. Открытые вопросы по умолчанию: двойная запись на in-place путях, DACL-клон с WARN при отказе, sweep при open синхронно, пре-релизные манифесты отдельно.

**Статус.** Следующий шаг по практике проекта — независимый аудит плана (как `audit_plan_p3_2026-12-25.md`), затем S1.

## 2026-12-25 — Skill tty-audit: инварианты, улики, границы с core

**Вход.** Внешний отзыв `docs/notes/audit/audit25.12.26/br4-tty-audit-skill-review.md` (вопрос был «каким должен быть хороший skill с учётом tty-особенностей»): не копировать порядок Win32-skill, вести аудит инвариантами, слоями только считать покрытие; улики E1/E2/E3 отдельно от P1–P3; границы решать по низшему слою воспроизведения; приёмка — прогон на коммите 2026-11-23 без показа отчёта.

**Сделано.** `.agents/skills/tty-audit/SKILL.md`: read-only проход по `src/platform/tty/**`; реестр файлов из CMake (`BRED4_TTY_SOURCES`/`BRED4_TTY_APP_SOURCES`/`tty_main.c`, не глоб); 10 инвариантов (режимы, signal safety, read/write, ресинхронизация парсера, единый санитизирующий выход, fd/дети, правда save/recovery, ограниченные ожидания, доверие sudo-UDS) и порядок проходов I10→I8→I1→I6→I5→I3/I4→I2→I7→I9 + остаточный тайм-бокс; опровержение кандидатов; отчёт с findings/needs-live-check/suspected/referrals/coverage ledger и запись в `memo/log-<os>.md`. В «реалиях» — POSIX-only сборка, Linux-API на macOS (`SO_PEERCRED`/`accept4`/`SOCK_CLOEXEC`/`SYS_pidfd_open`), `poll` на tty в macOS, `SIGKILL`-raw как не-находка, герметичность и швы. Severity — одна ось с таблицей опасностей; улики E1/E2/E3/Suspected; границы core/TTY и контракт процесса для детей; приёмка skill (recall/precision/repeatability/shape) и минимальная версия I1+I6+I8+I10. Проверено по коду: `tty_term.c` действительно ждёт stdin через `poll`, elevated save использует `SO_PEERCRED`/`accept4`/`pidfd`, тесты tty помечены `fast;core;tty`. Skill подхватился сессией по description.

**Не сделано.** Сам аудит по новому skill не запускался (это отдельный проход); приёмочный прогон на коммите 2026-11-23 — за следующим аудитом tty.

## 2026-12-25 — Аудит-фиксы Win32: S1–S4, S6 и часть S5/S7

**Состав.** По `plan_audit_fixes_2026-12-25.md` v2 (после аудита
`audit_plan_audit_fixes_2026-12-25.md`) сделаны этапы S1–S4, S6 и почти весь
S7; S5 частично. Каждый этап — отдельный коммит, `test.bat fast` зелёный.

**S1 (P1).** `win_elevate_payload_matches` (size + sha256) в
`win_elevate.c/.h`; `child_update` вызывает предикат после подписи/парсинга/PE
до диалога; пост-проверка родителя — новый статус
`WIN_ELEVATE_INSTALLED_UNVERIFIED` с честным текстом; тесты
`PayloadBinding*` в `test_elevate_win32` (15/15).

**S2 (P1).** `panes_detach_doc()` до `win_session_install_*` в open/startup/
new/recovery; `lex_prime` в ветке `!pending` зовёт `lex_mark_complete`, иначе
вторая панель теряла метку; `PostMessage` для SCAN_DONE не вводился (сломал
бы `ScanMarkHoldBothPanes`). Новый `doc_swap_policy` (+4 кейса selftest, 86-й
тест набора), тест `Edit.DocSwapDetachesBeforeInstall`, `test_edit_win32`
363/363.

**S3 (P2).** `win_file_replace_exe`: перепроверка версии цели под локом
(fail-closed для цели без VERSIONINFO, `WIN_FILE_E_NOT_NEWER`, после проверки
`.new-`), sweep под локом (`old-*` без age, `new-*` 1 ч, только при живой
цели), стартовый `win_file_cleanup_update_files` с одной неблокирующей
попыткой, сохранение `.new-*` при отказе отката (`WIN_FILE_E_ROLLBACK_KEPT`),
best-effort удаление `.old-*` после успеха; `win_file_commit_temp` не удаляет
temp при пропавшей цели и распознаёт состоявшуюся замену; маппинг в
`win_update.c`/`win_elevate.c`; seam-ы version/move hook; 7 новых тестов
`test_file_io_win32` (47).

**S4 (P2/P3).** In-place сохранение: копия-бэкап `<path>.bk<8hex>` с DACL
цели, restore своим циклом (mtime/ctime назад) при отказе записи, sweep
`.bk` старше 1 ч при живой цели; short-write циклы; DACL цели на temp
(`GetNamedSecurityInfoW`); `verified`-путь тоже с бэкапом; sweep при open;
`file_parent_dir` для корней; `win_state_read_ex` (MISSING/UNREADABLE/
OVERSIZE) + prefs: unreadable → не писать, oversize → quarantine; советующее
`link_libraries(advapi32)` для Win32-целей; тесты
`InPlaceSaveRestoresAfterWriteFailure`, `InPlaceSaveDropsBackupOnSuccess`,
`AtomicSaveKeepsTargetDacl`, `TempNameInDriveRoot` (50), prefs 50/50.

**S6 (P2).** `WM_QUERYENDSESSION`: `ShutdownBlockReasonDestroy`→`Create("saving
a recovery copy…")` до forced-записи, замена причины на ошибку при отказе.

**S5 частично (P2/P3).** Убран `!out[0]` в `current_user_sid`; проверка
`GetExitCodeProcess`; таймаут подтверждения обновления у ребёнка
(`WIN_ELEVATE_CONFIRM_TIMEOUT_MS` через `TDF_CALLBACK_TIMER`); при
`DialogBoxParamW == -1` — cancel + ограниченный wait (`wait_progress_dialog`).
Осталось: кнопка Cancel в wait-модале + cancel-event во всех pipe-wait
(connect/read/write/join) — требует VM-прогона UAC.

**S7 (P3).** `CoGuard` в WinRT-direct; self-guard в `d2d_set_find_matches`
(+тест `find_matches_self_clear`); `find_query_sync`/`find_flags_sync` в
capped-collect; очистка оверлея в `win_find_destroy`/`WM_NCDESTROY`; кламп
`win_find_debug_set_highlight_max_bytes(0)`; `--elevated-save` требует
`\\.\pipe\` (+`WIN_CLI_ISSUE_BAD_ELEVATED`, тест); `GetCapture()==g_main`
перед `ReleaseCapture`; preview `WM_PAINT` всегда балансирует
`BeginPaint/EndPaint`; `win_log_init/shutdown` вокруг `child_main`; TLS-опция
`WinHttpSetOption` проверяется с fallback на TLS1.2. Не сделано: `WinRT box`
в `WM_NCDESTROY` (SUSPECT), решение по суффиксным манифестам.

**Гейт.** `test.bat fast` 82/82; `gate.bat` — ctest 85/85 (slow 3, policy 11,
no skipped), perf 6/6; в самом первом прогоне `gate.bat` после S3 был зелёный,
в прогоне после S6/S7 `test_edit_win32_perf` один раз упал (5.38 с), повтор
— 3.42 с и 6/6 (флейк тайминга, не регрессия). ASan/Release/VM не гонялись.

## 2026-12-25 — S5 завершён: Cancel в wait-модале и отмена pipe-IO

**Что сделано.** `ElevJob` получил manual-reset `cancel` (создаётся в
`win_elevate_run_modal`/`run_update_modal`, закрывается в `run_job_modal` на
всех выходах); `ElevPipe` — необязательный `cancel` (у ребёнка NULL).
`pipe_wait` ждёт `WaitForMultipleObjects` {pipe event, cancel}, при отмене и
таймауте делает `CancelIoEx` + `GetOverlappedResult(..., TRUE)` (IRP
завершён до ухода со стека `OVERLAPPED`); `pipe_read_all`/`pipe_write_all`
проверяют cancel на каждом чанке; `pipe_connect` принимает cancel и
дренирует отменённый connect. В `execute_elevation` — проверки cancel до
спавна и в каждом ожидании; при отмене статус `WIN_ELEVATE_CANCELLED_UAC`
(в UI — «cancelled, nothing changed»), труба отключается
(`DisconnectNamedPipe`) и процесс ребёнка ждётся ограниченно (1–3 с), чтобы
его confirm-callback увидел мёртвую трубу и закрыл диалог; перед записью
ребёнок дополнительно проверяет `pipe_alive` (окно гонки «cancel во время
уже начатой записи» сжато до минимума).

**Wait-модал.** В рукописный шаблон добавлена кнопка `IDCANCEL` «Cancel»
(`WS_TABSTOP`, `BS_PUSHBUTTON`, class BUTTON 0x0080, `cdit=2`), layout
резервирует нижнюю полосу, кнопка получает `WM_SETFONT` и позиционируется
справа; Esc/клик идут в `WM_COMMAND IDCANCEL` → `SetEvent(job->cancel)` +
`EndDialog(2)` с guard `ctx->ended`; `IDOK` проглатывается (Enter ничего не
делает). `run_job_modal` при `dret != 1 || ctx->cancelled` сигналит cancel и
ждёт worker; если worker уже успел завершиться со своим статусом, он
сохраняется, иначе пустой `PROTOCOL_ERROR` превращается в
`CANCELLED_UAC` до логики восстановления фокуса.

**Тесты.** `test_elevate_win32` 19/19: `PipeReadCancelAborts` (таймер-очередь
сигналит cancel, чтение возвращает `ERROR_CANCELLED`),
`PipeReadCancelBeforeStart` (cancel уже взведён), `PipeReadTimesOut`
(`ERROR_TIMEOUT` с NULL cancel), `WaitTemplateHasCancelButton` (builder
отдаёт длину, `cdit=2`, в шаблоне кнопка «Cancel»). Нарушение
`test_hermetic` (`GetTickCount` в тесте) поймано и убрано — без wall-clock
ассертов; `test.bat fast` 82/82; `gate.bat` — ctest 85/85 (no skipped),
perf 6/6.

**Не сделано.** VM-прогон UAC-отмены (по правилу GUI-приёмки — отдельный
запуск через `vm-ui-test`): сценарий «Cancel в wait-модале elevated save/update
→ ребёнок завершается без записи, `WIN_ELEVATE_CANCELLED_UAC`». Остаток P3:
`WinRT box` в `WM_NCDESTROY` и решение по суффиксным/пре-релизным манифестам.

## 2026-12-25 — Аудит TTY-слоя (br4) по skill tty-audit

**Постановка.** Запрос «проведи сам аудит tty»; первый прогон skill `.agents/skills/tty-audit` (инварианты I1–I10, реестр файлов из CMake, улики E1/E2/E3, одна ось P1–P3). Read-only; код не менялся. Отчёт — `docs/notes/audit_tty_2026-12-25.md`.

**База.** Коммит `2ecd1851` (tty-файлы идентичны HEAD `9da83793`); WSL2 Ubuntu 24.04, gcc 13.3.0, cmake 3.28.3; сборка вне дерева `/tmp/b4-audit` (Debug) и `/tmp/b4-audit-asan`; `ctest -L tty` — 13/13 в обоих (2.68 с / 3.10 с). macOS и живой tty не запускались.

**Итог: 34 находки — 4 P1, 14 P2, 16 P3** (все E2-traced; E1-репродьюсеры не писались; 3 Suspected и 6 Needs-live-check без приоритета). P1: (1) root-ребёнок elevated save после `connect` чистит `socket_path` через `unlink`/`rmdir` без `dirfd`/`O_NOFOLLOW` (`tty_elevate.c:1434,1498`, `tty_file_io.c:1761-1776`) — подмена каталога сокета на симлинк даёт root-удаление произвольного файла без промпта; (2) `fsync_parent_dir` проглатывает ошибки, а `tty_session` помечает сохранение успешным и удаляет recovery (`tty_file_io.c:99-116,252,305`); (3) сырые stderr/stdout-диагностики печатают пути/`lp`-вывод в обход санитайзера (`tty_main.c:32,44,53-57`, `tty_cli.c:191…250`); (4) 16-мс idle-flush сбрасывает недочитанную CSI/OSC-последовательность и переразбирает хвост как ввод (`tty_decode.c:686-691`, `tty_app.c:599-609`), в CONFIRM хвост `y`/`n` подтверждает. P2: SIGPIPE по умолчанию при не-tty stdout (убивает в raw, recovery не флашится), HUP во время записи кадра обходит recovery-flush, безграничное ожидание elevated-save родителем, блокирующий `flock` на UI/выходе, FIFO-блок в `open` и non-regular файлы, короткое чтение как EOF + recovery по устаревшему `fstat` (чтение неинициализированного буфера), `unlink(tmp)` после упавшего `mkstemp`, Save As мутирует путь/опции до записи (recovery-заголовок получает новый путь со старым baseline), TOCTOU `.lock`/cleanup в recovery и retire `.unsupported` без liveness, xattr-сверка по устаревшему списку temp ломает elevated save на default-ACL/SELinux, OSC 52 без капа размера, 8-бит C1/DCS не потребляются, `paste_pending` без привязки к режиму, незакрытая bracketed paste не восстанавливается. P3: частичный enter оставляет `2004`, `tcsetattr` при leave не проверяется и `g_saved` перезаписывается, SIGQUIT/`signal()`/SIGWINCH, синхронные дети до 30 с, POLLHUP раньше POLLIN, CRLF → два ENTER, молчаливый отказ входа в экран, `tty_render_text_out` без `cp_safe`, потеря владельца/hardlink/xattr при atomic save, stale recovery при сбое drop, режим recovery-каталога и широкие имена cleanup, гонка отмены в prompt-ребёнке, нет peer-auth у ребёнка, переполнение параметров CSI/NUL/overlong UTF-8 в CONFIRM.

**Что чисто.** Рендер-санитайзер (`tty_paint_cp_safe`, UTF-8-примитив, erase-REVERSE), elevated save: валидация заголовка/путей/UTF-8, `openat`-обход с `O_NOFOLLOW`, baseline до/после промпта, `renameat`+fsync, `SO_PEERCRED` родителя, `execve` с явным env; дети без shell, `_exit(127)`, группы, bounded reap; атомарное сохранение mode/0600/symlink; recovery header CRC/bounds; path_hist/scan/theme/cli-парсеры; закрытые классы 2026-11-23 держатся.

**Артефакты.** `docs/notes/audit_tty_2026-12-25.md` (findings, Needs live check, Suspected, referral'ы, Coverage ledger по 29 файлам CMake, сводка, ТОП-3, тесты/инструменты).

## 2026-12-25 — S9 VM: отмена из wait-модала; WinRT box в WM_NCDESTROY

**S9 VM (UAC-отмена).** Свежий клон `bred4win32-20261225-215651-01` (golden
`win11-24h2` Off, differencing), `DebugStatic` пересобран после S5;
`run-acceptance.ps1 -Mode smoke -Scenarios S9 -TimeoutSec 600` → **PASS
45/45 шагов**, артефакты
`C:\HyperV\WinRT\projects\bred4win32\results\bred4win32-20261225-215651-01\20261225-215733`.
Сценарий S9 в `tools/accept_vm/guest/driver.ps1` обновлён: `s9-wait-close-blocked`
теперь проверяет блокировку WM_CLOSE/IDOK(1)/SC_CLOSE (IDCANCEL больше не
блокируется — это отмена), добавлен `s9-wait-cancel-button` (кнопка Cancel
видима в wait-окне), и новая фаза A2: в wait-окне + открытом child-диалоге
Cancel-кнопка проверяется и посылается WM_COMMAND IDCANCEL → `s9-wait-cancel`
(waitGone, childGone — остался только parent pid, байты файла = исходным,
dirty сохранён, главное окно enabled), `s9-wait-cancel-fg-focus` (foreground
вернулся главному, фокус — edit-панели). Дальше штатные фазы B–E продолжают
работать: `s9-log` — `elevated_ok=2, readonly=True, flo=True, leak=False`.
В `bred4_dbg.log` отмена видна как `modal closed … cancelled_uac=1`,
`restore setfg=1 … cancelled_uac=1`, `saved elevated cancelled`. Клон удалён
(`-CleanupVm`, освобождено 2.13 ГБ), состояние `temp/accept_vm` очищено.
README S9 обновлён под новую семантику.

**WinRT box (S7 SUSPECT).** `win_print.cpp`: `std::shared_ptr`-обёртка
контекста больше не выделяется вызывающим; `WM_NCCREATE` копирует `ctx` в
`new (std::nothrow)`-бокс и становится владельцем, `WM_DESTROY` делает только
teardown сессии, `WM_NCDESTROY` удаляет бокс и обнуляет `GWLP_USERDATA`.
Поздний отказ `CreateWindowExW` после принятого `WM_NCCREATE` освобождает
бокс один раз (двойного delete и утечки нет). Сборка Debug/DebugStatic
чистая, `test.bat fast` 82/82, `gate.bat` — ctest 85/85 (no skipped), perf
6/6.

**Осталось.** Только решение по суффиксным/пре-релизным манифестам
(отклонять на этапе проверки или поддерживать установку) — вынесено автором
отдельно.

## 2026-12-25 — Суффиксы версий в апдейтере: вариант A (не поддерживать)

**Решение автора.** Суффиксы (`0.4.0-beta.1`) не поддерживаются и не
предлагаются. До этого разбор принимал суффикс, выбор релизов ставил такой
тег кандидатом (и новее старых стабильных), а установка его отвергала
(`expected->suffix` → `ERROR_INVALID_DATA`): подписанный суффиксный манифест
дал бы ложное «Version 0.4.0 is available», скачивание exe и «network error
(13)», а стабильные кандидаты того же обновления не проверялись бы.

**Код.** `brd_update_releases_select` (`src/core/brd_update.c`) пропускает
тег с `v.suffix` — суффиксные теги не становятся кандидатами вообще. Новый
предикат `brd_update_manifest_installable(const BrdUpdateManifest *)` (`false`
для суффиксной версии); `fetch_manifest` (`win_update.c`) после разбора
манифеста при непригодном манифесте логирует WARN и возвращает 0 (релиз
пропускается, как без подписи, ход переходит к следующему кандидату).
`win_file_replace_exe` по-прежнему отвергает `expected->suffix` как последний
guard. Разбор суффикса в `BrdUpdateVersion` оставлен только для распознавания
и отклонения.

**Тесты.** `test_brd_update` 20/20: `SuffixTagsSkipped` (тег `v0.4.0-beta.2`
отброшен, `v0.4.0` остался), `SuffixOnlyReleasesYieldNothing`,
`DraftAndGarbageSkipped` (суффиксный тег больше не в списке),
`ManifestInstallableRejectsSuffix` (суффиксный манифест парсится, но не
installable; стабильный — installable). `test.bat fast` 82/82; `gate.bat` —
ctest 85/85 (no skipped), perf 6/6.

**Документы.** `docs/notes/app_update/bred4-update-plan.md` §3 и раздел
тестов; `plan_audit_fixes_2026-12-25.md` — статус и решение A. Открытых
пунктов аудита не осталось.

## 2026-12-25 — План фиксов по аудиту TTY (`br4`)

**Постановка.** Запрос «составь план фиксов по аудиту, если есть открытые вопросы — обсудим». Источник — `docs/notes/audit_tty_2026-12-25.md` (4 P1, 14 P2, 16 P3; все E2). Код не менялся; написан только план.

**План.** `docs/notes/plan_tty_audit_fixes_2026-12-25.md`: 11 срезов T1–T11, карта «находка → срез», порядок и зависимости, гейт WSL Debug/ASan (`ctest -L tty`, `fs_policy_tty`), тесты/швы, риски и оценки. P1 разбиты на отдельные коммиты: T1 — root-ребёнок больше не чистит сокет + проверка socket/peer (`SO_PEERCRED` uid==getuid), parent-cleanup через `O_NOFOLLOW`/`unlinkat`; T2 — `fsync_parent_dir` → `bool`, новый `TTY_FILE_WRITE_NOT_DURABLE`/`TTY_SAVE_NOT_DURABLE` (документ остаётся dirty + recovery, `.tcr` — false); T3 — один байтовый санитайзер `tty_diag` (C0/DEL/C1/UTF-8 C1 → `\xNN`) для всех не-TUI `fprintf` (main/cli/print/recovery/elevate/app); T4 — `tty_decode_flush` только для одиночного ESC, `app_idle_ms` 16 мс только для bare ESC, `csi_drop` для длинной CSI и насыщение параметров. P2/P3 — тематические срезы: T5 терминал/сигналы (общий `tty_signal`, isatty+SIGPIPE, HUP во время кадра, POLLHUP/POLLIN, termios-верификация, partial enter), T6 bounded waits (`elevate` poll/reap/таймаут 10 мин, bounded `flock`, отмена синхронных детей, ppoll в child), T7 чтение/запись/recovery-файлы (FIFO O_NONBLOCK, short read EIO, `created`-флаг mkstemp, метаданные, drop-retry, приватный каталог/имена `rec-…`), T8 Save As без мутации сессии до записи + recovery dir-lock/без retire живого, T9 xattr по обновлённому списку temp, T10 C1/DCS/APC/PM/SOS, CRLF, NUL, строгий UTF-8 в CONFIRM, T11 кап OSC 52 (256 KiB), привязка paste_pending к поверхности, idle-финализация незакрытой paste, `text_out` cp_safe.

**Открытые вопросы (решения по умолчанию в плане).** (1) NOT_DURABLE документа: обновить путь/`disk`, не помечать saved, оставить dirty+recovery; (2) пауза >16 мс сразу после первого ESC всё ещё даёт ESC-клавишу (split-тест исключает эту позицию); (3) кап OSC 52 256 KiB сырого выделения, выше — только exec-бэкенд/notice; (4) незакрытая paste: idle 1 с → финализировать накопленное; (5) метаданные atomic save: owner+xattr best-effort, hardlink-разрыв документируется; (6) recovery-каталог: не симлинк, владелец euid, 0700 (иначе chmod/выкл.), имена строго `rec-<pid>-<unix>[-n].tcr*`; (7) общий дедлайн elevated-ожидания 10 мин + отмена по SIGTERM/SIGHUP.

**Не проверено.** Реализация не начата; WSL/mac-прогоны не выполнялись (план).

## 2026-12-25 — Решения по открытым вопросам TTY-плана

**Обсуждение.** Открытые вопросы `docs/notes/plan_tty_audit_fixes_2026-12-25.md` разобраны по одному; все ответы — вариант A. План обновлён: раздел «Открытые вопросы» заменён на «Принятые решения (согласовано 2026-12-25)», формулировки срезов T2/T4/T6/T7/T11 приведены к решениям.

**Решения.** (1) NOT_DURABLE документа: обновить путь/`disk`, не помечать saved, оставить dirty+recovery, предупреждение; `.tcr`/конфиги — отказ. (2) Пауза >16 мс сразу после первого ESC — определённый таймаут, 16 мс остаются; split-тест исключает эту позицию. (3) OSC 52 кап 256 КиБ сырого выделения; выше — exec-бэкенд и notice при его отказе. (4) Незакрытая bracketed paste: idle 2 с (уточнено с 1 с) → финализировать накопленное, `paste_hold` в содержимое. (5) Обычный atomic save: best-effort `fchown` + xattr/ACL (Linux/macOS), ошибки игнорируются; разрыв hardlink документируется. (6) Recovery-каталог: настоящий каталог владельца euid, mode ровно 0700; существующий не chmod'им (уточнено: отказ + notice, recovery off); cleanup/scan — только `rec-<pid>-<unix>[-<n>].tcr*` и `recovery.lock`. (7) Elevated-ожидание: poll 250 мс, дедлайн 10 мин, отмена SIGTERM/SIGHUP, TERM→KILL с bounded reap, отдельные сообщения cancel/timeout; после `response_full` bounded reap 3 с → `UNKNOWN` при невыходе.

**Статус.** Реализация не начата; следующий шаг — T1 после go.

## 2026-12-26 — T1: root-ребёнок elevated save не чистит сокет; peer/socket проверка

**Правка.** `tty_elevate.c`: удалены вызовы `tty_file_elev_socket_cleanup_path` в child (1434/1498); `tty_file_io.c`: удалена сама функция и стаб, `tty_file_elev_socket_cleanup` переписана fail-closed (open каталога `O_DIRECTORY|O_NOFOLLOW`, `fstat` владелец euid/mode 0700, проверка leaf, `unlinkat`, `rmdir`), добавлена `tty_file_elev_socket_verify(sock, &owner, &err)` (каталог не симлинк 0700, сокет S_ISSOCK 0600 того же uid) и `tty_elevate_peer_matches(fd, expected_uid)` (`SO_PEERCRED`). Child проверяет путь до `connect` и peer uid == владельцу каталога сокета после `connect`; владелец берётся из каталога, не из `getuid()` (sudo может выставить real uid 0). Policy-списки `check_fs_policy_tty.cmake` обновлены (убрана cleanup_path, добавлена verify); план T1 поправлен под это.

**Тесты.** `test_tty_elevate.c`: `SocketVerifyRequiresPrivateDirAndSocket` (0700/сокет 0600 true; dir 0755, socket 0644, symlink-каталог false), `SocketCleanupRemovesOwnAndRefusesSymlink`, `PeerCredMatchesConnectedUid` (socketpair, `getuid()` и `^1`). WSL Debug (`/tmp/b4-tty`): `ctest -L tty` 13/13 (2.9 с), `fs_policy_tty` и `test_hermetic` passed. ASan и live-sudo — на конец P1-блока/стенд; mac не собирался.

## 2026-12-26 — T2: честный NOT_DURABLE при ошибке `fsync` каталога

**Правка.** `tty_file_io.{c,h}`: `fsync_parent_dir` → `bool` + errno (open `O_DIRECTORY|O_CLOEXEC`, проверяются `fsync` и `close`); новый `TtyFileWriteResult` и `tty_file_write_atomic_ex` (OK/NOT_DURABLE/FAILED), `tty_file_write_atomic` остаётся bool-обёрткой (= OK), `tty_file_write_atomic_private` возвращает false при ошибке dir-fsync; тестовый шов `tty_file_debug_set_dir_sync_fail(err)`. `tty_session.{c,h}`: `TTY_SAVE_NOT_DURABLE`; `session_disk_commit` обновляет путь/`disk`/note без `saved_once`/`brd_doc_mark_saved`/recovery drop/MRU; `tty_session_save` на NOT_DURABLE оставляет dirty+recovery и показывает предупреждение; elevated NOT_DURABLE тоже обновляет `disk` по `final_ident`. `tty_prompt.c`/`tty_keys.c`: NOT_DURABLE у Save As сохраняет новый путь/опции, не возобновляет confirm-цель.

**Тесты.** `test_tty_file_io.c`: `WriteAtomicDirSyncFailureReportsNotDurable`, `PrivateWriteDirSyncFailureFails`. `test_tty_app.c`: `SaveNotDurableKeepsDirtyAndRecovery` (dirty, recovery, предупреждение, ретрай Ctrl+S), `SaveAsNotDurableKeepsNewPath`. WSL Debug (`/home/admin/b4-tty`): `ctest -L tty` 13/13; `test_tty_file_io` и `test_tty_app` зелёные. ASan — на конец P1-блока.

## 2026-12-26 — T3: единый байтовый санитайзер не-TUI диагностик

**Правка.** Новый модуль `tty_diag.{c,h}` (в `BRED4_TTY_SOURCES`): `tty_diag_sanitize` (C0 кроме LF, DEL, сырые C1, UTF-8 C1 `C2 80..9F`, битый/overlong UTF-8 → `\xNN`; валидный UTF-8 > U+009F сохраняется), `tty_diag_printf`/`_eprintf` (форматирование → санитайзер → поток) и тестовый шов `tty_diag_set_streams`. Переведены на него `fprintf` в `tty_main.c` (включая сообщение при отказе `tty_app_enter_screen` — P3-7), `tty_cli.c`, `tty_recovery.c` (signal error), `tty_elevate.c` (статические ошибки), `tty_app.c` (OOM-репорт).

**Тесты.** `test_print_tty.c`: `TtyDiag.SanitizeControlsAndBrokenUtf8`, `CliErrorAndSuccessAreSanitized` (ошибка с ESC-путём и `--out` с ESC-именем), `LpOutputIsSanitized` (fake `lp` с ESC/UTF-8 C1). WSL Debug: `ctest -L tty` 13/13, `fs_policy_tty`/`test_hermetic` passed; `bred4_tty` собран. ASan — на конец P1-блока.

## 2026-12-26 — T4: idle-flush только одиночного ESC; split-invariance; длинная CSI

**Правка.** `tty_decode.c`: `tty_decode_flush` резолвит только `seq_len==1 && seq_esc` (одиночный ESC) и сбрасывает состояние; частичные CSI/OSC/SS3/Alt-UTF-8 и `utf8_hold` держатся до следующих байтов. Переполнение `seq[64]`: для CSI хвост проглатывается до финального байта `0x40..0x7E` новым состоянием `csi_drop` (не парсится как текст); `csi_param` насыщает значение (`0xFFFFFFFF`), а `CSI 8;rows;cols t` отвергает значения > `INT32_MAX` (нет отрицательного resize). `tty_decode_reset_input` чистит `csi_drop`. `tty_app.c` `app_idle_ms`: 16 мс только для одиночного ESC (`seq_len==1 && seq_esc`), не для любого `seq_len>0`.

**Тесты.** `test_tty_decode.c`: `FlushKeepsPartialSequence` (CSI/OSC/SS3/Alt-UTF-8 держатся через flush), `SplitWithPauseInvariant` (все разрезы всех фикстур, кроме позиции сразу после ESC, совпадают с целым feed), `LongCsiTailIsDropped`, `CsiParamSaturates` (4294967496~ не открывает paste; огромный `t` не даёт RESIZE). `test_tty_app.c`: `IdleFlushHoldsPartialCsi` (пауза с flush между `ESC[`, `200~`, телом и `201~` даёт нормальную вставку).

**Гейт P1.** WSL Debug (`/home/admin/b4-tty`): `ctest -L tty` 13/13, `fs_policy_tty`/`test_hermetic` passed. WSL ASan (`/home/admin/b4-tty-asan`, `-DBRED4_ASAN=ON`): `ctest -L tty` 13/13. P1-блок T1–T4 закрыт.

## 2026-12-26 — T5: сигналы/режимы терминала, isatty/SIGPIPE, HUP во время кадра

**Правка.** Новый `tty_signal.{c,h}` (в `BRED4_TTY_SOURCES`): общие `sig_atomic_t` флаги quit/stop, установка `sigaction` для SIGINT/TERM/HUP/QUIT/TSTP + SIG_IGN для SIGPIPE с сохранением прежних disposition и восстановлением в `tty_app_close`, `tty_signal_stop_self`, `tty_signal_reset_child` (сброс SIGINT/QUIT/TERM/HUP/TSTP/PIPE/CHLD в SIG_DFL), тестовые `_debug_set_*`. `tty_term.c`: `g_saved` сохраняется один раз, после `tcsetattr` вход проверяется `tcgetattr` (raw-флаги), leave проверяет результат (retry TCSADRAIN + сообщение через `tty_diag`), SIGWINCH через `sigaction` с восстановлением прежнего обработчика, `term_wait_ms` отдаёт POLLIN приоритет над POLLHUP/ERR и не крутит спин на POLLERR, `term_read_bytes` возвращает -1 на жёсткую ошибку. `tty_app.c`: переход на модуль, SIGQUIT ловится, `app_abort_flush` (flush recovery SIGNAL/EOF перед возвратом по failed/quit с сигналом/ошибкой вывода), read-ошибка → failed/quit, `enter_screen` ставит `bracketed` сразу после записи `?2004h` (частичный вход не оставляет bracketed paste). `tty_main.c`: проверка `isatty(0) && isatty(1)` для TUI-режима; дочерние спавны clip/print/elevate сбрасывают сигналы.

**Тесты.** `test_tty_app.c`: `PartialEnterLeavesBracketedOff`, `HupDuringPaintFlushesRecovery`, `WriteEpipeFlushesRecovery`, `ReadErrorFlushesRecovery`, `SigquitFlushesAndQuits`, `SigpipeIgnoredAfterInit`, `ChildResetSignalsRestoresDefaults`; `WriteFailureStopsTheLoop` изолирован по recovery-каталогу. WSL Debug: `ctest -L tty` 13/13, `fs_policy_tty`/`test_hermetic` passed. Termios-верификация и `poll` на реальном tty — code-review + live-стенд (tmux/HUP).

## 2026-12-26 — T6: ограниченные/отменяемые ожидания, лок-таймауты, синхронные дети

**Правка.** `tty_elevate.c`: `poll` родителя всегда конечный (250 мс с pidfd, 25 без), общий дедлайн 10 мин, отмена по `tty_signal_quit_pending()`; после цикла bounded reap `elev_reap_child` (ожидание wait_ms → SIGTERM → grace 2 с → SIGKILL → финальный bounded wait 2 с); после `response_full` reap 3 с; при отмене/дедлайне результат `FAILED` с errno `EINTR`/`ETIMEDOUT`, родительский cleanup сокета всегда; в `tty_session_elevate_answer` отдельные сообщения timeout/cancel. `child_read_answer` — `ppoll` с маской (сигналы заблокированы до входа, разблокируются на время ожидания) + 500-мс тик, гонка «флаг→poll» закрыта. `tty_file_io.c`: `lock_dir`/`lock_path` используют `flock(LOCK_NB)` в цикле с 10-мс backoff и бюджетом 1000 мс (`tty_file_lock_acquire_timeout` для тестов), таймаут → false/«lock unavailable»; `tty_main.c`: `commit_exit` после `leave_screen`. `tty_exec.{c,h}`: `tty_exec_wait` прерывается по quit/stop-флагам, добавлен `tty_exec_wait_reap` для финального reap; clip/print exec-циклы проверяют флаги, режут/ждут с `wait_reap`; `drain_and_dispatch`/`dispatch_popped` не разбирают typeahead при поднятом quit/stop-флаге; `tty_decode_reset_input` дополнительно сбрасывает очередь событий (typeahead не исполняется после suspend).

**Тесты.** `test_tty_file_io.c`: `LockAcquireTimeoutWhenHeld`. `test_tty_elevate.c`: `DebugReapWaitsForChildExit`, `DebugReapEscalatesToKill` (TERM-ignoring child, ~2 с). `test_tty_app.c`: `SyncExecWaitAbortsOnQuitFlag`. WSL Debug: `ctest -L tty` 13/13, `fs_policy_tty`/`test_hermetic` passed. Живой sudo/отмена — live-стенд.

## 2026-12-26 — T7: файловое чтение/атомарная запись/recovery-файлы

**Правка.** `tty_file_io.c`: чтение открывает с `O_NONBLOCK`, `tty_file_read_bytes` отвергает не-`S_ISREG` (`EISDIR`/`EINVAL`) — FIFO/каталог/устройства не блокируют; короткое чтение (`n==0` до заявленного размера) → `EIO` в `read_bytes`/`read_limited`/`read_prefix`; `tty_recovery_load` передаёт в `parse_header` фактически прочитанный `len` вместо устаревшего `st.size`. `created`-флаг в `write_atomic_ex`/`private`: `unlink(tmp)` только после успешного `mkstemp`; новые швы `tty_file_debug_set_{read_cap,mkstemp_fail,remove_fail,move_fail}`. Метаданные обычного atomic save: `fchown` к uid/gid цели и best-effort копирование xattr (Linux `flistxattr/fgetxattr/fsetxattr`, macOS-ветка) до финального `fsync`; контракт `tty_file_io.h` описывает best-effort и разрыв hardlink. `tty_file_make_dirs(path,0700)`: `lstat` финального компонента — настоящий каталог, владелец euid, mode ровно 0700 (существующий 0755 не chmod'им, false). `tty_recovery.c`: `tty_recovery_begin` показывает notice при отказе каталога; cleanup/scan работают только с именами `rec-<pid>-<unix>[-<n>].tcr*` (чужие файлы не трогаются); не retire'ят live-контейнер (проверка `container_is_live` перед invalid/unsupported); `tty_recovery_drop` при неудаче remove/retire ставит `rec_drop_pending` и повторяет в `tty_recovery_tick` (сбрасывается успешным flush/end).

**Тесты.** `test_tty_file_io.c`: `NonRegularFilesRejected`, `ShortReadIsError`, `MkstempFailureKeepsTemplateFile`, `MakeDirsPrivateChecks`, `AtomicWritePreservesXattr` (Linux). `test_tty_recovery.c`: `LoadRejectsTruncatedBody`, `LiveUnsupportedContainerNotRetired`, обновлены `CleanupQuarantinesAndSweeps`/`CleanupSweepsOrphanLocks`/`ClaimSourceRejectsLiveOwner` под канонические имена и чужие файлы. `test_tty_app.c`: `RecoveryDropFailureRetriesOnTick`, `NonPrivateRecoveryDirDisablesRecovery`. WSL Debug: `ctest -L tty` 13/13, `fs_policy_tty`/`test_hermetic` passed. ASan — на конец P2-блока/прохода.

## 2026-12-26 — T8: Save As без преждевременной мутации; recovery-локи без TOCTOU

**Правка.** `tty_session.{c,h}`: `tty_session_save_as(path, enc, bom, eol)` — сериализация с выбранными опциями и запись по целевому пути, сессия принимает путь/опции только после OK/NOT_DURABLE (NOT_DURABLE обновляет путь/`disk`, оставляет dirty/recovery); `session_handle_write`/`session_serialize_write`/`elev_request` общие для save и save_as; при NEED_ELEVATE путь/опции хранятся в `TtyElevPending.pending_*` (поля `restore_save_as/old_*` удалены), `tty_session_elevate_enter` больше не снимает rollback-снимок, `tty_session_elevate_answer` использует pending для сериализации и применяет его на успехе/NOT_DURABLE; `tty_prompt.c` `save_as_commit` переведён на `tty_session_save_as`. Recovery: `tty_recovery.c` — постоянный `recovery.lock` в каталоге (`rec_dir_lock`, bounded через T6) сериализует claim/cleanup/claim_source; `tty_recovery_release` и `rec_source_release` больше не удаляют `.tcr.lock` (их убирает cleanup как orphan); `claim_source` берёт dir-lock вокруг создания/лока; `tty_recovery_cleanup` выполняет sweep/retire под dir-lock и не retire'ит живой контейнер (уже в T7).

**Тесты.** `test_tty_app.c`: `ElevateSaveAsKeepsCommittedPathUntilConfirm` (во время диалога сессия на старом пути; recovery-заголовок смотрит на старый путь/baseline; cancel не меняет сессию), `ElevateSaveAsCommitsPendingPathOnConfirm` (подтверждение применяет новый путь, clean). `test_tty_recovery.c`: `ReleaseLeavesLockForCleanup`; существующие lock/cleanup/scan тесты проходят под новой семантикой. WSL Debug: `ctest -L tty` 13/13, `fs_policy_tty`/`test_hermetic` passed.

## 2026-12-26 — T9: elevated save — xattr сверяется по обновлённому списку temp

**Правка.** `tty_file_io.c`: после удаления лишних xattr с temp `elev_copy_xattrs` перечитывает список имён через `xattr_list_alloc` и сверяет наборы/значения уже по обновлённому `tnames` (старый список освобождается); добавлен публичный `tty_file_elev_copy_xattrs(base_fd, temp_fd, &err)` (Linux; стаб ENOSYS), policy-списки обновлены.

**Тесты.** `test_tty_elevate.c`: `XattrCopyRefreshesTempList` — base `user.base=v`, temp `user.base=v` + лишний `user.extra=x`; helper возвращает true, `user.extra` удалён, `user.base` совпадает. WSL Debug: `test_tty_elevate`, `fs_policy_tty` passed.

## 2026-12-26 — T10: C1/DCS/APC/PM/SOS, CRLF, NUL, строгий UTF-8 в CONFIRM

**Правка.** `tty_decode.{c,h}`: распознаются C1-контролы (raw `0x80..0x9F` и UTF-8 `C2 80..9F`, включая разрез между feed): `0x9B` CSI, `0x9D` OSC (канонизируется в `ESC]…ST`, `0x9C` завершает), `0x90/0x98/0x9E/0x9F` — DCS/SOS/PM/APC; 7-битные `ESC P/X/^/_` входят в `str_skip` (проглатывание до `ST`/`ESC \`), `ESC \` вне последовательности игнорируется; `osc_skip`/`str_skip`/`csi_drop` чистятся `reset_input`; CRLF: флаг `prev_cr` подавляет LF после CR (один ENTER, в т.ч. через границу feed); NUL (`0x00`) проверяется раньше `c <= 0x1A` и даёт задуманный `TEXT ' ' + CTRL`, а не Ctrl+`` ` ``. `tty_keys.c`: `tty_ev_first_cp` — строгий UTF-8 (continuation, overlong, суррогаты, диапазон; мусор → 0, CONFIRM его не принимает).

**Тесты.** `test_tty_decode.c`: `C1CsiOscAndDcsConsumed` (raw CSI/OSC, DCS 8-бит и 7-бит, APC/PM/SOS), `Utf8C1ControlsConsumed` (включая разрез `C2`/`9B`), `CrLfSingleEnter`, `NulIsCtrlSpace`; обновлён `EnterTabBackspace` под один ENTER на CRLF. `test_tty_app.c`: `ConfirmRejectsOverlongUtf8` (overlong `y`/`9` не подтверждают quit). WSL Debug: `ctest -L tty` 13/13, `fs_policy_tty`/`test_hermetic` passed.

## 2026-12-26 — T11: OSC 52 кап, привязка paste к поверхности, незакрытая paste, `text_out`

**Правка.** `tty_clip.{c,h}`: `TTY_CLIP_OSC52_MAX_BYTES` (256 КиБ), `tty_clip_osc52_publish_ok`, шов `tty_clip_debug_set_osc52_max`; `tty_app.c` `clip_publish` пропускает OSC 52 выше порога, всё равно вызывает exec-бэкенд, при обоих отказах — notice `clipboard: selection too large for the terminal`. `BrdTtyApp`: `mb_gen` (инкремент в `tty_minibuf_begin/close`), `paste_target_{mode,pane,gen,doc_id}`; `tty_app_paste_target_alive`; `start_paste` запоминает цель, `EV_OSC52` и таймаут 300 мс вставляют только при живой цели; закрытие prompt очищает pending для PROMPT. Незакрытая bracketed paste: `tty_decode_paste_expire` (выдаёт `paste_hold`, затем `PASTE_END`), `paste_last_us` обновляется на `PASTE_BEGIN/PASTE`, `tty_app_iterate` финализирует через `TTY_PASTE_IDLE_US` (2 с), `app_idle_ms` считает оставшийся idle; `paste_chunk` при `!paste_on` сразу выходит (после cap/OOM не спамит/realloc). `tty_render_text_out` проверяет `tty_paint_cp_safe` (управляющие → `?`).

**Тесты.** `test_tty_clip.c`: `Osc52PublishLimit`. `test_tty_app.c`: `LargeCopySkipsOsc52` (OSC пропущен, exec получил байты; notice при отказе exec), `PastePendingDroppedAfterPromptCloses` (закрытие prompt, открытие prompt, смена документа), `UnterminatedPasteFinalizesOnIdle` (<2 с держится, ≥2 с финализирует, следующий ввод обычный), `PasteChunkAfterCapIgnored`, `RenderTextOutRejectsControls`.

**Итоговый гейт.** WSL Debug (`/home/admin/b4-tty`): `ctest -L tty` 13/13, `fs_policy_tty`/`test_hermetic` passed. WSL ASan (`/home/admin/b4-tty-asan`): `ctest -L tty` 13/13. Все срезы T1–T11 (4 P1, 14 P2, 16 P3) закрыты; live-пункты (sudo/use_pty, tmux-разрывы, macOS poll, реальные терминалы) остаются на стенд.

## 2026-12-29 — Live-приёмка TTY-аудита 25.12 (WSL + WT)

**Стенд.** WSL Ubuntu-24.04, `/home/admin/b4-tty/br4` (Debug, HEAD `150f6496`), tmux 3.4, `sudo 1.9.15p5` с `Defaults use_pty`. Elevated-сценарии прогонялись под временным пользователем `ttytest` (группа sudo, пароль) и копией бинаря `/usr/local/bin/br4-acc`; `XDG_CONFIG_HOME`/`XDG_STATE_HOME` изолированы в `/tmp/b4acc/*`. Целевые файлы — `/etc/bred4_acc_*.conf` (`root:root 0644`). После прогона временный пользователь, бинарь и файлы удалены.

**CLI и файлы.** `br4 file | cat` → rc 1, `br4: stdin and stdout must be a terminal`, alt-screen не включается. `--print` с ESC-путём → stderr санитизирован: в hex нет `0x1b`, в тексте `no\x1b]52;c;eA==\x1b\`. FIFO: `br4 /tmp/b4acc/fifo` сразу (`timeout 5` не сработал) даёт `Cannot open file (system error 22)`, `flo exit: 0 live blocks, 0 bytes`. NOT_DURABLE (каталог цели `0300`): Ctrl+S обновляет файл (`Xabc`), показывает notice `Saved but directory sync failed; file may not be durable`, документ остаётся dirty (Ctrl+Q → `[Modified] Save changes?`), recovery `.tcr` создаётся через 3 с и сохраняется после NOT_DURABLE; после `chmod 0700` повторный Ctrl+S убирает `.tcr` (`.tcr.lock` остаётся до cleanup), Ctrl+Q выходит без confirm. Hardlink-save: `h1` получил новый inode (`NEWold`), `h2` остался `old` (inode прежний).

**Сигналы, режимы, парсер.** SIGHUP с dirty-документом: `flo exit: 0`, recovery `.tcr` содержит `HELLOabc`, `stty` после возврата шелла — `icanon/echo`; повторный запуск того же файла показывает Recovery-диалог (`Restore/Discard/Cancel`, путь, размер, время, `Disk: unchanged since the snapshot`). SIGTSTP + `fg`: recovery записан на suspend, после `fg` экран и ввод работают, после Ctrl+Q `stty` — `icanon isig ixon echo`. tmux-разрез CSI: `ESC[` → пауза 120 мс + `resize-window` + `200~HELLO` + пауза + `201~` → файл `HELLO` (не текст). Разрез OSC 52 (`ESC]52;c;aA==BEL`) и OSC 10 (`ESC]10;redST`) с паузами 120 мс → в документ попал только следующий `Z`. DCS/APC/PM/SOS (7-бит), raw C1 (`0x9B`, `0x90`), UTF-8 C1 (`C2 9B`, `C2 90`) через tmux `send-keys -H` → документ `aZ`, payload не протёк. Незакрытая paste `ESC[200~abc` через 2 с: Ctrl+S сохранил `abc`, Ctrl+Q вышел. Ctrl+A/Ctrl+C на 500 КБ файле: notice `clipboard: selection too large for the terminal` появился за 118 мс, процесс жив и отвечает.

**Elevated save (`sudo`/`use_pty`).** Ctrl+S по root-owned файлу → `Save with administrator rights? [y/N]` → `y` → `[sudo] password for ttytest:` → пароль → child-промпт `Full path: ... / Size: ... / Action: replacing existing file / Continue? [y/N]` → `y` → файл записан (`root:root 0644`), сокет-каталог `/tmp/bred4-elevate-*` убран; затем SIGTSTP + `fg` и Ctrl+Q: экран/ввод восстановлены, `stty` чистый, `flo exit: 0 live blocks, 0 bytes`. `Ctrl+C` на sudo-приглашении → `ERROR Cannot save file: sudo authentication or execution failed`, файл не тронут, parent жив; `n` на child-приглашении → `Save cancelled`, файл не тронут, parent жив. `SIGTERM` parent'у на sudo-приглашении и на child-приглашении → br4 завершился за ~155 мс, дочерний sudo/root-ребёнок убран, файл не тронут, `stty` восстановлен. `use_pty off` (временный `Defaults:ttytest !use_pty` в `/etc/sudoers.d`) — happy path с паролем и child-`y` тоже прошёл. Таймаут elevated (10 мин): на 600-й секунде br4 вернулся в TUI (dirty, recovery `.tcr` записан), sudo/root-ребёнок убран, сокет-каталог удалён, цель не тронута; 7-секундный notice `elevated save timed out; nothing was saved` к моменту съёмки экрана уже истёк; выход через Esc/Ctrl+Q/`n` — `flo exit: 0 live blocks, 0 bytes`.

**Recovery параллельно.** Два br4 с `r1.txt`/`r2.txt` и разными правками (`AAA`/`BBB`): два `.tcr` с разными pid, оба живы. После HUP первого Recovery-список в третьем экземпляре показывает только `r1.txt` (живой `r2` пропущен scan), контейнер `r2` остаётся на диске и не retire'ится; после HUP второго список показывает оба (`r2.txt`, `r1.txt`, размер/время), `flo exit: 0` у обоих.

**OSC 52 WT-direct.** Windows Terminal 1.25: `wt.exe -w -1 new-tab --title BR4-WT wsl.exe ... br4 /tmp/b4acc/wt.txt`, затем PowerShell `keybd_event` Ctrl+A/Ctrl+C при активном окне → `Get-Clipboard -Raw` вернул `WTCLIP-123` (буфер до теста — `SENTINEL-BEFORE`); Ctrl+Q закрыл br4 и вкладку без dirty/recovery-мусора.

**Итог.** Live-проверки T1–T11 на WSL/WT прошли, регрессий не выявлено; не выполнялись только macOS-сборка/`poll` на устройстве (другая машина) и настоящий ssh-разрыв (разрез проверен паузами + resize в tmux). Временные `ttytest`, `/usr/local/bin/br4-acc`, `/etc/bred4_acc_*.conf`, `/tmp/b4acc` и sudoers drop-in удалены.

## 2026-12-29 — Приёмка skill tty-audit на базе аудита 2026-11-23

**Метод.** Слепой прогон skill `.agents/skills/tty-audit` на коммите `7d55ede0` (родитель `a20e4ad4`, которым добавлен старый отчёт `audit_tty_2026-11-23.md`): `git archive` в отдельный снимок без `.git` и без старого отчёта; в тестовую копию `SKILL.md` удалены утечные разделы `Что уже закрыто` и `Приёмка самого skill`. Три изолированных субагента: A и B — свежие проходы по инвариантам, C — слой-ориентированный вариант с тем же объёмом файлов (терминал/рендер → ввод/UI → сессия/файлы → дети/OS); доступ только к снимку, без git и основного репозитория. База WSL: Ubuntu 24.04, gcc 13.3.0, cmake 3.28.3; в `7d55ede0` из git-архива не хватало трёх сгенерированных `brd_lex_vm_blob_{cpp,php,md}.c` (добавлены позже, к tty не относятся) — скопированы из ближайших последующих коммитов; GCC 13 даёт новые `-Werror`-предупреждения, в тестовом снимке `-Werror` заменён на `-Wno-error`; `ctest -L tty` 9/9 passed. Полный `ctest -LE perf` не гонялся.

**Результаты прогонов.** A: 20 находок (4 P1 / 5 P2 / 11 P3), 10 E3, 10 Suspected, ledger 33 источника (17 `.c` + 16 `.h`) + 12 tests/policy, 102 tool uses, 5,67M токенов, 796 с. B: 21 (2/11/8), 7 E3, 10 Suspected, 17 `.c` + headers/tests, 102 tool uses, 6,50M токенов, 1076 с. C: 27 (3/12/12), 5 E3, 12 Suspected, 42 (17 `.c` + 16 `.h` + 9 tests), 170 tool uses, 18,09M токенов, 1356 с. Все — статические E2, покрытие полное.

**Recall (старый отчёт: P1 A1 + P2 A2–A14).** Старый P1 (OSC 52 query недостижим) найден всеми по классу (1/1), но все три понизили его до P2 по актуальной шкале severity. Старые P2: A — 4/14 (A8, A9, A14, A15; 29%), B — 7/14 (A2, A3, A8, A9, A12, A14, A15; 50%), C — 8/14 (A4, A8, A10, A11, A12, A13, A14, A15; 57%); объединение 11/14 (79%). Не найдены никем три старых P2: A5 (goto не снимает selection/BLOCK/goal), A6 (рост гуттера не пересчитывает `vp.cells`), A7 (resize-shrink не удерживает каретку). Старые P3: A 3/15 (A20/A22/A27), B 2/15 (A20/A22), C 3/15 (A17/A20/A22).

**Precision.** Новые классы вне старого отчёта проверены по коду: A 12/12 (TTY-01 statusline raw C0 injection P1; TTY-06 content C0/C1; TTY-08 SIGPIPE; TTY-09 незакрытый OSC; TTY-10 popen/shell/PATH; TTY-11 SIGTSTP; TTY-12 tcsetattr read-back; TTY-13 overlay C1; TTY-15 partial enter bracketed; TTY-17 read/wait seam; TTY-18 CSI R→F3; TTY-20 seq_len uint8), B 12/12 (TTY-01; TTY-03 content C0/C1; TTY-06 idle-flush partial CSI/OSC; TTY-08 SIGPIPE; TTY-09 clipboard wait; TTY-10 popen/stderr; TTY-12 cut без OSC 52; TTY-14 SIGTSTP; TTY-15 overlay C1; TTY-17 NUL; TTY-18 history Up; TTY-20 Open Recent click), C 15/16 (F-01 paint guarded-EL стирает хвост строки после blank gap — новый P1, подтверждён трассировкой; F-07 save stats; F-09 cut; F-12 clipboard wait; F-14 content C0/C1; F-17 utf8_basename `/`; F-18 history; F-19 startup gutter=off; F-20 tiny geometry; F-21 signal cleanup; F-23 empty BEL OSC52; F-24 seq_len; F-25 hist_push UTF-8; F-26 CRLF; F-27 hidden menu items). Опровергнуто в C F-03: реальный дефект NUL есть (мёртвая ветка → Ctrl+``` ` ```, P3), но заявленные P1 и «тест `CtrlLetterNormalization` детерминированно падает» ложны — baseline `test_tty_decode` 17/17 проходит, потому что `rec_expect_text` вызывается после последней `ASSERT_EQ` и `s.fail` дальше не проверяется. Основной шум — severity: A поднял старые A14/A15/A22 до P1, B поднял A22 до P1, C поднял A8 и F-03 до P1; старый P1 A1 все понизили до P2.

**Repeatability (порог задан до сверки: 100% совпадение P1-классов/приоритетов; для P2 ≥75% объединения или ≥11/14 старых).** FAIL: P1-наборы A {statusline injection, atomic symlink, event queue, unsolicited OSC 52} и B {statusline injection, unsolicited OSC 52} совпали на 2/4 (50%); старые P2 между A и B — 4/14 (29%), от объединения найденных ими 7 классов — 4/7 (57%); новые классы — 6 общих из 18 (33%). Ядро высокорисковых классов совпадает хорошо (statusline injection, unsolicited OSC 52, atomic save, event queue, content C0/C1, SIGPIPE, popen, SIGTSTP, overlay C1, status OOB, erase reverse, Save As path); расходятся UI/layout edge-классы и приоритеты.

**Shape (invariant A/B vs layer C).** C нашёл больше (27 против 20/21) и выше recall старых P2 (8/14 против 7 и 4), плюс уникальные A4/A10/A11/A13 и P1 F-01; но потратил 18,09M токенов против 5,67M/6,50M (~2,8–3,2×) и 1356 с против 796/1076 — равный бюджет не был выдержан; на 1M токенов invariant-прогоны эффективнее (старых P2: A 0,71, B 1,08, C 0,44). Invariant-прогоны нашли statusline injection P1 (C пропустил), A2/A3 (B), A9 erase-reverse (A/B; C пропустил), плюс parser/edge-классы; слойный — layout/UI/session-классы. Вывод: гибрид — invariant-проходы как основа + короткий слой/остаточный проход по каждому модулю с фокусом на layout/UI/session state; при равном бюджете invariant предпочтительнее.

**Рекомендации skill.** (1) Убрать утечку `Что уже закрыто`/счётчиков из боевого skill (вынести в отдельный документ). (2) Добавить инвариант layout/viewport/UI-state (gutter growth/off, resize-shrink reveal, goto selection/goal, tiny geometry) — A5/A6/A7 не нашёл никто. (3) Усилить I3/I5: split UTF-8, idle-flush частичных CSI/OSC, ESC ESC, NUL, CRLF, незакрытый OSC. (4) Дополнить I6 statusline/именем/message как источником C0/DEL/C1, content C0/C1, overlay C1, seq_len >255. (5) Дополнить I8: Save As поверх существующего, commit пути после успеха, `BrdSaveStats`, disk baseline. (6) I7/clipboard: Cut публикует clipboard, Copy exec-фолбэк, без popen/shell/PATH, bounded wait. (7) Mode gate для paste и mouse-кликов (menubar/статус/разделитель). (8) Остаточный проход обязателен для каждого модуля/файла; правило «находка — проверенный факт, а не предполагаемое падение теста» (урок F-03). (9) Приёмка: фиксировать бюджет токенов/времени до прогона, 2 invariance + 1 layer с лимитом, сверять recall по классам и severity отдельно.

**Вердикт и артефакты.** Skill полезен, но не откалиброван: recall старых P2 29–57% (объединение 79%), старый P1 только по классу и с понижением до P2, repeatability FAIL по порогу, precision высокая (A/B 100%, C 96%); нужен повторный слепой прогон после доработки. Отчёт и полные прогоны — `docs/notes/audit_tty_skill_acceptance_2026-12-29/{report,runA,runB,runC}.md`; снимок `7d55ede0` и временная WSL-сборка после сверки удалены.

## 2026-12-29 — Улучшение skill tty-audit по итогам приёмки

**План и аудит плана.** По результатам приёмки составлен `docs/notes/plan_tty_audit_skill_improvements_2026-12-29.md`; независимый аудит плана — `docs/notes/audit_plan_tty_audit_skill_improvements_2026-12-29.md` (approve-with-changes: P1 4, P2 10, P3 3 — mode gate для paste/menubar, ownership I6/I7/I8/I9, конфликт I11/I8, потеря методики приёмки, порядок/приоритеты, фактические ошибки про гуттер и `docs/keys.md`, бюджет/гигиена снимка, верификация). План доведён до ред. 2 со всеми правками и разбит на срезы S1–S7 с acceptance-критериями.

**Правки skill.** `.agents/skills/tty-audit/SKILL.md`: удалены утечные разделы `Что уже закрыто` и `Приёмка самого skill` (ссылки на `audit_tty_2026-11-23`, счётчики 1 P1/14 P2); добавлен инвариант **I11** (layout/viewport/UI geometry: ширина гуттера по фактической формуле 99→100/999→1000, settings `gutter=off`/wrap/invisibles, resize-shrink reveal, GoTo selection/BLOCK, tiny geometry, клики статуса/разделителя, ownership против I6/I8); в **I1** добавлен mode gate для paste и mouse-кликов в MENU/SETTINGS/CONFIRM/PROMPT/CONFIRM; порядок проходов стал `I10 → I8 → I1 → I11 → I6 → I5 → I3/I4 → I2 → I7 → I9`; приоритеты переписаны на 8 пунктов (добавлены I11 и clipboard parity). Усилены: **I3/I5** (split UTF-8, idle-flush только одиночный ESC, ESC ESC, NUL→Ctrl+Space, CRLF→один Enter, незакрытый/переполненный OSC, CSI R не F3); **I6** (statusline/имя/`a->msg`/completion/Open Recent/поисковый запрос как источники C0/DEL/C1, content C0/C1, overlay C1, кластер любой длины без молчаливого обрезания, OSC 52 предел/проверяемый успех); **I7/I8/I9** (clipboard-helper без shell/PATH, изоляция stdio, fd/reap, payload; `Save As` overwrite/commit после успеха, неудачный quit-confirm `y` не молчит, `BrdSaveStats`, `disk` baseline, owner/xattr/symlink/0700/0600, Cut публикует clipboard; bounded wait/kill+reap); обязательный остаточный проход по каждому файлу реестра (не только <2 инвариантов) с `not reviewed` при исчерпании; правило про «существующий тест падает» только после запуска/Suspected; severity-строка про управляющие байты расширена источниками.

**Методика приёмки.** В `docs/notes/audit_tty_skill_acceptance_2026-12-29/report.md` добавлен раздел `## Повторная приёмка (методика)`: recall/минимальная версия I1/I6/I8/I10, precision-критерий, repeatability-пороги (P1 100%, P2 ≥75% объединения), shape при равном бюджете, состав 2 invariant + 1 layer, гигиена слепого снимка (без `.git`, `docs/notes/audit*`, `*acceptance*`, `handoff/`, `memo/`, runs), пометка same-base как regression/overfitting, а не blind.

**Проверка.** `SKILL.md` — 380 строк / 30 009 Б (бюджет ≤400 строк / ≤32 КБ); forbidden strings (`2026-11-23`, `audit_tty_2026-11-23`, `handoff_t5_2026-11-23c`, `Что уже закрыто`, `1 P1`, `14 P2`) отсутствуют; обязательные заголовки/clauses/порядок/приоритеты проверены `rg`; `git diff -- src tests` пуст; `git diff --check` чистый; изменены только `.agents/skills/tty-audit/SKILL.md`, план/аудит/отчёт и эта запись. Коммит и push выполнены.

## 2026-12-29 — Подготовка релиза 0.4.0 без тега

**Объём и решение.** По обсуждению с автором: следующая версия — **0.4.0** (minor, с 0.3.3 накопились пользовательские вещи — Win32 find-highlight, апдейтер с подписью/attestation, CFG — плюс TTY/Win32 hardening); untracked `docs/notes/audit/audit25.12.26/` закоммичены отдельно (`62be8cb3`); тег `v0.4.0` пока не ставится, только подготовка. С момента `v0.3.3` — 74 коммита.

**Версия и release notes.** `CMakeLists.txt` → `project(bred4 VERSION 0.4.0)`; `.github/ISSUE_TEMPLATE/beta_feedback.yml` 0.4.0; `memo/facts-windows.md` (версия и `VERSIONINFO` факты) 0.4.0; `.github/workflows/release.yml` — блок `**In this build**` переписан под 0.4.0 (find highlighting, автоматические обновления, безопасность обновлений/сохранений, hardening `br4`, надёжность файлов/recovery) и обёрнут в обязательные маркеры `<!-- bred4:update-notes -->` / `<!-- /bred4:update-notes -->` (до этого маркеров в теле релиза не было — первый релиз с апдейтером).

**Release-баги (GCC Release).** Свежее WSL Release-дерево поймало два Release-only `-Werror` в TTY-слое: `tty_file_io.c:433` `(void)fchown(...)` → `-Werror=unused-result` (заменено на присваивание с `(void)chown_rc`); `tests/test_tty_term.c` `posix_openpt/grantpt/unlockpt/ptsname` без feature-макросов → `-Werror=implicit-function-declaration` (добавлены `_XOPEN_SOURCE 700`/`_DEFAULT_SOURCE`). Коммит `8e0a791e`, запушен.

**Гейты.** `gate.bat release`: Debug **85/85** + perf **6/6**, ReleaseStatic **85/85** + perf **6/6**, skip'ов нет. WSL Ubuntu 24.04 свежее Release-дерево `/home/admin/bred4-release-040`: `ctest -LE perf` **68/68** (tty 13/13, fs_policy_tty/test_hermetic passed; 164.56 с). `VersionInfo` `build/ReleaseStatic/bred4.exe` — **0.4.0 / 0.4.0**, `Bred4 text editor`.

**Осталось после решения автора.** Тег `v0.4.0` не создан; публикация, подпись `bred4-win64.manifest` (`tools/sign_release.ps1`, пароль ключа интерактивно) и реальная цепочка attestation+подпись/E2E — после отдельного go на тег. Рабочее дерево чистое, `main == origin/main`.

## 2026-12-29 — Релиз 0.4.0

**Тег и публикация.** Создан и запушен annotated tag `v0.4.0` → `7c124b6eef7873b189ff3e0ac36ef05152e95fd0`. Release run `52525343747` — **success** (version/linux/windows/publish); https://github.com/Klug76/bred4/releases/tag/v0.4.0 — `Bred4 0.4.0`, prerelease. Ассеты: `bred4-0.4.0-windows-x64.exe` (6 834 176 Б, sha256 `45518f965328d31113b24f66c2e8552cf41eec65b46d23111ab6ec9dd30180d2`), `bred4-0.4.0-linux-x86_64.tar.gz` (5 389 347 Б, sha256 `83e4f60dba8dc5856b252e7728beac943addb4252dbfda88c67c8e8a3bd71de2`). Скачанный exe: VersionInfo **0.4.0 / 0.4.0**, `Bred4 text editor`; Linux-архив: `br4` 6 670 640 Б исполняемый, максимум `GLIBC_2.34` (пол ≤ 2.35). Тело релиза содержит маркеры `<!-- bred4:update-notes -->` и финальные краткие заметки.

**Подпись апдейтера.** `tools/sign_release.ps1` на Windows PowerShell 5.1 падал после успешной проверки attestation на `$sha.ComputeHash($exePath)` (строка вместо `byte[]`) — фикс `13e49d6f` (`[IO.File]::ReadAllBytes`). После фикса: attestation verified (build/signer workflow `release.yml@refs/tags/v0.4.0`, source digest `7c124b6e`, ref `refs/tags/v0.4.0`), загружены `bred4-win64.manifest` (220 Б) и `bred4-win64.manifest.sig` (64 Б); манифест: version `0.4.0`, asset `bred4-0.4.0-windows-x64.exe`, size 6 834 176, sha256 `45518f96…80d2`. В релизе четыре ассета.

**macOS.** Tag-run `52525343575` — **failure**: `tests/test_tty_term.c` с `_XOPEN_SOURCE 700` скрывал `clock_gettime_nsec_np`/`CLOCK_UPTIME_RAW` в `utest.h` на Darwin. Фикс `a946c3c9`: glibc feature-макросы только под `#if !defined(__APPLE__)`; в WSL Release `test_tty_term` 4/4 (включая `RawModeOnPty`) перепроверен. Перезапуск `macos-release.yml` через `workflow_dispatch` с `main` (version `0.4.0`) — run `52526555273`, на момент записи **queued** на `macos-latest` (артефакт `bred4-0.4.0-macos` пока не создан); ассеты релиза от него не зависят. `main` после тега содержит `a946c3c9`, `13e49d6f`; рабочее дерево чистое, `main == origin/main`.

## 2026-12-29 — Баг апдейтера: `.old-*` остаётся после elevated-обновления в Program Files

**Находка ручной приёмки.** UAC-обновление искусственной `0.3.2` → `0.4.0` в `C:\Program Files\Bred4ManualTest\` прошло штатно (`update: manifest v0.4.0 verified`, `installed v0.4.0 (elevated)`, `restart required`, после перезапуска `on disk 0.4.0`), но в каталоге остался `bred4.exe.old-010a94524cac` (6 774 272 Б). В temp-каталоге `.old-*` чистился следующим стартом; в `Program Files` — нет: `win_file_replace_exe` не может удалить запущенный образ при swap (`win_file_io.c:276`), а следующий старт идёт без прав администратора, и `win_file_cleanup_update_files`/`sweep_kind` (`win_update.c:1062`, `win_file_io.c:137`) молча не может удалить файл по ACL. Следующее elevated-обновление сможет его подмести, но до этого файл остаётся неограниченно долго; расходится с T20 «`.old-*` убирается следующим стартом».

**Документ.** Описание без фикса — `docs/notes/bug_old_exe_cleanup_after_elevated_update_2026-12-29.md` (симптом, условия, лог, причина, влияние, возможные направления и тест-план). Код не менялся.

## 2026-12-29 — Фикс очистки `.old-*` после elevated-обновления (VM-проверка)

**План и аудит.** По багу `docs/notes/bug_old_exe_cleanup_after_elevated_update_2026-12-29.md`, внешнему ревью и грилингу Q1–Q5 составлен `docs/notes/plan_old_exe_cleanup_fix_2026-12-29.md`; независимый аудит — `docs/notes/audit_plan_old_exe_cleanup_fix_2026-12-29.md` (approve-with-changes: P1 2, P2 5, P3 1). В ред. 2 учтено: фикс действует только в сборках, его содержащих (переход `v0.4.0 → первый фикс` оставит один `.old-*` до следующего elevated-обновления); планирование пробуется после любого неудачного `DeleteFileW`, успех только elevated, обычный путь — DEBUG; точная семантика hook/`*err`; полный список правок T20/PLAN/update-plan/plan_remaining/bug-дока; порядок gate → VM → docs/commit; исполнимый VM-runbook; stale `PendingFileRenameOperations`; дополнительные тесты/сбросы швов.

**Код и тесты.** `win_file_io.{c,h}`: после swap при неудачном `DeleteFileW(old_path)` best-effort `MoveFileExW(old_path, NULL, MOVEFILE_DELAY_UNTIL_REBOOT)` через `schedule_reboot_delete` (INFO при успехе, DEBUG при ошибке; результат обновления/`out_err` не меняются); имена `.old-<suffix>`/`.new-<suffix>`, lock и sweep не менялись. Швы: `win_file_debug_set_old_delete_fail`, `win_file_debug_set_reboot_delete_hook`. `test_file_io_win32.c`: `ReplaceExeSchedulesRebootDeleteWhenOldLocked`, `ReplaceExeIgnoresRebootDeleteScheduleFailure`, `ReplaceExeDeletesOldWithoutScheduling`, `ReplaceExeFailedSwapDoesNotScheduleRebootDelete`, `CleanupUpdateFilesDoesNotCallRebootDelete`; fixture setup/teardown сбрасывают швы. Проверено: `test_file_io_win32` 51/51, `test.bat win32` 31/31, `gate.bat` Debug 85/85 + perf 6/6.

**VM live-прогон.** Чистый Hyper-V клон `updfix-20261229-200028-01` (локальный HTTPS-стенд с тестовым ключом и подписанным payload v0.4.0; искусственная 0.3.2 **с фиксом** в `C:\Program Files\Bred4`; UAC одобрен через `Msvm_Keyboard`). До перезагрузки: `manifest v0.4.0 verified` → `installed v0.4.0 (elevated)` → `restart required`; в `PendingFileRenameOperations` запись `*1\??\C:\Program Files\Bred4\bred4.exe.old-000bbbb910d4`; `.old-*` в каталоге присутствует, exe 0.4.0. После штатного полного `shutdown /r`: `.old-*` отсутствует, запись `PendingFileRenameOperations` для Bred4 исчезла, exe 6834176 Б / 0.4.0, повторный запуск с `BRED4_LOG=info` дал `update: on disk 0.4.0`. INFO-строка elevated-ребёнка в общий `bred4_dbg.log` не попала (лог elevated-процесса в этот файл не пишется), факт планирования подтверждён реестром. Клон удалён (`06_cleanup_clones.ps1`), freed 3,22 ГБ.

**Документация.** Обновлены T20 (`docs/REQUIREMENTS.md`), M10 (`docs/PLAN.md`), `docs/notes/app_update/bred4-update-plan.md` (§9.10/§17), `plan_remaining_2026-12-25.md`; bug-док переведён в «исправлено» с механизмом, VM-результатом и ограничением `v0.4.0 → первый фикс`; историческая `acceptance_update_stand_2026-12-25.md` не переписывалась. Внешнее ревью добавлено в `docs/notes/audit/audit29.12.26/`. Новый тег не ставился.

## 2026-12-29 — Улучшения release-skill по ретро 0.4.0

**План и аудит.** План `docs/notes/plan_release_skill_improvements_2026-12-29.md`; независимый аудит `docs/notes/audit_plan_release_skill_improvements_2026-12-29.md` — approve-with-changes (P1 2, P2 9, P3 3: порядок What's New/гейтов, проверка только `body: |`, честность macOS-preflight и привязка run к headSha, матрица selftest/CRLF, команда `cmake -D … -P`, CRLF `git diff --check`, счётчики/untracked, Debug-гейт вместо Release, handoff подписи/утверждения текста, ARCHITECTURE/facts, бюджет skill). План доведён до ред. 2 и реализован.

**Release-skill.** `.agents/skills/release-windows-tag/SKILL.md` (340 строк / 15 137 Б): в checklist/preflight добавлены blocking tails (чистое дерево, main==origin, handoff/memo, релевантные красные runs на HEAD; manual-only без run не красный); в §4 обязательный **user review gate** — агент пишет короткий What's New (3–5 пунктов), передаёт управление пользователю, в `release.yml` вставляет только утверждённый английский текст и сразу проверяет `release_notes`; в §6 после commit/push `main` и до тега macOS-preflight при изменении `src/platform/(tty|mac)/`, `src/core/`, `tests/`, `CMakeLists.txt`, `build.sh`, `tools/gen_*` — `gh workflow run macos-core.yml --ref main` с проверкой `headSha==HEAD` и ожиданием success (Debug-only; Release-sensitive — локальный mac Release); §8 подпись — handoff пользователю (скрипт спрашивает passphrase через `Read-Host -AsSecureString`), пароль не в чате/argv/файле, после завершения агент сам сверяет 4 имени ассетов, version/size/sha256 манифеста против exe и 64-байтный `.sig`. DoD обновлён (утверждённый What's New + `release_notes`).

**Механическая проверка.** Новый `tests/check_release_notes.cmake`: извлекает скаляр `body: |` шага `Publish release` из `.github/workflows/release.yml` (нормализует CRLF), требует ровно один begin/end маркер в body, падает на маркерах вне body/дублях/обратном порядке/пустой секции/отсутствии bullet (`- ` или `* `). Зарегистрирован `release_notes` в `CMakeLists.txt` (`fast;policy`, TIMEOUT 30, CMakeLists CRLF сохранён). `tests/check_policy_selftest.cmake` расширен good/bad/CRLF/`*`/missing-file/no-body/missing/duplicate markers/outside-body/reversed/empty/no-bullet кейсами с разными подстроками ошибок. `docs/ARCHITECTURE.md` и `memo/facts-windows.md` обновлены.

**Проверка.** WSL Debug `/home/admin/b4-tty`: reconfigured, `release_notes` + `policy_selftest` passed (1.36 с; policy 12). Windows Debug `gate.bat`: **86/86** (policy 12, `release_notes` passed), perf **6/6**, skip'ов нет. Direct `cmake -DBRED4_SOURCE_DIR=/mnt/e/cpp/work/bred4 -P tests/check_release_notes.cmake` — pass; selftest direct — OK. `git -c core.whitespace=cr-at-eol diff --check` чистый; `git diff -- src` пуст; новые файлы LF, CMakeLists CRLF; Release-гейт не запускался (изменение только policy/skill/docs).
## 2026-12-29 — Повторная слепая приёмка skill tty-audit (раунд 2)

**Метод.** Слепой снимок `E:/cpp/work/bred4-accept2` из `git archive` коммита `e1511efc` (`main` после 0.4.0 и фикса `.old-*`): без `.git`, `memo/`, `memo.md`, `handoff/`, `archive/`, всех `docs/notes/*audit*`, `docs/notes/*acceptance*`, `docs/notes/handoff*`; в `.agents/skills` оставлен только `tty-audit` (sha256 `2397fad0…abdd8`, 380 строк / 30 009 Б, запрещённых строк нет). Базовая линия WSL (Ubuntu 24.04, gcc 13.3.0, cmake 3.28.3): Debug build ок, `ctest -L tty` — 13/13 passed. Три изолированных субагента: A/B — по invariant-skill, C — слой-ориентированный без skill; формат и объём файлов те же, бюджет задан до старта (≤100 tool calls, ≤20 мин). Факт: A 80 calls / 5,01M токенов / 586 с; B 50 / 6,26M / 723 с; C 69 / 9,67M / 1047 с (C дороже в ~1,5–1,9× по токенам, жёсткого token-cap не было).

**Результаты прогонов.** A — 7 scored (1 P1, 3 P2, 3 P3; все E2), 4 Suspected, 21 checked (6 partial), 9 not reviewed, 1 n/a. B — 11 (1 P1, 5 P2, 5 P3; все E2), 5 Suspected, 30 checked, 1 n/a, 0 not reviewed. C — 11 (0 P1, 4 P2, 7 P3; 10 E2 + 1 E3), 3 Suspected, 30 checked, 1 n/a, 0 not reviewed. Все 29 scored-находок проверены координатором по коду снимка, ложных нет: precision A 7/7, B 11/11, C 11/11 (C F-03 — E3 с подтверждённым путём); 21 уникальный класс. Repeatability A vs B: P1 `{save stats}` — 1/1 (100%, приоритет P1) PASS; P2 A `{cut, OSC/DCS, unsolicited OSC52}` vs B (те же + `paste expiry`, `self-exe`) — 3/5 объединения = 60% < 75% FAIL; P3 — 2/6 (33%); все scored 6/12 общих. A-находки устойчивы (B нашёл 3/3 A-P2, 2/3 A-P3), но B добавил 2 P2; у A 9 файлов not reviewed, при этом `tty_app.c`/`tty_file_io.c` были помечены checked — промахи не только из-за покрытия. Shape: invariant-прогоны дешевле на токен (findings/M: A 1,40, B 1,76, C 1,14; P1+P2/M: 0,80/0,96/0,41) и взяли P1 и ядро P2; C при полном покрытии нашёл 9 уникальных классов (3 уникальных P2: dirty-confirm обходит disk-конфликт, Replace обходит recovery/соседнюю панель, stale SGR на полном repaint `2J` без `0m`), разделил с B `self-exe`, но пропустил P1 и 3 A/B-P2 (cut, unsolicited OSC52, OSC/DCS только Suspected). Вывод о гибриде (invariant-основа + короткий остаточный проход по швам save/replace/focus/repaint) подтверждён.

**Найденные дефекты (код не менялся).** P1: TTY-save выбрасывает `BrdSaveStats` (`tty_session.c` — `?`-замена/UTF-16 odd-tail без предупреждения, clean + recovery drop, в т.ч. elevated). P2: Cut удаляет без проверенной публикации наружу (`clip_publish` void, `env_clip_set` true после store); незакрытый/переполненный OSC и DCS/APC/PM/SOS глушат ввод (нет таймаута, `osc_skip` на raw `0x9C`); непрошеный/поздний OSC 52 ответ пишется в store и сбрасывает `paste_pending`; 2-секундный paste-expiry разбирает хвост вставки как клавиши; `self_exe` перед `sudo` не привязан к образу (TOCTOU при записи в путь exe); dirty-confirm `y` обходит `disk_changed`; Replace/Replace All обходит `env_on_doc_note` (rec_dirty/соседняя панель); полный repaint под оставшимся SGR reverse (E3). P3: helper'ы через `execvp`/PATH; крошечная геометрия (CUP за экраном, status-row кликается); `fchown`/xattr молча теряются; `?`-отказ OSC 52 как пустой clipboard с отключением exec-фолбэка; exec-путь без лимита payload/read-буфера; колесо над chrome скроллит активную панель; `pane ^= 1` обходит `focus_pane`; модальные оверлеи игнорируют CSI-u inline TEXT; completion не листит cwd для голого имени; live-find cache не видит range/нет repaint на ошибке unescape; print-to-file NOT_DURABLE как отказ записи; пустой OSC 52 BEL (8 байт) отвергается `len < 9`.

**Вердикт.** Precision 100%; repeatability P1 PASS, P2 FAIL (60% против 75%); skill рабочий, но до порога repeatability не откалиброван; полный отчёт — `docs/notes/audit_tty_skill_acceptance_2026-12-29/round2/report.md` (+ `runA.md`, `runB.md`, `runC.md`). Временный снимок `E:/cpp/work/bred4-accept2`, прогоны `E:/cpp/work/bred4-accept2-runs` и WSL-сборка `~/b4-accept2` после сверки удаляются.
## 2026-12-29 — План фиксов по раунду 2 tty-audit

**Составлен план.** `docs/notes/plan_tty_round2_fixes_2026-12-29.md`: 21 класс дефектов из `round2/report.md` сведён в R1–R12 (R13 — доработка skill после фиксов, отдельным этапом). Порядок: R1 (P1 `BrdSaveStats` в TTY) → R2 (dirty-confirm save обходит disk-конфликт) → R3 (Replace обходит recovery/sibling) → R4 (clipboard truth/Cut + OSC 52 ответы/отказ/пустой BEL) → R6 (незакрытые OSC/DCS + paste-expiry) → R7 (self-exe elevated save) → R8 (SGR reset полного repaint) → R5 (PATH/лимиты helper'ов + print NOT_DURABLE) → R9 (крошечная геометрия/status hit-test) → R10 (wheel/focus/modal inline text/completion/live-find) → R11 (метаданные atomic save — по решению автора) → R12 (гейты/live/docs/memo). Для каждого среза — изменения по файлам, regression-тесты, гейт. Открытые решения: Q1 (D08 paste-expiry: строгий карантин vs accepted limitation), Q2 (D07 fchown/xattr: best-effort vs fail save), Q3 (D03 эвристика OSC), Q4 (Cut только при helper exit 0), Q5 (лимиты `TTY_CLIP_MAX_BYTES`/таймаут string-состояний), Q6 (digest образа в wire elevated save). Код не менялся.
## 2026-12-30 — Ред. 2 плана фиксов TTY и аудит плана

**Внешнее ревью и грилинг.** Внешнее ревью `docs/notes/audit/audit30.12.26/br4-design-review.md` (рекомендации по paste/cut/elevation/metadata) и грилинг 30.12 закрыли все решения: paste — `PASTE_STALLED` (литеральный ввод, одиночный Esc-жест после ≥1 с тишины + 500 мс, аборт одной undo-операцией, cap/OOM rollback всего paste, постоянная подсказка в статусе, финализация в документ перед recovery-flush на сигналах/выходе); parser — 300 мс total-timeout для OSC/DCS/APC/PM/SOS/osc_skip, эвристика `ESC ]` + цифра/`?`, raw `0x9C` fix; clipboard/Cut — внутренний store это контракт, Cut не требует helper, честный статус, tmux `load-buffer -w -` первым при `$TMUX` с fallback, `TTY_CLIP_MAX_BYTES` 16 МиБ (OSC 52 256 КиБ), quit-предупреждение за latest known-failure Cut, notice при перезаписи; metadata — строгое end-state сравнение uid/gid/mode/ACL/xattr с read-back и повторной проверкой оригинала, пустой ignore-list, hardlink/special/security attrs — отказ, owner/ACL/xattr mismatch → elevated-маршрут; elevation — без self-hash, только Linux, root-owned цепочка файла и предков с ACL-проверкой (`system.posix_acl_access` xattr без libacl), RPATH/RUNPATH — build/test-инвариант, macOS — заглушка + `sudoedit`; print NOT_DURABLE — успех с warning/exit 0. План переписан в ред. 2 (`docs/notes/plan_tty_round2_fixes_2026-12-29.md`): R1→R2/R3→R4→R5→R6→R7/R8→R9/R10/R11→R12→R13(skill после фиксов). Код не менялся.

**Аудит плана.** Независимый read-only аудит — `docs/notes/audit_plan_tty_round2_fixes_2026-12-30.md`, вердикт **approve-with-changes** (P1 1, P2 11, P3 8). P1-блокер R6: декодер не получает `now_us`, `drain_and_dispatch` может не дать вызвать idle, а Esc-жест в stalled проходит через `paste_hold` как префикс closer — `paste_abort`, флашащий hold, вставил бы сам Esc; нужно передавать время/дедлайн в декодер, выбрать владельца `PASTE_STALLED`, отдельно обрабатывать Esc-жест и явно описать состояние ожидания байта после `ESC]`. P2: склейка stats с UNVERIFIED-сообщениями elevated; полный цикл `save_resume_goal`/`elev.goal` и точки сброса; маршрутизация новых причин `tty_file_write_atomic_ex` (включая print/state-файлы); двойной remap активной панели в Replace; регистрация RPATH-теста/fs-policy allowlist/проверка self-exe в верхнем слое; покрытие всех вызовов metadata-контракта и новый файл в CMake; швы cap/OOM paste и точки финализации без периодического flush; публикация Cut/Copy вне `env_clip_set`, `cut_lost` на всех путях выхода и контракт `tty_clip_exec.h`; список ломающихся существующих тестов; envp без `TMUX`/`TMUX_TMPDIR`/`TMUX_PANE` и `/opt/homebrew/bin/tmux`; фиксированный PATH ломает тестовые швы helper'ов. P3 — длина сообщений/бейдж, ветки NOT_DURABLE/симлинков, байтовые длины `?`/BEL, reset в enter/leave и точные paint-снимки, вырожденная геометрия, подсказка stalled не в `a->msg`, точки объявления helper'ов/документация/keys, policy selftest. Пауза после аудита: правки плана по замечаниям и фиксы — следующий этап.

## 2026-12-30 — TTY round 2 fixes R1–R12

**R1–R5 (save и replace).** R1: предупреждения `BrdSaveStats` (непредставимые символы/escape/odd-tail) в обычном и elevated Save, `msg` расширен; R2: dirty-confirm `y` идёт через общий save-flow с проверкой диска/конфликта и возобновлением цели; R3: Replace/Replace All уведомляют recovery и соседнюю панель через `tty_app_note_replaced`; R4: перед sudo проверяется root-owned не-writable canonical цепочка самого бинарника и всех предков (ACL через `system.posix_acl_access`), RPATH/RUNPATH запрещены ctest `tty_rpath`; R5: atomic save строго сверяет end-state temp/original (uid/gid/mode/ACL/xattr names+values, read-back, recheck перед rename, fail closed), причины отказа разделены (owner/group/mode/ACL/xattr → elevated prompt, hardlink/special/security → отказ без sudo с Save As).

**R6–R8 (paste/parser/clipboard).** R6: декодер получил 300 мс total-timeout на незакрытые OSC/DCS/APC/PM/SOS и `esc_osc_pending`-эвристику (`ESC ]` + цифра/`?`, иначе Alt+`]`), починен raw `0x9C`; paste-stalled через 2 с с литеральным вводом, `ESC[201~`, изолированный Esc-жест (≥1 с до, ≥0.5 с после) с вставкой накопленного, cap 16 МиБ/OOM с полным откатом и финализацией перед сигналом/EOF/suspend. R7: внутренний store — контракт, Cut удаляет независимо от публикации; tmux `load-buffer -w -` → быстрый отказ legacy `load-buffer -`; OSC 52 decode `OK/EMPTY/REFUSED/INVALID` (BEL 8 байт), ответ принимается только ожидаемой целью с `sel=c`, `?`-отказ ведёт на exec-фолбэк; честные статусы Cut/Copy, `cut_lost` с quit-подтверждением и overwrite notice; `tty_clip_osc52_decode`/`TTY_CLIP_MAX_BYTES`. R8: `tty_file_find_helper` — абсолютные кандидаты (`/usr/bin`, `/bin`, `/usr/local/bin`; macOS `/opt/homebrew/bin`), `stat/access`, fail closed; clipboard/print helpers запускаются `execve` с минимальным envp (`PATH`, display/locale/CUPS/TMUX*); `run_read_until`/`run_write` и публичные входы ограничены 16 МиБ; print-to-file на `NOT_DURABLE` — успех с `Print: saved <path> (durability unknown)` и exit 0.

**R9–R11 (render/UI).** R9: полный repaint и enter/leave alt-screen начинаются с SGR reset (`\x1b[0m`), paint-state сбрасывается; R10: `text_rows = max(0, rows-chrome)`, панели/сплит могут иметь 0 строк, `vp.cells = max(1, cols-gutter)` без floor 4, CUP/каретка/гуттер/сплит ограничены экраном, status/menubar/separator не дают hit; R11: колесо над chrome игнорируется, `TTY_ACT_FOCUS` идёт через `tty_app_focus_pane`, модальные Settings/Save options/Recovery prompt/list понимают inline CSI-u/modifyOtherKeys через `tty_ev_text_cp/byte`, completion листит cwd для голого имени и раскрывает `~`, live-find включает `find_range` в подпись и ставит repaint при очистке.

**Гейты и live.** Windows `gate.bat` Debug: 86/86 + perf 6/6; WSL Debug `ctest -LE perf`: 70/70 (включая `fs_policy_tty`, `tty_rpath`, `test_hermetic`, `policy_selftest`); WSL ASan (`build-asan`, `BRED4_ASAN=ON`) `ctest -L tty`: 13/13. Live WSL tmux smoke: Cut внутри tmux → статус `Cut. Stored in tmux buffer.` и буфер `alpha beta\n` (11 байт); незакрытая bracketed paste → `Paste stalled`, изолированный Esc вставил `hello`, поздний `201~` дал `stray paste end marker ignored`; окна высотой 1..4 живы. Документы обновлены: `docs/keys.md`, `docs/ARCHITECTURE.md`, `README.md`/`README_RU.md` (требования root-owned установки для elevated save, `sudoedit` на macOS), план помечен статусом, `memo/facts-common.md` обновлён. R13 (skill `tty-audit` + слепой раунд 3) не начат — отдельным шагом.
