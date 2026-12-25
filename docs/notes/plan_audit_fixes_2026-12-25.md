# План фиксов по аудиту Win32 2026-12-25

Источник — `docs/notes/audit_2026-12-25.md` (2 P1, 7 P2, 12 P3). План
составлен после аудита, код не менялся. Порядок — P1 → P2 → P3; каждый этап
самостоятелен, заканчивается тестом и гейтом, поэтому проход можно прервать
после любого этапа.

## v2 — поправки по аудиту плана

Аудит — `docs/notes/audit_plan_audit_fixes_2026-12-25.md` (revise-first).
Решения ниже заменяют текст этапов при расхождении; полные обоснования — в
аудите.

- **S1 (сделано):** новый статус `WIN_ELEVATE_INSTALLED_UNVERIFIED` только
  для пост-проверки после установки; `VERIFY_FAILED` остаётся «не
  установлено». Предикат `win_elevate_payload_matches` в `win_elevate.h`,
  тесты с полным 64-hex манифестом.
- **S2 (сделано):** `PostMessage` для `SCAN_DONE` **не вводится** (сломал бы
  синхронный контракт `ScanMarkHoldBothPanes` и не нужен). Деталь:
  `lex_prime` в ветке `!pending` тоже вызывает `lex_mark_complete`, иначе
  вторая панель теряла метку завершения после детача. Детализация: детач в
  open/startup/new/recovery, `doc_swap_policy` + selftest (4 кейса), тест
  `DocSwapDetachesBeforeInstall`.
- **S3:** backup-имя для `ReplaceFileW` **не вводится** (это путь сохранения
  документов, а не exe). Вместо этого: после отказа обоих `ops` — если цель
  отсутствует, temp не удалять; если temp уже нет, а цель есть — замена
  состоялась, вернуть успех. `.old-*` удалять только под локом и при живой
  цели (age-гейт для них — no-op: `MoveFileEx` сохраняет mtime); age 1 ч —
  только для `.new-*`. Sweep разделить на `update_sweep_unlocked` (под
  локом) и стартовую обёртку с одной неблокирующей попыткой. Новые коды:
  `WIN_FILE_E_NOT_NEWER` (fail-closed и для цели без VERSIONINFO; проверка
  после VERSIONINFO нового `.new-`), `WIN_UPDATE_E_ROLLBACK_KEPT`. Маппинг
  `ERROR_BUSY`→`WIN_UPDATE_E_BUSY`, проверка `GetExitCodeProcess`.
- **S4:** бэкап — форма `<path>.bak-<suffix>` (не под sweep), mtime = now,
  снять READONLY, SD цели; restore — своим циклом `TRUNCATE_EXISTING` (не
  `CopyFileW`), только если запись началась; на 3 из 5 in-place-триггеров
  бэкап невозможен — писать как сейчас с WARN; hard-link инвариант
  проверяется тестом; `win_file_write_verified` покрыть тем же; sweep при
  open — в `doc_load_enc_err` после чтения; корни — только ослабить
  условие `file_parent_dir` (`slash[1]=0` уже верно); `win_state_read_ex` со
  статусами MISSING/OK/UNREADABLE/OVERSIZE (UNREADABLE — WARN и не писать,
  OVERSIZE — quarantine + писать).
- **S5:** cancel — `InterlockedExchange` для прогресса апдейтера; для трубы
  — cancel-event, `CancelIoEx` + `GetOverlappedResult(TRUE)` до возврата;
  при отмене закрыть трубу, затем ограниченный wait; `pipe_connect` и join
  после модала — cancel-aware; в шаблоне резерв нижней полосы под кнопку,
  `WS_TABSTOP`, `WM_SETFONT`, не глотать `IDCANCEL`, guard двойного
  `EndDialog`; швы `win_elevate_debug_user_sid`, `win_elevate_debug_pipe_*`,
  builder шаблона.
- **S6:** перед `ShutdownBlockReasonCreate` — `Destroy` (повторный
  `WM_QUERYENDSESSION`) или толерантность к отказу с WARN.
- **S7:** без изменений; `win_find_debug_set_highlight_max_bytes` клампить.

Статус: S1–S7 — сделано. S5 закрыт и на VM: S9 PASS 45/45 шагов, включая
фазу A2 «Cancel из wait-модала» (`s9-wait-cancel`,
`s9-wait-cancel-fg-focus`, кнопка Cancel видима; `flo exit: 0`, без `LEAK`).
S7: `WinRT box` перенесён в `WM_NCDESTROY` (владение с `WM_NCCREATE`).
Решение по суффиксам 25.12: **вариант A — суффиксы не поддерживаются**:
`brd_update_releases_select` отбрасывает суффиксные теги,
`brd_update_manifest_installable` не даёт принять суффиксный манифест
(релиз пропускается, как без подписи), установка по-прежнему отвергает
`expected->suffix`. `gate.bat`: ctest 85/85, perf 6/6.

## Принципы

- P1 закрываются первыми и отдельными коммитами; P2 — следующими; P3 —
  сводным проходом, если автор не решит иначе.
- Каждый фикс приходит с regression-тестом на свой класс. Где сценарий
  недостижим в герметичном наборе (UI-модалы, end-session), тестируется
  выделенный чистый helper, а сценарий уходит в VM-приёмку.
- Инварианты проекта не двигаются: Win7 — база (Win8+ только runtime-детект),
  GDI-печать остаётся чисто GDI, core без `windows.h`, тесты без реального
  фокуса/`Sleep`, швы `win_edit_debug_*`/`win_find_set_headless`.
- Где есть выбор между точечным подавлением и архитектурным инвариантом,
  выбирается инвариант: «панель никогда не держит документ, которым не владеет
  сессия» проверяется policy-тестом, а не комментарием.
- После каждого этапа: `build.bat Debug`, `test.bat fast`; в конце блока P1 и
  в конце всего прохода — `gate.bat`. ASan — на этапах S2 и S4
  (`build.bat DebugAsan`, `test.bat full Asan`, известный флейк
  `sample_minified_h_scroll_frames` не считается регрессией).
- Комментарии в коде — по правилам проекта: только английский и только там,
  где код не говорит сам.

## Карта находок → этапы

| Этап | Находки | Итог |
|---|---|---|
| S1 | P1-1 (sha256 в elevated update) | ребёнок не ставит непроверенные байты |
| S2 | P1-2 (висячий `BrdDoc` между панелями) | окно UAF закрыто, порядок под policy-тестом |
| S3 | P2-3, P2-4, P3-8 (замена exe) | версия под локом, sweep/rollback без потери exe |
| S4 | P2-7, P2-8, P3-5, P3-15 (сохранение) | in-place с бэкапом, ACL цели, sweep при open, корни |
| S5 | P2-5, P2-6 (elevation UX) | sid, Cancel у wait-модала, таймаут подтверждения |
| S6 | P2-9 (end-session) | block reason до записи |
| S7 | P3-1..4, P3-6, P3-7, P3-9..12, P3-16 | сводный проход по остатку |

P3-14 (`win_state_read` → prefs) входит в S4 (тот же слой state-файлов);
P3-13 (`file_parent_dir`) — тоже S4; P3-16 (`win_find_debug_...max_bytes`) —
S7 как гигиена тестов.

---

## S1 — апдейтер: привязать байты exe к подписанному манифесту

### Изменения

- Новый чистый предикат в `win_elevate.c`:
  `bool win_elevate_payload_matches(const BrdUpdateManifest *m,
  const uint8_t *exe, size_t len)` — проверяет `len == m->size` и
  `sha256(exe) == m->sha256`. Объявление — в `win_elevate.h` под меткой
  «test seam» (там уже живут прочие швы).
- `child_update` (`win_elevate.c:1791-1864`): после проверки подписи,
  парсинга и `pe_is_x64` вызывать предикат; отказ —
  `WIN_ELEVATE_PROTO_VERIFY_FAILED` до диалога и до записи. Проверку
  `m.size != exe_len` из общего условия убрать в предикат, чтобы не
  проверять размер дважды.
- `win_update.c:937-941`: сообщение для `WIN_ELEVATE_VERIFY_FAILED` после
  установки заменить на честное: «The update was installed but failed the
  final check. Reinstall Bred4.» Лог — с фактическим хэшем.
- Родительский пост-чек (`win_elevate.c:1191-1197`) остаётся как defense in
  depth; менять его семантику (откат) не нужно — после S1 расхождение
  означает, что файл изменили извне, и сообщение это и говорит.

### Тесты

`test_elevate_win32.c`:
- `PayloadBindingAcceptsMatchingSha` — манифест, собранный
  `brd_update_manifest_parse` из JSON с `size`/`sha256`, байты ровно с этим
  хэшем → true;
- `PayloadBindingRejectsPayloadSha` — те же байты длины `size`, но другой
  хэш → false;
- `PayloadBindingRejectsSize` — другая длина → false.

### Гейт и приёмка

`build.bat Debug` + `test.bat fast`. VM-сценарий апдейта (persistent-клон
`bred4win32-…`, `tools/accept_vm`, S12-style) — установка нормального
релиза по-прежнему проходит; отдельный негативный прогон на стенде
(`update_stand`) с подменённым payload — отказ на диалоге, exe не тронут.

### Риски

Низкие: предикат не зависит от UI и сети. Единственная осторожность —
`brd_update_manifest_parse` должен быть доступен тесту (он в core, уже
линкуется в `test_brd_update`; для `test_elevate_win32` добавить линк/
включение, как у существующих тестов).

### Оценка

S (≈0.5 дня).

---

## S2 — установка документа: две фазы вместо висячего указателя

### Изменения

1. **Инвариант.** Новый helper в `win_main.c` + объявление в
   `win_main_internal.h`:
   `void panes_detach_doc(void)` — `win_edit_set_doc(pane, NULL)` для обеих
   панелей. Вызывать до `win_session_install_*` во всех точках установки:
   `win_main.c:670` (open/reload/DnD), `win_main_save.c:59` (New),
   `win_main_recovery.c:147` (recovery); в старте (`win_main.c:1994`) — для
   единообразия (no-op, документов ещё нет).
2. **Асинхронность.** `lex_mark_complete` (`win_edit_input.c:561-565`):
   `SendMessageW` → `PostMessageW`. `SCAN_DONE` только ставит таймер
   завершения в соседней панели, синхронность не нужна; `PostMessage`
   убирает reentrancy через родителя для всех путей прайма, не только
   установки. Аналогично рассмотреть `BRED4WM_DIAG_PUBLISHED`
   (`win_edit_input.c:630-633`) — его обработчик в `win_main.c:1442-1450`
   документ не читает, поэтому оставить синхронным и отметить в отчёте.
3. **Policy-тест.** `tests/check_doc_swap_policy.cmake`: в
   `win_main.c`/`win_main_save.c`/`win_main_recovery.c` каждый вызов
   `win_session_install_` обязан находиться после `panes_detach_doc()` в той
   же функции; fake-деревья в `check_policy_selftest.cmake` — положительный и
   отрицательный кейсы. Метка `fast;policy`, как у `fs_policy`.

### Тесты

`test_edit_win32.c`:
- `ScanDoneIsPostedNotSent` — документ с лексером (`brd_lex_attach(doc,
  BRD_LANG_C)` на коротком C-тексте), родитель считает `SCAN_DONE`; сразу
  после `win_edit_set_doc` счётчик 0, после `PumpPendingMessages` — 1.
- `PaneSwapInstallSequenceIsSafe` (ASan-цель) — точное повторение
  производственной последовательности: обе панели с документом A, detach
  (NULL), освобождение A, установка B в обе панели, прокачка очереди;
  assert: обе панели видят doc_id B, оверлеев нет, ASan чист. Старый
  синхронный путь без detach на этой последовательности не воспроизводится —
  его ловит policy-тест.

### Гейт и приёмка

`build.bat Debug` + `test.bat fast` + `build.bat DebugAsan` +
`ctest -LE perf` (или `test.bat full Asan`). Прогон `doc_swap_policy` входит
в `fast`. GUI-сценарии: открытие/New/Reload в split-режиме на VM — визуально
ничего не меняется (панели между detach и attach не рисуются: насос сообщений
не крутится).

### Риски

- `win_edit_set_doc(pane, NULL)` уже используется preview-панелью
  (`win_dlg_open.c:199`), поэтому NULL-документ в контроле поддержан; но
  pane-путь после detach выполняет лишний проход `panes_set_doc` (политики +
  `win_ui_apply_all`). Стоимость — единицы миллисекунд на установку.
- Двойной `SendMessage(BRED4WM_CARET)` после attach: обработчик читает
  `g_session` (новый документ) и панель `wp`; безопасно.
- Policy-тест может стать ложноположительным при рефакторинге имён; fake-tree
  selftest это ловит.

### Оценка

M (≈1–1.5 дня).

---

## S3 — замена exe: версия под локом, sweep и откат без потери файла

### Изменения

1. **Версия цели под локом.** В `win_file_replace_exe` после взятия лока
   (`win_file_io.c:114-125`), если `expected != NULL` и цель существует:
   прочитать `win_file_version(path)`; если версия цели
   `>= expected` — отказ `ERROR_INVALID_DATA` (новый tag в логе
   `update: target is newer`). Чистый helper
   `bool win_file_replace_allowed(const BrdUpdateVersion *expected, bool
   target_exists, const BrdUpdateVersion *current)` — тестируется без PE.
   Для `expected == NULL` поведение не меняется (тест
   `ReplaceExeChecksVersion` уже полагается на это).
2. **Sweep под локом, с условиями.** `win_file_cleanup_old(path)` больше не
   вызывается до лока. Внутри `win_file_replace_exe` sweep идёт после лока:
   `.old-*` удаляется только если цель существует и файл старше
   `WIN_FILE_OLD_GRACE_MS` (10 мин); `.new-*` — только если цель существует
   и файл старше 1 ч. Startup-путь (`win_update.c:999-1006`) заменяется на
   `win_file_cleanup_update_files(path)`: тот же лок (с таймаутом), те же
   условия; лок занят — просто пропустить, ничего не удаляя.
3. **Откат.** `win_file_io.c:175-191`: при отказе второго `MoveFileEx`
   результат отката читать; если откат не удался — **не** удалять `.new-*`,
   логировать путь и возвращать отдельный код (`ERROR_UNABLE_TO_MOVE_
   REPLACEMENT`), чтобы пользователь/лог знали, где лежит проверенная копия.
   Успешный откат — удалить `.new-*` как раньше.
4. **Backup-имя для ReplaceFileW** (`win_file_io.c:637-641`, P3-8): передавать
   уникальное backup-имя (`<path>.old-<suffix>` через существующий
   `replace_suffix`). После отказа `ReplaceFileW` проверять
   `GetFileAttributesW(path)`: если цели нет, а backup есть — вернуть её
   (`MoveFileEx(backup, path)`) и только потом пробовать `MoveFileEx`
   fallback. Это закрывает документированные состояния 1176/1177.
5. **Гигиена логов/ошибок:** таймаут лока 5 с репортить как
   `WIN_UPDATE_E_BUSY`, а не «network error (error 231)» — присвоить
   константы в `install_worker`; `WIN_UPDATE_LOCK_WAIT_MS` использовать вместо
   литерала 5000, если решено оставить константу.

### Тесты

`test_file_io_win32.c`:
- `ReplaceExeRejectsDowngrade` — helper-уровень: expected 1.2.3, current
  1.2.4 → отказ; expected 1.2.4, current 1.2.3 → разрешено;
- `ReplaceExeAllowsUnknownTargetVersion` — `expected == NULL` → как сейчас;
- `CleanupOldKeepsOldWhenTargetMissing` — fixture: `app.exe.old-x` без
  `app.exe` → sweep её сохраняет (иначе теряется единственная копия);
- `CleanupOldRemovesStaleOld` — цель есть, `.old-*` старее grace → удалена;
- `ReplaceExeKeepsNewCopyWhenRollbackFails` — debug-шов подмены commit-ops
  (по образцу `win_file_commit_temp`), второй move падает и rollback падает
  → `.new-*` на месте, ошибка отдельная, цель не тронута;
- `ReplaceExeRestoresBackupAfterReplaceFailure` — fake `ReplaceFileW`,
  удаляющий цель, и падающий `MoveFileEx` → цель восстановлена из
  `.old-*`.

Debug-шов: `win_file_debug_set_commit_ops(...)` или флаг «сломать второй
move», по стилю `win_file_temp_name_debug`, только для тестов, без влияния
на production.

### Гейт и приёмка

`build.bat Debug` + `test.bat fast`; в конце этапа `gate.bat`.
VM: два окна апдейта (S3-сценарий) → понижения нет; искусственная пауза
между move (debug-сборка с задержкой через env) — второй инстанс не удаляет
`.old-*`.

### Риски

- Проверка версии цели может отказать, если у установленного exe нет
  VERSIONINFO; но до этой точки `install_worker` уже требует её наличия
  (`win_update.c:786-790`), а elevated-ребёнок проверяет `self`
  (`win_elevate.c:1832-1837`), поэтому путь согласован.
- Sweep с grace-периодом оставляет больше мусора на диске (максимум несколько
  десятков МиБ); это осознанный размен против потери exe.

### Оценка

M (≈1 день).

---

## S4 — сохранение: бэкап in-place, ACL цели, sweep при open

### Изменения

1. **In-place с бэкапом** (`win_file_io.c:596-628`, `:724-780`):
   - перед `win_file_write_parts_direct` на in-place-ветках (reparse point/
     hard link/имя не влезло/compact занят/каталог запрещает sibling)
     скопировать цель в sibling того же строгого temp-имени
     (`temp_name_build`) — копия, не rename: у hard link rename сломал бы
     набор имён;
   - на успехе — удалить копию; на отказе записи — восстановить цель из
     копии (`CopyFileW(copy, path, FALSE)` поверх того же inode) и вернуть
     исходную ошибку; если восстановление не удалось — оставить копию,
     залогировать её путь и вернуть отдельный код, а сообщение пользователю
     дополнить «backup kept at …»;
   - стоимость — двойная запись только на редких путях; для 256 МиБ это
     секунды, зато оригинал не теряется.
2. **Short write.** `write_parts_handle` (`:569-585`) и
   `verified_write_all` (`:1332-1346`): при `WriteFile` == TRUE и
   `written < chunk` продолжать с остатком, падать только на FALSE или
   `written == 0`; `GetLastError` после успешного short write не читать.
3. **ACL цели на temp** (`:747-748`): перед созданием temp получить
   security descriptor цели (`GetNamedSecurityInfoW`, self-relative SD) и
   передать его в `SECURITY_ATTRIBUTES` `CreateFileW`; освобождать
   `LocalFree` на всех ветках. `REPLACEFILE_IGNORE_MERGE_ERRORS` оставить:
   теперь при неудачном слиянии результат всё равно несёт DACL цели.
   Документацию `win_file_io.h:14-19` поправить: обещание слияния ACL
   действительно только при наличии WRITE_DAC, а DACL цели ставится на temp
   заранее.
4. **Sweep при open** (P3-5): вызывать `win_file_cleanup_temps(path)` в
   `doc_load_enc_err`/`doc_open_with_recovery` после успешного чтения
   (порог 24 ч и строгий разбор имён уже есть; один проход на путь за
   процесс). Открытие не должно падать из-за sweep — ошибки игнорируются.
5. **Корни** (P3-13): `file_parent_dir` — `if (cut + 1 < root) return false;`
   и для `cut + 1 == root` давать `C:\`/`\\srv\share\` (`slash[1] = L'\\';
   slash[2] = 0;`), чтобы compact-temp и sweep работали для файлов в корне.
6. **State-файлы** (P3-14): `win_state_read` → tri-state
   (`OK`/`MISSING`/`UNREADABLE`); в `win_prefs.c:1087-1101` при
   `UNREADABLE` не писать defaults поверх, а логировать WARN и отказывать в
   сохранении (или писать только после явного quarantine по решению).
   Поведение «файла нет» (первый запуск) не меняется.

### Тесты

`test_file_io_win32.c`:
- `InPlaceSaveRestoresAfterWriteFailure` — fixture hard link + debug-шов
  «сломать N-ю запись»; после отказа содержимое обоих имён равно исходному,
  копии не осталось;
- `InPlaceSaveKeepsBackupWhenRestoreFails` — отказ записи и отказ
  восстановления (шов) → копия на месте, отдельный код;
- `AtomicSaveKeepsTargetDacl` — файл с явным DACL, отличным от каталога;
  после сохранения `GetNamedSecurityInfo` даёт тот же DACL (нужен
  `icacls`-независимый путь: тот же API в тесте);
- `AtomicSaveHandlesPartialWrite` — шов short write (N байт за вызов) →
  сохранение успешно, содержимое побайтово;
- `TempSweepRunsOnOpen` — старый temp того же пути исчезает после
  `doc_open`/чтения (или после вызова seam-обёртки, если open целиком в
  Win32-слое не линкуется);
- `TempNameInDriveRoot` — `win_file_temp_name_debug(L"C:\\a.txt", …)` даёт
  имя (compact), а не отказ.

`test_prefs_win32.c`:
- `PrefsUnreadableFileIsNotReset` — 70 KiB settings.ini в
  `BRED4_SETTINGS_DIR_ENV` → `win_prefs_set` не перезаписывает известные
  ключи defaults-ами (проверка через повторный `win_prefs_load`).

### Гейт и приёмка

Debug + `test.bat fast`; в конце блока P2 — `gate.bat`; ASan-прогон
`test_file_io_win32` (новые швы). VM: сохранение hardlink-файла (создать
`mklink /H`) и проверка обоих имён после искусственного отказа.

### Риски

- Копирование больших файлов на in-place-путях — заметная задержка; UI
  сообщает «saving»? Сейчас сообщений нет; при необходимости — тост после
  N секунд, как у печати (`layout_progress`), но это отдельное решение.
- DACL-клон на системах без прав чтения SACL: `GetNamedSecurityInfo` с
  `DACL_SECURITY_INFORMATION` доступен владельцу/админу; при отказе —
  создавать temp как раньше и логировать (не блокировать сохранение).
- Sweep при open — синхронный FS-вызов на UI-потоке; один `FindFirst` на путь,
  принято (как сейчас на save).

### Оценка

L (≈1.5–2 дня).

---

## S5 — elevation UX: sid, Cancel и таймауты

### Изменения

1. **sid** (`win_elevate.c:426-428`): убрать `!out[0]` из проверки; тест на
   helper (см. ниже).
2. **Cancel в wait-модале** (`:1258-1288`, `:1446-1453`):
   - в шаблон добавить кнопку `IDCANCEL`/«Cancel» (BS_PUSHBUTTON), размер
     окна увеличить на высоту кнопки;
   - `ElevJob` получает `HANDLE cancel;` (manual-reset event), создаётся в
     `win_elevate_run_*` и закрывается после join;
   - `ElevPipe` получает ссылку на cancel; `pipe_wait` ждёт
     `WaitForMultipleObjects` на {pipe event, cancel} и при срабатывании
     cancel делает `CancelIoEx` и возвращает `ERROR_CANCELLED`;
   - обработчик кнопки: `SetEvent(cancel)`, `KillTimer`, `EndDialog`;
   - после выхода из модала рабочий видит отмену на любом ожидании (чтение
     ответа, запись payload), закрывает трубу; ребёнок получает обрыв
     чтения и завершается, не начав запись.
3. **Таймаут подтверждения в ребёнке** (`update_confirm_cb`,
   `:1769-1790`): при `TDN_TIMER` считать дедлайн
   `WIN_ELEVATE_CONFIRM_TIMEOUT_MS` (10 мин, константа уже есть) и по нему
   `TDM_CLICK_BUTTON IDCANCEL`; так же, как save-ветка, реагировать на
   смерть родителя/обрыв трубы (уже есть).
4. **Отказ создания progress-диалога** (`win_update.c:657-659`,
   `:908-910`): проверять `DialogBoxParamW == -1`; при отказе —
   `SetEvent(cancel)` (для install — отменить до записи), затем
   `WaitForSingleObject(thread, 15000)`; если не завершился — дождаться
   `INFINITE` с ERROR-логом (worker сам ограничен сетевыми дедлайнами).
5. `GetExitCodeProcess` (`:1167`) проверять; отказ чтения кода — protocol
   error, не «OK».

### Тесты

- `test_elevate_win32.c`: `UserSidStringFillsInitializedOrNot` — вызвать
  seam `win_elevate_debug_user_sid(buf)` с буфером, заранее заполненным
  нулями, и с мусором; оба true, строка непустая (seam добавляется рядом с
  `win_elevate_sha256`).
- `ElevPipeCancelAbortsRead` — in-process пара именованных труб: читатель
  висит на 15-секундном таймауте, `SetEvent(cancel)` → возврат
  `ERROR_CANCELLED` за <1 с; тест герметичен, UI не нужен.
- `ConfirmDeadlineExpires` — чистый helper дедлайна (если вынести решение
  «пора отменять» в функцию), иначе code-review + VM.
- VM: S9/S10-сценарий «Сохранить с правами администратора» → Cancel в
  wait-модале; апдейт → не подтверждать 10+ мин (ускорить таймаут через
  env только в debug-сборке) → ребёнок отменяет, exe не тронут.

### Гейт и приёмка

Debug + `test.bat fast`; в конце этапа `gate.bat`. VM-прогон отмены (см.
выше) в persistent-клоне.

### Риски

- Отмена повышенного ребёнка посередине протокола не должна оставлять
  «сироту»: родитель закрывает трубу и ждёт `pi.hProcess` (как в текущих
  error-путях, 3 с); если ребёнок завис — не убивать `TerminateProcess`
  (правило проекта), а логировать и оставить дожидаться собственного
  таймаута, пометив сессию осиротевшей; это отдельный сценарий, покрывается
  ручной проверкой.
- Кнопка в рукописном шаблоне — риск ошибки в байтах; проверяется VM-скриншотом
  (skill `vm-ui-test`), плюс `GetDlgItem(hdlg, IDCANCEL) != NULL` в smoke.

### Оценка

M (≈1 день).

---

## S6 — end-session: block reason до принудительного снимка

### Изменения

`win_main.c:1377-1394`: при `WM_QUERYENDSESSION` и грязном документе сначала
`ShutdownBlockReasonCreate(g_main, L"Bred4 is saving a recovery copy…")`,
затем `recovery_write_if_dirty()`; на успехе — `Destroy`; на отказе —
заменить причину на текущую («could not save a recovery copy…») и вернуть
FALSE. Для чистого документа — как сейчас (без создания).

### Тесты и приёмка

Hermetic-теста нет (`win_main*.c` не в таргетах). VM S7-сценарий: большой
грязный документ (≥50 МиБ, чтобы запись заняла секунды) + `WM_QUERYENDSESSION`
из драйвера; в логе проверить порядок `endsession: block created` →
`recovery written` → `allowed`; `ShutdownBlockReasonQuery` — через seam
`win_main_debug_block_reason` (добавить только для тестового драйвера
стенда, не в exe-логику). Ручная проверка — по чек-листу стенда.

### Оценка

S (≈0.25 дня).

---

## S7 — сводный проход P3

Порядок — от дешёвых и безопасных к более рискованным; каждый пункт с
тестом, где он возможен.

1. **`CoUninitialize` в WinRT-direct** (`win_print.cpp:2244-2250`) — scope
   guard на все выходы, включая `RPC_E_CHANGED_MODE` (не снимать чужой
   апартамент). Тест: существующий `test_print_win32` не зовёт direct;
   достаточно code-review + ASan-прогона CLI `--print`.
2. **Self-guard в `d2d_set_find_matches`** (`win_edit_renderer_d2d.c:2988-
   2996`) — вычислить владение один раз. Тест в `test_render_win32`:
   `set_find_matches(r, m, 2, NULL)` затем `set_find_matches(r, m, 0, NULL)`
   не падает и не течёт (ASan).
3. **Flags/query sync в capped-collect** (`win_edit_edit.c:802-824`) —
   добавить `find_query_sync`/`find_flags_sync`, как у соседей. Тест:
   после смены флагов `win_edit_find_total_range` не запускает второй
   полный проход; наблюдается через debug-счётчик полных сканов (добавить
   счётчик к `brd_find_count` seam-ом, если решено).
4. **Очистка оверлея при разрушении виджета** (`win_find.c:1300-1312`,
   `:1496-1507`) — `clear_highlight()` до `memset`. Тест в
   `test_find_win32`: headless-виджет с подсветкой → `win_find_destroy` →
   `win_edit_debug_find_overlay` = 0.
5. **Sweep при open** и **корни** — входят в S4 (пункты 4–5), отдельно не
   повторяются.
6. **`ReleaseCapture` из `WM_CAPTURECHANGED`** (`win_main.c:1078-1084`,
   `:1124-1129`) — guard `GetCapture() == g_main`. Тест: code-review + VM
   (capture в герметичных тестах не трогаем по правилу).
7. **Preview `WM_PAINT`** (`win_print_gdi_window.c:197-199`) — всегда
   `BeginPaint`/`EndPaint`, рисовать только при живой сессии, владельца
   хранить в userdata окна. Code-review + VM-скриншот превью.
8. **WinRT `box`** (`win_print.cpp:1861-1865`, `:1885-1899`) — освобождение
   в `WM_NCDESTROY`, caller освобождает только если userdata не был
   выставлен. Code-review.
9. **Гигиена update/elevation** (`win_cli.c:234-242` — требовать
   `\\.\pipe\`; `win_elevate.c:1118-1131` — энкод до спавна; `win_main.c`
   — лог ребёнка инициализировать до `child_main`; `win_update.c:155-164` —
   проверять `WinHttpSetOption` и при отказе ставить только TLS1.2 с WARN).
   Тест: `test_cli_win32` — `--elevated-save C:\x` отвергается как
   bad request до запуска ребёнка.
10. **Суффиксные/пре-релизные манифесты** — вынести решение отдельно (см.
    «Открытые вопросы»); в S7 не входит.
11. **`win_find_debug_set_highlight_max_bytes(0)`** — клампить к дефолту в
    сеттере; тривиально, тест в `test_find_win32`.

### Гейт

Debug + `test.bat fast` после каждого пункта; `gate.bat` в конце S7.

### Оценка

M (≈1.5 дня).

---

## Порядок и зависимости

1. S1 → отдельный коммит, гейт быстрый (P1-1).
2. S2 → отдельный коммит, ASan-прогон (P1-2).
3. S3 → коммит, `gate.bat` (закрывает блок P2 апдейтера).
4. S4 → коммит, ASan, `gate.bat` (закрывает P2/P3 сохранения).
5. S5 → коммит, VM-отмена, `gate.bat` (закрывает P2 elevation).
6. S6 → коммит, VM end-session (закрывает P2 end-session).
7. S7 → один или два коммита по группам, `gate.bat` в конце.

S3 и S4 не зависят друг от друга, но правят один файл —
`win_file_io.c`; идти последовательно, чтобы не смешивать диффы. S1 и S3
пересекаются в `win_elevate.c` (S1 — `child_update`, S3 — `win_file_io.c`),
конфликтов нет.

## Общие критерии готовности

- Ни один сценарий из `audit_2026-12-25.md` P1/P2 не воспроизводится по коду;
  для каждого есть тест или VM-пункт.
- `test.bat fast` зелёный после этапа; `gate.bat` — после S3, S4, S5, S6,
  S7 и итоговый.
- `build.bat DebugAsan` + Asan-набор на S2/S4.
- Документы: ARCHITECTURE — инвариант «панели не держат документ вне сессии»
  (§ session), обновлённая цепочка проверки обновления (манифест → sha256
  payload → запись), in-place-бэкап и ACL-temp; `win_file_io.h` — честные
  обещания; PLAN — закрытые пункты; memo/log-windows — запись на этап.
- Никаких новых `Sleep`, реального фокуса или чтения настроек в тестах.

## Что не входит

- mac/tty-линии и core (кроме helper-ов, если всплывут; решение отдельно).
- Релизные скрипты/подпись, CI.
- Полный аудит `src/core/**`.
- Изменение поведения суффиксных/пре-релизных версий без отдельного решения.

## Открытые вопросы (решения по умолчанию, подтвердить)

1. **In-place бэкап.** Принять двойную запись на hardlink/симлинках/MAX_PATH
   ради сохранности оригинала (по умолчанию — да).
2. **DACL-клон.** Если получить security descriptor цели нельзя, сохранять
   как сейчас (temp с ACL каталога) с WARN, а не отказывать в сохранении
   (по умолчанию — да).
3. **Sweep при open.** Делать синхронно на UI-потоке (один `FindFirst`),
   ошибки игнорировать (по умолчанию — да).
4. **Пре-релизные манифесты.** Отклонять на этапе проверки обновлений с
   понятным сообщением (вместо «предложили — установка невозможна») —
   отдельным маленьким этапом S8, если автор согласен; по умолчанию —
   вынести из этого прохода.
5. **Текст block reason** — «Bred4 is saving a recovery copy…».

## Проверка плана

По практике проекта план перед реализацией проходит независимый аудит
(как `audit_plan_p3_2026-12-25.md`). Следующий шаг — такой аудит этого
плана; после него — S1.
