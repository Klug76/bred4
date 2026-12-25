# Аудит плана фиксов по Win32-аудиту (2026-12-25)

Аудит `docs/notes/plan_audit_fixes_2026-12-25.md` по коду до реализации.
Три среза: S1+S3, S4+S5 (независимые агенты), S2+S6 (агент упал по лимиту —
просмотрено автором по коду с теми же вопросами). Итог: **revise-first** —
план в местах был неверен или неполон; исправления ниже учтены в v2 и (для
S1/S2) уже в коде.

## S1 — payload binding

| # | Находка | Правка в v2 |
|---|---|---|
| D1 (P1) | Замена текста `WIN_ELEVATE_VERIFY_FAILED` не 1:1: тот же статус приходит из отказа ребёнка **до** записи (`win_elevate.c:1820-1831`, `:855`) и из пост-проверки родителей **после** установки (`:1195`). Текст «was installed» был бы ложным для частого случая | Новый статус `WIN_ELEVATE_INSTALLED_UNVERIFIED` только для пост-проверки (`win_elevate.c:1204`), свой текст и ERROR-лог в `win_update.c:942-948`; `VERIFY_FAILED` остался «не установлено». Хэш логировать не в `win_update.c` (его там нет) |
| D2 (P3) | В `win_elevate.h` нет секции «test seam»; `test_elevate_win32` уже линкует парсер (`CMakeLists.txt:1439-1448`) — новая проводка не нужна; фикстура `sha256:"00"` невалидна | Комментарий у прототипа; тест собирает полный 64-hex JSON и ассет `bred4-0.3.4-windows-x64.exe`. Сделано |

## S2 — установка документа

| # | Находка | Правка в v2 |
|---|---|---|
| D3 (P2) | `PostMessage` для `BRED4WM_SCAN_DONE` меняет синхронный контракт: `tests/test_edit_win32.c:8839-8862` (`ScanMarkHoldBothPanes`) после `SendMessage(WM_TIMER)` сразу ждёт метку 1.0 в обеих панелях; posted-сообщение не доставлено без насосa. В продакшене визуально то же, но правка не нужна: детач панелей уже закрывает окно UAF, а `SendMessage` сохраняет контракт | `PostMessage` **не** вводится; `lex_mark_complete` остаётся синхронным |
| D4 (P2) | Детач убирает единственный путь, по которому вторая панель получала метку завершения: `lex_prime` в ветке `!pending` не звал `lex_mark_complete`, а SCAN_DONE от первой панели приходит в уже NULL-панель. Тест `DocSwapDetachesBeforeInstall` это поймал (метка второй панели -1) | В `lex_prime` ветка `!pending` вызывает `lex_mark_complete(st)` при `!scan_failed` (`win_edit_input.c:597-606`); тест проверяет метку 1.0 в обеих панелях |
| D5 (P3) | Проверены побочки детача: `win_edit_set_doc(pane, NULL)` поддержан (preview, `win_dlg_open.c:199`); `BRED4WM_CARET` читает панель-источник; `DIAG_PUBLISHED` в `win_main.c:1442-1450` документ не читает; захват reload-якорей идёт в локальные структуры до загрузки | Без изменений; детач в 4 точках (`win_main.c` open/startup, `win_main_save.c` new, `win_main_recovery.c` recovery) + `doc_swap_policy` (реальный прогон и selftest: 4 кейса) |
| D6 (P3) | S6: повторный `WM_QUERYENDSESSION` при уже созданной причине — `ShutdownBlockReasonCreate` может не перезаписать | В v2: перед созданием `ShutdownBlockReasonDestroy` или толерантность к отказу с WARN; тест — VM |

## S3 — замена exe

| # | Находка | Правка в v2 |
|---|---|---|
| D7 (P1) | Идея «передать backup-имя в `ReplaceFileW`» неверна: `commit_replace` (`win_file_io.c:637-641`) — общий путь **сохранения документов**, а не exe (exe идёт через `MoveFileEx`). Бэкап-имя лило бы `<doc>.old-*` на каждом сохранении; их никто не выметает | Backup-имя **не** вводится. Вместо этого после отказа обоих `ops` проверять состояние: без backup-имени ошибка 1176 оставляет цель отсутствующей, а temp на месте (доки ReplaceFileW); temp не удалять, если цели нет; если temp уже нет, а цель есть — замена состоялась, вернуть успех |
| D8 (P2) | Грейс `.old-*` по mtime — no-op: `MoveFileEx` сохраняет время исходного exe, поэтому файл сразу «старый». Защита — только лок | `.old-*` удаляются под локом и только если цель существует (без age-гейта); age-гейт (1 ч) — только для `.new-*` |
| D9 (P2) | Вызов лок-берущего sweep изнутри `win_file_replace_exe` не сработает: лок — `CreateFileW(CREATE_NEW, share 0)` (`:114-116`), второй такой же откроет `ERROR_SHARING_VIOLATION` | Два helper-а: `update_sweep_unlocked(path)` (вызывается под уже взятым локом) и `win_file_cleanup_update_files(path)` для старта (один неблокирующий заход за локом) |
| D10 (P2) | Стартовый sweep на UI-потоке с 5-с ожиданием лока подвесит старт, если другой инстанс ставит обновление | Одняя неблокирующая попытка (0 мс) |
| D11 (P2) | `ERROR_INVALID_DATA` уже значит «VERSIONINFO нового payload не совпал» и уходит в «network error (error 13)» через `show_http_error` (`win_update.c:830-836`, `:982-985`) | Приватный код `WIN_FILE_E_NOT_NEWER` (в `win_file_io.h`), маппинг в `install_worker`→`WIN_UPDATE_E_NOT_NEWER` и в `child_update`→`WIN_ELEVATE_PROTO_NOT_NEWER`; таблицу `win_file_error_tag` не трогать |
| D12 (P2) | Цель без VERSIONINFO не специфицирована; существующий `ReplaceExeChecksVersion` ждёт `ERROR_INVALID_DATA` и отсутствие `.new-*` | Fail-closed `WIN_FILE_E_NOT_NEWER`; проверка цели — после проверки VERSIONINFO нового `.new-` (до renames), чтобы старый тест остался валиден; контракт в `win_file_io.h` |
| D13 (P2) | Отказ отката даёт «system error 1176»/«network error 1176» | `WIN_UPDATE_E_ROLLBACK_KEPT` с сообщением и путём сохранённой `.new-*` в логе; `.new-*` не удалять |
| D14 (P3) | `WIN_UPDATE_LOCK_WAIT_MS` в `win_update.c`, литерал 5000 — в `win_file_io.c`; `ERROR_BUSY` в `install_worker` не маппится | Перенести/локальная константа; `ERROR_BUSY`→`WIN_UPDATE_E_BUSY` |
| D15 (P3) | Места тестов: `ReplaceExe*` на `win_file_replace_exe` (свой move-seam), `commit_temp`-сценарии — в тестах `win_file_commit_temp`; Win7 ограничений у backup-имени нет (снято вместе с D7) | Тесты по месту: `ReplaceExeRejectsDowngrade`, `ReplaceExeTargetUnversioned` (helper + fake-версия), `ReplaceExeKeepsNewCopyWhenRollbackFails` (+move-seam), `CommitKeepsTempWhenTargetMissing` (fake `ReplaceFileW` 1176) |

## S4 — сохранение

| # | Находка | Правка в v2 |
|---|---|---|
| D16 (P2) | Бэкап по форме `temp_name_build` попадает под sweep (`win_file_cleanup_temps:438-456`), `CopyFileW` переносит старый mtime оригинала → следующий sweep удалит единственную копию; READONLY у копии не даст её удалить | Форма `<path>.bak-<suffix>` (не матчится sweep), `SetFileTime(now)` на копии, снять READONLY, создать с SD цели; sweep никогда не трогает `.bak` при отсутствующей цели (добавить форму в sweep с этим условием) |
| D17 (P2) | На 3 из 5 in-place-триггеров (`:741-745`, `:752-758`, `:765-770`) бэкап физически невозможен (некуда/имя занято/каталог запрещает sibling) | Явное решение: пытаться long-форму; не вышло — писать in-place как сейчас с WARN «without safety copy»; тест `AtomicSaveBeyondTempNameWritesInPlace` сохраняет смысл |
| D18 (P2) | `CopyFileW(copy, path, FALSE)` как restore неверен: падает на READONLY/HIDDEN у цели, копирует security-атрибуты источника; не должен вызываться, если запись не начиналась | Restore — своим циклом `CreateFileW(TRUNCATE_EXISTING)` + запись частей (тот же inode, hard links целы, атрибуты/SD не меняются); флаг «запись начата» из `write_parts_handle`; при отказе открытия restore не нужен |
| D19 (P2) | «CopyFile перезаписывает in place» не документировано; альтернатива MoveFileEx неверна (новый inode) | Зафиксировать тестом: счётчик ссылок == 2 и оба имени читают восстановленные байты (hard-link fixture) |
| D20 (P3) | ACL-клон звучит, но: (a) DACL, запрещающий `FILE_READ_DATA`/`DELETE`, валит `ReplaceFileW`/fallback и оставляет temp, который sweep не удалит; (b) владелец результата — пользователь; (c) SACL на Win7 не переносится | Клон оставить; в `win_file_io.h` уточнить про SACL/Win7 и владельца; тест `AtomicSaveKeepsTargetDacl` (GetNamedSecurityInfo) |
| D21 (P3) | `file_parent_dir` для корня: `slash[1]='\\'; slash[2]=0` даёт `C:\\` (двойной); достаточно просто ослабить условие | Условие `if (cut + 1 < root) return false;` и оставить существующее `slash[1]=0`; тест `TempNameInDriveRoot` |
| D22 (P2) | State tri-state затрагивает 7 мест вызовов; 70 KiB — это OVERSIZE, а не I/O-ошибка; отказ писать может навсегда застрять | `win_state_read_ex(path, &out, &len, &status)` (MISSING/OK/UNREADABLE/OVERSIZE) — обёртка `win_state_read` сохраняет сигнатуру. `save_mask`: UNREADABLE → WARN и не писать; OVERSIZE → quarantine + продолжать (данные сохранены в `.bad`) |
| D23 (P3) | `win_file_write_verified:1476-1499` (повышенное сохранение) имеет тот же in-place-truncate риск | Включить в S4: на in-place-ветке — тот же бэкап/restore (общие helper-ы) |
| D24 (P3) | Sweep при open: вызывать в `doc_open_with_recovery` нельзя — recovery-документ может не читать диск | Вызов в `doc_load_enc_err` сразу после успешного `win_file_read_bytes` (`win_main.c:599-610`) |

## S5 — elevation UX

| # | Находка | Правка в v2 |
|---|---|---|
| D25 (P2) | В `win_update.c` cancel — `volatile LONG`/`InterlockedExchange` (`:237-240`, `:281-290`), `SetEvent` там нет; флаг проверяется только в `http_get` — отменить уже идущий `win_file_replace_exe` нельзя | В плане S5 cancel-событие — только у `ElevJob`/`ElevPipe` (ребёнок/труба); прогресс-диалог апдейтера продолжает `InterlockedExchange(&job.cancel, 1)`; «отмена до записи» верна только до вызова replace |
| D26 (P2) | После `CancelIoEx` в `pipe_wait` (`:669-685`) перекрытый `OVERLAPPED` может остаться с pending IRP, ссылающимся на стек `pipe_read_all/write_all`, а `ResetEvent` на следующем чанке опасен | При cancel: `CancelIoEx` + `GetOverlappedResult(..., TRUE)` (с границей) до возврата; `ResetEvent` не при активном IRP |
| D27 (P2) | После cancel `execute_elevation` ждёт `pi.hProcess` 30 с при открытой трубе (`:1165-1170`) — ребёнок не видит отмены до своего 10-мин таймера | При cancel закрыть/`DisconnectNamedPipe` трубу сразу, затем ограниченный wait процесса |
| D28 (P2) | `pipe_connect` ждёт без cancel (`:757-783`); `ShellExecuteExW` (UAC) не отменяем; `run_job_modal` после `EndDialog` делает INFINITE-join (`:1513-1519`) — окно может зависнуть на ~60 с после Cancel | `connect` — с cancel (или без, но wait с cancel); join после модала — с cancel-aware ожиданием и финальным INFINITE только после сигнала отмены; `ElevPipe` у ребёнка допускает `cancel == NULL` |
| D29 (P2) | Рукописный шаблон: место под кнопку не зарезервировано — `wait_dlg_layout` (`:1349-1392`) растягивает static на весь клиент; кнопке не шлётся `WM_SETFONT` (`:1332`) | В layout резерв нижней полосы (высота кнопки + отступ), кнопка `WS_TABSTOP|BS_PUSHBUTTON`, `WM_SETFONT` всем контролам, `IDCANCEL` перестать глотать (`:1446-1453`), guard от двойного `EndDialog` (таймер+кнопка) |
| D30 (P3) | Дедлайн подтверждения: `TDF_CALLBACK_TIMER` ~200 мс, `UpdateConfirmCtx` на стеке `child_update` жив внутри модала — ок; использовать `PostMessageW(TDM_CLICK_BUTTON)` | Принято (как в плане) |
| D31 (P3) | `GetExitCodeProcess:1167` не проверяется | Проверять; при отказе — `PROTOCOL_ERROR` с `GetLastError` |
| D32 (P3) | Тесты S5 требуют швов: `pipe_wait`/`ElevPipe` статичны; шаблон — static | `win_elevate_debug_user_sid`, пара `win_elevate_debug_pipe_*` (in-process `CreateNamedPipeW` + overlapped read + cancel, Win7-safe), builder шаблона доступен тесту для обхода байтов (`IDCANCEL`, `WS_TABSTOP`, class) |

## S6 — end-session

Правка порядка (причина до записи, destroy после успеха, при отказе — замена
причины) подтверждена; добавить толерантность к повторному
`WM_QUERYENDSESSION` (сначала `ShutdownBlockReasonDestroy`, затем Create).
Hermetic-теста нет; VM-сценарий с большим грязным документом.

## Итог

- P1-поправки плана: D1 (S1 статус), D7 (S3 backup-имя) — обе учтены.
- P2: D3, D4, D8–D13, D16–D19, D22, D25–D29 — учтены в v2.
- Пункты D2, D5, D6, D14–D15, D20–D21, D23–D24, D30–D32 — уточнения/тесты.
- Статус реализации: S1 и S2 уже в коде и зелёные
  (`test.bat fast` 82/82, `test_elevate_win32` 15 тестов, `test_edit_win32`
  363); S3–S7 — по v2.
