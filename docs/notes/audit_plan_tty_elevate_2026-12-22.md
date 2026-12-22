# Аудит плана: elevated-save в TTY (Linux-first, sudo + UDS)

Аудит `docs/notes/plan_tty_elevate_2026-12-22.md` и архитектурных заметок
`docs/notes/audit/audit22.12.26/2/tty_elevate_architecture_notes.md`
(2026-12-22). Вердикт: **changes-required** — направление и решения Q1–Q16
верные, но до кода нужно закрыть несколько P1-деталей интеграции с
существующим TTY-кодом и политикой ФС; часть из них в плане только
названа, без точного контракта.

## P1 — требуют уточнения/фиксации до реализации

**P1-1. Политика ФС и границы `tty_file_io.c`.**
`tests/check_fs_policy_tty.cmake` запрещает прямые FS-вызовы вне
`tty_file_io.c` и отдельно ограничивает вызовы `tty_file_*` по файлам.
План говорит «новые wrapper'ы», но до кода нужен явный список API и
allowlist:
- `openat`/`renameat`/`unlinkat`/`fchown`/`fchmod`/`flistxattr`/
  `fgetxattr`/`fsetxattr`/`stat`/`statvfs`/`ioctl(FS_IOC_GETFLAGS)`/
  `readlink("/proc/self/fd/...")`/`mkdtemp`/`chmod`/`unlink`/`rmdir` —
  только в `tty_file_io.c` (Linux-ветка под `#ifdef __linux__`);
- `tty_elevate.c` вызывает только новые `tty_file_*` обёртки; для
  `tty_session.c` при необходимости расширить `wrap_*` в
  `check_fs_policy_tty.cmake`;
- `tty_elevate.c` (Linux-only) должен компилироваться на macOS
  (пустой/stub-модуль или `#ifdef __linux__` вокруг всего, без
  Linux-заголовков и `SO_PEERCRED`), `tty_file_io.c` — сохранять
  macOS-сборку; `tty_main.c` не должен ломать macOS CLI;
- CMake: где живёт `tty_elevate.c` (`BRED4_TTY_SOURCES` vs app objs),
  новый `test_tty_elevate`, обновление `bred4_add_tty_test`, WSL/Linux
  сборка; проверить `policy_selftest`/`test_hermetic`.
Без этого реализация почти гарантированно упрётся в политику или
сломает macOS-сборку.

**P1-2. Контракт `tty_session_save` и точки входа Save/Save As/overwrite.**
В текущем коде `tty_session_save(a)` — `bool`, и её напрямую вызывают:
`tty_session_save_flow`, `tty_keys.c` (ветка `TTY_CONFIRM_OVERWRITE`,
строки ~632 и ~680), `tty_prompt.c` (Save As ~909 exit/continue).
Нельзя просто вернуть `false` и выставить `TTY_MODE_CONFIRM`: вызывающие
сбросят `save_resume`, перезатрут `confirm_goal` или повторят запись.
Нужно до кода зафиксировать state machine:
- явный результат `TTY_SAVE_OK / TTY_SAVE_FAILED / TTY_SAVE_NEED_ELEVATE`
  (или equivalent) и обновить **все** call sites;
- при `NEED_ELEVATE` сохранить `confirm_goal` (например, исходный QUIT/
  OPEN_RECENT/OVERWRITE) и `save_resume`; после успеха elevated-save
  вызвать существующий `tty_keys_confirm_resume`/`save_resume`-контур;
- `TTY_CONFIRM_ELEVATE` должен быть отдельной целью; в `handle_confirm`
  текущее правило `Enter -> 'y'` (строка ~711) для него **запрещено**:
  `y/Y` — yes, `n/N/Enter/Esc` — no; добавить отрисовку строки
  `Save with administrator rights? [y/N]` в `tty_render.c`;
- проверить существующий `TTY_CONFIRM_OVERWRITE` + disk-changed сценарий:
  после подтверждения overwrite baseline для elevated-save должен быть
  свежим, а не старым `s->disk` (см. P1-4).

**P1-3. Job control, сигналы и восстановление терминала.**
`tty_app.c` ставит обработчики `SIGINT/SIGTERM/SIGHUP/SIGTSTP`, а
`tty_term.c` — `SIGWINCH`. Если parent и sudo/child остаются в одной
foreground process group, `Ctrl+C` на пароле/child-промпте:
- отправит SIGINT и parent'у → `g_sig_quit` → редактор выйдет после
  save-flow;
- `Ctrl+Z` остановит весь pgrp, включая parent;
- `SIGTTOU`/возврат pgrp может убить/подвесить parent.
План должен явно описать:
- `setpgid` child, `tcsetpgrp(tty, child_pgid)`, parent временно
  игнорирует/блокирует `SIGTTOU` (и `SIGINT/SIGTSTP` на время чужого
  foreground, если они не должны убивать parent), `waitpid` с
  `WUNTRACED`/учётом сигналов, затем `tcsetpgrp` обратно;
- восстановление termios/alt-screen/курсора/`SIGWINCH`/pgrp на **всех**
  путях (fork/exec fail, `tcsetpgrp` fail, сигнал, kill child, отмена);
- `tcflush(STDIN_FILENO, TCIFLUSH)` перед возвратом raw mode, чтобы
  `Enter`/мусор с пароля/промпта не попал в документ;
- если stdin/`/dev/tty` не tty или controlling tty нет — не предлагать
  повышение; понятная ошибка;
- `tty_app_suspend` уже выходит из alt-screen/raw, но проверку
  восстановления после sudo/child (включая `SIGWINCH`/resize) добавить в
  тесты/приёмку.

**P1-4. TOCTOU/revalidation и свежий baseline.**
В заметках для обычного Save предложено передавать `s->disk` как
baseline. Это неверно для сценария `TTY_CONFIRM_OVERWRITE`: после
подтверждения перезаписи `s->disk` всё ещё описывает старую версию, и
child вернёт `CHANGED` на неизменённом файле. Нужно:
- baseline всегда снимать свежим `stat(target)` непосредственно перед
  запуском sudo (после `y` в TUI и после overwrite-confirm); для 0600
  Save As — так же;
- child: открыть `base_fd`, сверить baseline; после child-подтверждения
  **повторно** проверить `fstatat(dir_fd, leaf)`/открытый fd (dev/ino/
  size/mtim/mode/uid/gid/nlink) до записи и перед rename; при
  расхождении — `CHANGED` без записи;
- для hardlink `nlink>1` — открыть write-fd после revalidation и ещё раз
  сверить fstat, иначе писать в старый inode/новый файл;
- зафиксировать остаточную гонку между последней проверкой и `renameat`
  (Linux не даёт compare-and-swap rename по inode): задокументировать и
  покрыть тестом «target изменён во время child-подтверждения»; не
  считать проверку до prompt достаточной.

**P1-5. Event-loop parent при работе с UDS и sudo.**
Нельзя после `fork/execve(sudo)` просто ждать `waitpid`, а затем
`accept`: при отказе sudo/неверном пароле child не подключится — parent
должен увидеть выход sudo; при успехе child подключается и ждёт
payload/result. Нужен явный poll-цикл:
- одновременный `poll` listen/client fd и периодический `waitpid(pid,
  WNOHANG)` (или self-pipe по SIGCHLD), обработка partial read/write,
  `EINTR`, сигналов, `POLLHUP`;
- если child не подключился до выхода sudo — диагностика sudo/ошибки
  аутентификации, а не `Save cancelled`;
- если parent/терминал убит — закрытие UDS; child во время `Continue?`
  `poll`-ит `/dev/tty` и сокет и отменяется по `POLLHUP/POLLERR`;
- после получения result/exit code — `kill`/wait оставшегося child при
  ошибке, закрытие сокета, очистка каталога сокета в `finally`;
- убедиться, что пароль sudo читается самим sudo (не parent), а parent
  не держит terminal raw/alt-screen в это время.

**P1-6. Метаданные: `ENOTSUP`, `fsync(dir_fd)` и SELinux/caps.**
- Уточнить политику xattr: `fsetxattr` `ENOTSUP/EOPNOTSUPP` допустимо
  пропускать только для неподдерживаемого namespace/ФС; `EPERM`,
  `ENOSPC`, `EIO`, `EDQUOT` — fail-closed с `unlinkat(temp)`. Нужно
  решить/проверить, что делать с `security.selinux`,
  `security.capability`, `system.posix_acl_access` на WSL/ext4 и на
  SELinux-хосте; скопировать все xattr из `base_fd`, не только
  избранные; проверить порядок `fchown` → `fchmod` → xattr (иначе
  `fchown` сбросит caps/setid, ACL изменит group-маску).
- `fsync(temp_fd)` должен быть и после записи контента, и после
  метаданных/xattr; `fsync(dir_fd)` после `renameat` — best-effort как
  в текущем `tty_file_write_atomic` (ошибка fsync каталога после
  успешного rename не должна превращать уже записанный target в
  «ошибку без записи»; зафиксировать поведение).
- При любой ошибке до `renameat` обязательно `unlinkat(dir_fd,tmp)`; при
  ошибке после `renameat` (например, чтение SHA/stat) — не удалять
  target; проверить, что parent read-back либо подтверждает payload,
  либо честно оставляет dirty.
- `fchmod(mode & 0777)` сбрасывает setuid/setgid (паритет с Windows);
  sticky/спецбиты обсудить/зафиксировать.

**P1-7. Проверка `SO_PEERCRED`/`/proc/<pid>/exe` без ложных отказов.**
- `SO_PEERCRED` на Linux даёт `pid/uid/gid`; требование «uid == 0 и
  euid == 0» проверить по `struct ucred` + при необходимости
  `/proc/<pid>/status` (строка `Uid:`), т.к. одного `uid` из
  `SO_PEERCRED` может быть недостаточно для проверки euid;
- сравнивать `stat("/proc/<pid>/exe")` и `stat("/proc/self/exe")` по
  `st_dev`/`st_ino` (не строки readlink — суффикс ` (deleted)`),
  зафиксировать self inode до spawn; учитывать гонку: pid может выйти
  между `SO_PEERCRED` и stat — трактовать как отказ/повтор;
- если `/proc` недоступен (контейнер/скрытый proc) или проверка
  невозможна — fail-closed с понятной ошибкой (не принимать соединение);
- nonce — 128-bit из CSPRNG, только по сокету; child эхо-возвращает;
  parent проверяет nonce до отправки/после ответа.

## P2 — важные уточнения

**P2-1. `sudo` и окружение.**
- Проверить на WSL, что `sudo` с очищенным `envp` (`TERM`, `LANG`/
  `LC_ALL`, `PATH=/usr/sbin:/usr/bin:/sbin:/bin`) корректно показывает
  пароль/ошибки и не требует `HOME`; при необходимости добавить только
  безопасные locale-переменные.
- Статические пути `/usr/bin/sudo`, `/bin/sudo`: `stat` следует symlink,
  проверить `st_uid==0`, `S_ISUID`, отсутствие group/other write;
  `/bin/sudo` может быть symlink — не отклонять.
- `readlink("/proc/self/exe")` + ` (deleted)` проверять **до**
  TUI-вопроса/запуска; зафиксировать self dev/ino; сообщение
  `Cannot elevate: editor binary was updated on disk, please restart br4`.

**P2-2. UDS каталог/путь.**
- `$XDG_RUNTIME_DIR` может отсутствовать/быть длинным/не 0700 — проверять
  owned euid и mode; `sun_path` <= 107; иначе `mkdtemp("/tmp/...")`.
- `mkdtemp`/socket chmod/cleanup — через `tty_file_io` wrappers; при
  ошибке bind/accept падать до sudo; `finally` unlink сокета и `rmdir`
  каталога; затирать путь/буферы `explicit_bzero`.
- Проверить, что сокет не остаётся при SIGINT/SIGTERM/kill parent
  (atexit/signal cleanup или child cleanup при HUP).

**P2-3. Child `/dev/tty` и промпт.**
- `open("/dev/tty", O_RDWR|O_NOCTTY|O_CLOEXEC)`; если нет controlling
  tty, но stdin/out — tty? Проверить WSL/SSH/local; при ошибке — отказ,
  не писать.
- `poll` `/dev/tty` + socket; `Ctrl+C`/EOF/сигналы/POLLHUP; санитизация
  пути (управляющие ASCII, DEL, C1 UTF-8, bidi U+202A–202E/U+2066–2069,
  возможно U+200E/U+200F/061C); canonical path via `/proc/self/fd`,
  `Requested path` при отличии.
- `default No`: пустой Enter/неверный символ — повторять/No? Зафиксировать
  (пустой Enter = No, неверный символ — переспросить или No; рекомендую
  No без повторного цикла).

**P2-4. Протокол/лимиты.**
- Явные размеры/лимиты `PATH_MAX`/target bytes/`WIN_ELEVATE_MAX_PAYLOAD`
  аналог (например 600 MiB), overflow-safe codec, magic/version, reject
  unknown flags/version, `_Static_assert`;
- `target` path UTF-8 без embedded NUL, только абсолютный, после
  display-санитизации; request/response проверять до выделения больших
  буферов;
- версия/exit-code таблица и несовпадение version → fail-closed;
- `explicit_bzero` для payload/ключей/SHA contexts.

**P2-5. Read-back fallback.**
- Q10/Q13 разрешают принять child-ответ при `open -> EACCES` и
  совпадении `stat`; заметки дополнительно предлагают принимать при
  `stat -> EACCES`, если response nonce/SHA валиден. Это ослабляет
  независимую проверку: зафиксировать как документированный residual
  (или ограничить только `open EACCES` + `stat` успешен); проверить, что
  response был получен от аутентифицированного root-соединения с nonce и
  child SHA, и что `exit_code == 0`.
- При успехе `s->disk` обновлять из final stat (`exists`, `size`,
  `mtime_ns`), не вызывать `tty_file_stat_ex` для 0600 (он вернёт
  нечитаемый/ложный baseline); обновить `session_abs_path`/MRU/recovery
  как в `tty_session_save`.

**P2-6. TTY state/UX.**
- `TTY_CONFIRM_ELEVATE` отрисовка/клавиши/Enter=No/Esc=No; `save_resume`
  и `confirm_goal` не терять; сообщение `Save cancelled` не должно
  затирать `pending`/recovery; `tty_app_suspend` перед sudo и
  `tty_app_resume` после — проверить, что `recovery_flush` вызывается до
  suspend, а после успеха `tty_recovery_drop`.
- Различать `No` TUI → `Save cancelled`, sudo auth fail (no connect) →
  `Cannot save file: sudo ...`, child `Cancel` → `Save cancelled`,
  `CHANGED` → точная строка, verify fail → ошибка; всё через
  `session_message`/`session_set_error` с dirty/recovery нетронутыми.
- `tcflush` после waitpid до raw mode; проверить, что введённые в TUI
  до suspend символы не попадут в документ/пароль.

**P2-7. Тестируемость/CMake/macOS.**
- `test_tty_elevate` с fake spawn/peer seam; тесты не должны требовать
  sudo/root; метаданные (fchown/fchmod/xattr) тестировать на temp-файле
  под текущим uid; SELinux/ACL — skip если ФС не поддерживает; отдельный
  ручной WSL-чек-лист с настоящим sudo.
- Проверить сборку WSL/Linux (`cmake`/ctest) + `check_fs_policy_tty` +
  `test_hermetic`; Windows `gate.bat` не затронут; macOS TTY-компиляция
  с Linux-guard/stub.

## P3 — мелкие/на потом

- NixOS `/run/wrappers/bin/sudo` и macOS TTY — отдельные этапы.
- Точные тексты статусных сообщений и локализация (UI English-only).
- Возможный `Stop waiting`/Cancel child — вне этапа.
- После реализации обновить `docs/ARCHITECTURE.md`, `docs/PLAN.md`,
  `memo/facts-windows.md`/`facts-common.md`, `memo/log-*.md`, README
  приёмки.

## Что исправить в плане до кода

1. Зафиксировать точный список новых `tty_file_*` API, allowlist в
   `check_fs_policy_tty.cmake`, CMake target и macOS-guard (P1-1).
2. Описать переходы `tty_session_save`/`TTY_CONFIRM_ELEVATE` и обновить
   все call sites, включая Enter=No и `save_resume` (P1-2).
3. Детализировать job-control/signal восстановление parent (P1-3).
4. Явно закрепить свежий baseline после overwrite-confirm, child
   revalidation до/перед rename, остаточную TOCTOU-гонку (P1-4).
5. Специфицировать parent poll-цикл UDS + waitpid и классификацию
   «sudo не подключился» (P1-5).
6. Уточнить xattr/ENOTSUP/fsync(dir) и peer-credential проверки
   (P1-6/P1-7).
