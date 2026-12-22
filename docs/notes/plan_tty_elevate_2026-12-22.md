# План: elevated-save в TTY (`br4`, Linux-first) через sudo + Unix socket

Статус: ред. 1 — план этапа на 2026-12-22, реализация **не начата**.
Основание: grilling Q1–Q16, архитектурные заметки
`docs/notes/audit/audit22.12.26/2/tty_elevate_architecture_notes.md`,
Windows-реализация elevated save (`win_elevate.[ch]`) как эталон
security-контура, но без переноса Win32-кода в POSIX.

## 1. Цель и границы

Дать TUI-редактору `br4` на Linux возможность сохранить открытый
защищённый файл (например root-owned `0644`/`0600` в `/etc`), когда
обычный `tty_file_write_atomic` вернул `EACCES`, через явное подтверждение
в TUI, `sudo` и обязательное подтверждение в elevated-child, с атомарной
записью, сохранением метаданных и fail-closed проверкой результата.

Не входит в этап:
- macOS GUI (не трогаем) и macOS TTY (отдельный этап позже; код держим
  Linux-first с `#ifdef __linux__`/заготовками под POSIX);
- создание нового файла в защищённом каталоге (Q7 — только существующий
  файл; `creating new file` не поддерживаем);
- `doas`/`pkexec`/`sudo` из `$PATH` (Q11 — только фиксированные пути);
- принудительный `sudo -k` (Q3 — штатный кэш sudo);
- таймер/кнопка Cancel в child-подтверждении (Q5 — интерактивный терминал,
  отмена Ctrl+C/EOF/сигнал/закрытие сокета parent'а);
- изменение core и Win32-кода (Q12);
- seen-флаги/кэширование разрешения в редакторе (Q2 — всегда явный вопрос);
- NixOS-путь `/run/wrappers/bin/sudo` (backlog, при необходимости
  добавляется третьим элементом фиксированного списка).

## 2. Пользовательский сценарий и состояния

1. `Ctrl+S` / Save As проходит существующий путь `tty_session`:
   `tty_file_write_atomic` возвращает ошибку доступа (`EACCES`/`EPERM`);
   для disk-changed сначала работает существующий `TTY_CONFIRM_OVERWRITE`.
2. Guard (раздел 3) решает, можно ли предлагать повышение. Если да —
   TUI-режим подтверждения: `Save with administrator rights? [y/N]`
   (default **No**; `n/N/Enter/Esc` = No; только явный `y/Y` = Yes;
   без seen-флага, спрашивать каждый раз).
3. На `No`: сообщение `Save cancelled`, документ dirty, recovery не
   трогаем, никаких автоматических Save As/диалогов.
4. На `y`: перед suspend актуализировать recovery snapshot
   (`tty_recovery_flush`), снять TUI (`tty_app_suspend`: выход из
   alt-screen, восстановление termios/cursor, сброс decoder/paste).
   Терминал становится обычным; parent запускает `sudo` (раздел 5) и
   обслуживает UDS-сокет, пока child работает.
5. `sudo` может спросить пароль/показать ошибку в терминале; child печатает
   в `/dev/tty` подтверждение `Continue? [y/N]` (полный экранированный
   путь, размер, `replacing existing file`, default No; без таймера;
   отмена по `Ctrl+C`/EOF/сигналам/закрытию сокета parent'а).
6. После `waitpid` parent восстанавливает foreground pgrp/TUI
   (`tty_app_resume`), делает `tcflush(STDIN_FILENO, TCIFLUSH)`, проверяет
   результат (раздел 8), обновляет состояние или оставляет dirty и
   показывает короткое сообщение:
   - успех — обычное поведение save; при read-back `EACCES`, принятом по
     child-ответу, `Saved (elevated; verified by child)`;
   - `No`/`Cancel`/ошибка sudo/ошибка записи — `Save cancelled` или
     `Cannot save file: ...`;
   - `CHANGED` — `The file changed on disk and was not saved. Press Ctrl+S
     again to resolve.` (следующий Ctrl+S идёт через существующий
     `disk_changed`/`TTY_CONFIRM_OVERWRITE`).
7. Если child ни разу не подключился к UDS до выхода `sudo` — это отказ
   sudo/аутентификации (а не `Save cancelled`): сообщение с диагностикой
   sudo.
8. После успешного Save As/сохранения — обычный `save_resume`-контур
   (`tty_keys_confirm_resume`), как у обычного Save; при ошибке
   `save_resume` сбрасывается.

## 3. Preflight-guard'ы и baseline

Выполняются в parent до TUI-вопроса (и по возможности без sudo):

- Уже `geteuid() == 0` — sudo не предлагать, обычная ошибка/Save As.
- `stat(path)` (следует symlink):
  - ошибка `EACCES` (например каталог `0700 root:root`, нельзя проверить
    тип/права) или `ENOENT` (новый файл — Q7) → не предлагать sudo,
    сообщение/Save As;
  - `!S_ISREG(st.st_mode)` (каталог/FIFO/device/socket) → отказ;
  - `(st.st_mode & 0222) == 0` (0444/0440/0400) → трактовать как
    read-only, не предлагать sudo (Q6);
  - `statvfs(path)`: `ST_RDONLY` → отказ без sudo;
  - immutable: если файл открывается на чтение (`O_RDONLY|O_CLOEXEC`,
    включая root-only 0600, где parent получит `EACCES` — тогда проверку
    immutable делает child до записи), `ioctl(FS_IOC_GETFLAGS)` +
    `FS_IMMUTABLE_FL` → отказ;
  - существующий root-only `0600`/`0640` с write-битом в mode
    **разрешается** (Q15) без preflight `R_OK`; parent может делать
    `stat`, baseline снимается непосредственно перед запуском sudo.
- Baseline для child: **свежий `stat(target)`** непосредственно перед
  запуском sudo (после TUI-вопроса и после любого `TTY_CONFIRM_OVERWRITE`),
  поля: `st_dev`, `st_ino`, `st_size`, `st_mtim` (sec+nsec), `st_mode`,
  `st_uid`, `st_gid`, `st_nlink`. Не использовать устаревший `s->disk`
  после подтверждённого overwrite (см. аудит).
- Перед показом TUI-вопроса проверяется наличие/исполняемость фиксированного
  sudo, `/proc/self/exe` и валидность пути.

## 4. TTY-вопрос и новые состояния

- Новый `TtyConfirmGoal` `TTY_CONFIRM_ELEVATE` (в `tty_prompt.h`), отрисовка
  строки `Save with administrator rights? [y/N]` в `tty_render.c`.
- `tty_keys.c`: для `TTY_CONFIRM_ELEVATE` **не** использовать текущее
  поведение `Enter -> 'y'`; только `y/Y` = yes, `n/N/Enter/Esc` = no;
  на yes вызвать elevated-save-flow, на no — сообщение и dirty.
- `tty_session_save`: ввести явный результат/флаг
  (`OK`/`FAILED`/`NEED_ELEVATE` или эквивалент), чтобы корректно
  обработать все точки входа: `tty_session_save_flow`,
  `TTY_CONFIRM_OVERWRITE` в `tty_keys.c`, Save As (`tty_prompt.c`),
  `save_resume`; при `NEED_ELEVATE` переходить в `TTY_MODE_CONFIRM` без
  потери `confirm_goal`/`save_resume`.
- Guard и preflight выполняются до перехода в `TTY_MODE_CONFIRM`.

## 5. Терминал, sudo и elevated-child

### 5.1 Suspend/resume и job control

- Parent: `tty_app_suspend(a)` (выход из alt-screen, `term_raw_leave`,
  сброс decode/paste) + сброс курсора; перед suspend — recovery flush.
- Запуск `sudo` в отдельной process group:
  `fork` → `setpgid(0,0)` → `tcsetpgrp(STDIN_FILENO, child_pgid)` →
  `execve`; parent временно игнорирует/маскирует `SIGTTOU` вокруг
  `tcsetpgrp` и восстанавливает обработчики; waitpid с учётом
  `WUNTRACED`/сигналов; после завершения — `tcsetpgrp` обратно на pgrp
  parent'а, `tcflush(STDIN_FILENO, TCIFLUSH)`, восстановление терминала.
- `Ctrl+C`/`Ctrl+Z` на промпте sudo/child идут только в foreground pgrp
  child/sudo, не в parent TUI; на всех путях (fork/exec fail, signal,
  kill) терминал/foreground pgrp/обработчики восстанавливаются.
- Если stdin не tty/нет controlling tty — повышение не предлагать,
  понятная ошибка.

### 5.2 Запуск sudo

- Только фиксированные пути: `/usr/bin/sudo`, `/bin/sudo` (без `$PATH`);
  `stat` проверяет `st_uid == 0` и `S_ISUID`; иначе отказ без запуска.
- Абсолютный путь к `br4`: `readlink("/proc/self/exe")`; если строка
  заканчивается на `" (deleted)"` или stat невалиден — отказ с
  `Cannot elevate: editor binary was updated on disk, please restart br4`;
  зафиксировать `st_dev/st_ino` self exe до spawn для peer-check.
- argv строго: `sudo`, `--`, `<abs_br4>`, `--elevated-save`, `<socket>`.
  `nonce` и payload в argv **не** передаются (только по UDS). `sudo -k`
  не используется (Q3).
- Очищенный `envp`: только `TERM`, `LANG`/`LC_ALL` (если валидны) и
  `PATH=/usr/sbin:/usr/bin:/sbin:/bin`; без `LD_PRELOAD`, `SUDO_ASKPASS`,
  `HOME`/пользовательских переменных.
- `--elevated-save <socket>` обрабатывается в `tty_main` до `tty_app_init`,
  prefs, истории и recovery; строго `argc == 3`; при смешивании с другими
  аргументами — fatal exit; child не создаёт файлов в `$HOME`.
- Sudo/child печатают в терминал; после их завершения parent возвращает
  alt-screen и выводит итог в статусной строке.

## 6. UDS IPC и протокол

- Каталог сокета: `$XDG_RUNTIME_DIR` (проверить, что каталог существует,
  owned euid, mode `0700`), иначе `mkdtemp("/tmp/bred4-elevate.XXXXXX")`
  (`0700`); сокет `sock` внутри, `chmod 0600`; длина `sun_path` проверяется;
  cleanup (`unlink` сокета, `rmdir` каталога) на всех путях.
- `AF_UNIX`, `SOCK_STREAM|SOCK_CLOEXEC` (listen в parent). После accept:
  - `SO_PEERCRED` (Linux): проверить `uid == 0` и `euid == 0` (дополнительно
    `/proc/<pid>/status` Uid строка при необходимости), а также
    `stat("/proc/<pid>/exe")` совпадает по `st_dev`/`st_ino` с заранее
    снятым `stat("/proc/self/exe")` (сравнение строк readlink ненадёжно
    из-за `" (deleted)"`);
  - при несоответствии — закрыть соединение/отказ без отправки payload.
- Parent после успешной аутентификации отправляет request header + target
  path (UTF-8 с NUL) + payload; параллельно poll'ит сокет и `waitpid(...,
  WNOHANG)`, чтобы обнаружить отказ sudo (child не подключился/вышел) и
  корректно дождаться результата; без блокирующего accept навсегда.
- Framed binary-протокол (explicit little-endian codec, `_Static_assert`
  размеров, magic/version, лимит payload, проверки длин/overflow):
  - request: magic/version/flags, nonce[16], target_len, baseline
    (dev/ino/size/mtime_sec/mtime_nsec/mode/uid/gid/nlink), payload_len,
    payload_sha256[32]; далее target bytes и payload;
  - response: magic/version/status/errno, nonce[16], payload_size,
    payload_sha256[32], final_size, final_sha256[32], final stat
    (dev/ino/mtime_sec/nsec/mode/uid/gid/nlink);
  - статусы/exit code по образцу Windows: `ok=0`, `changed=10`,
    `write_failed=11`, `cancelled=12`, `bad_request=13`, `not_root=14`,
    `verify_failed=15`.
- Nonce генерируется parent (`getrandom`/`/dev/urandom`) и передаётся
  только по сокету; child проверяет/эхо-возвращает его.
- После передачи/обработки payload буферы с документом/SHA-контексты
  затираются (`explicit_bzero`/volatile-zero) перед `free`.

## 7. Child: подтверждение, запись, метаданные

- Child (root): проверяет `geteuid()==0` (иначе `not_root`), читает
  request по сокету, валидирует magic/version/длины/SHA/target path
  (абсолютный, без NUL внутри, длина <= PATH_MAX, не каталог).
- Открывает `/dev/tty` (`O_RDWR|O_NOCTTY`); при ошибке — fail без записи.
- Открывает target `base_fd = open(target, O_RDONLY|O_CLOEXEC)` (без
  `O_NOFOLLOW`, symlink разрешается); `fstat(base_fd)` сверяет baseline
  (`dev/ino/size/mtime/mode/uid/gid/nlink`); mismatch → `CHANGED` без
  записи. Канонический реальный путь получает через
  `readlink("/proc/self/fd/<base_fd>")`, родительский каталог открывает
  `dir_fd = open(dir, O_DIRECTORY|O_RDONLY|O_CLOEXEC)`; проверяет
  `S_ISREG`, write-бит, `statvfs` `ST_RDONLY`, `FS_IMMUTABLE_FL` (root
  может проверить даже 0600/нечитаемый parent'у файл).
- Child-подтверждение: печатает в `/dev/tty` (после санитизации
  управляющих ASCII `0x00–0x1F`, DEL `0x7F`, C1 `0x80–0x9F`, bidi
  `U+202A–U+202E`, `U+2066–U+2069`) `Full path: <final>` (и `Requested
  path`, если symlink изменил путь), `Size: ... bytes`, `Action:
  replacing existing file`, затем `Continue? [y/N] `; читает строку с
  default No; `poll` одновременно `/dev/tty` и сокет (`POLLHUP|POLLERR` —
  отмена если parent умер/закрыл сокет); Ctrl+C/EOF/SIGTERM/SIGHUP —
  отмена без записи; без таймера.
- После подтверждения повторно проверяет, что `fstatat(dir_fd, leaf)`
  (и/или повторно открытый target) всё ещё совпадает с baseline/base_fd
  (TOCTOU); иначе `CHANGED`.
- Запись:
  - **`st_nlink > 1`**: открыть target на запись (канонический путь,
    `O_WRONLY|O_CLOEXEC|O_NOFOLLOW`, проверить fstat == baseline),
    `ftruncate(0)`, write всех байт, `fsync`; метаданные/inode/hardlinks
    сохраняются; при ошибке/частичной записи — ошибка, parent read-back
    не даст ложный успех.
  - **Иначе**: temp в `dir_fd` с случайным именем (`getrandom`),
    `openat(dir_fd, tmp, O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,
    0600)`; запись всех байт; `fsync(temp_fd)`; вычислить SHA-256
    перечитыванием temp_fd с offset 0; сверить с payload SHA; затем
    `fchown(temp_fd, base_uid, base_gid)` (до `fchmod`), `fchmod(temp_fd,
    base_mode & 0777)` (setuid/setgid сбрасываются), скопировать все
    xattrs из `base_fd` (`flistxattr`/`fgetxattr`/`fsetxattr`, включая
    `system.posix_acl_access` и `security.selinux`/capability); ошибки
    `ENOSPC`/`EPERM`/`EIO`/прочие — fail-closed (unlink temp, target не
    менять); `ENOTSUP`/`EOPNOTSUPP` для неподдерживаемого namespace/ФС
    допустимо пропустить; `fsync(temp_fd)` ещё раз; повторно проверить
    `fstatat(dir_fd, leaf)` == baseline; `renameat(dir_fd, tmp, dir_fd,
    leaf)`; `fsync(dir_fd)`. При любой ошибке до rename — `unlinkat`
    временного файла.
- После записи child считает SHA-256 итогового содержимого (для temp —
  уже посчитанный/после rename тот же inode; для in-place — перечитать
  target), `fstat` final, отправляет response (status/errno/SHA/final
  stat), возвращает exit code; на ошибках/отмене закрывает сокет/tty и
  выходит с соответствующим кодом.

## 8. Parent: сбор результата, верификация, commit

- Parent poll-цикл обслуживает UDS и `waitpid`; после завершения child:
  - если соединения не было / child не подключился → отказ sudo/
    аутентификации; сообщение, dirty, recovery не трогаем;
  - если было подключение: прочитать response, дождаться exit code.
- Проверка: `exit_code == 0`, response magic/version/status OK, nonce
  совпадает, payload_size/размер и SHA-256 совпадают с отправленным
  payload, final_size/final_sha совпадают.
- Независимый read-back в parent:
  - открыть target на чтение; при успехе — сравнить размер/байты (или
    SHA-256) с payload и `stat` с final stat (dev/ino/size/mtim);
    несовпадение → fail-closed (dirty, recovery не трогаем, ошибка);
  - `open` → `EACCES` (например `0600 root:root`), но `stat(target)`
    совпадает с final stat из response → успех с предупреждением
    `Saved (elevated; verified by child)`;
  - `stat(target)` тоже `EACCES` (права каталога изменились после
    preflight), но response прошёл проверку nonce/SHA/размера → успех с
    тем же предупреждением (задокументированный fallback; см. аудит).
- При успехе обновить состояние как в `tty_session_save`: `s->path`/
  canonical/abs, `tty_session_note_path`, `s->disk` из final stat
  (`exists=true`, `size`, `mtime_ns`), `saved_once=true`,
  `brd_doc_mark_saved`, `tty_recovery_drop`, `brd_mru_touch`, encoding в
  MRU, `flo_squeeze`; затем `save_resume`/`tty_keys_confirm_resume`.
  Обычное сообщение save; при fallback — предупреждение Q13.
- При `CHANGED`/`cancelled`/ошибке — dirty/recovery не менять, короткое
  сообщение (Q15), `save_resume=false`; на `CHANGED` следующий Ctrl+S
  использует существующий `tty_session_disk_changed` →
  `TTY_CONFIRM_OVERWRITE`.

## 9. Файлы, fs policy, CMake

- `src/platform/tty/tty_elevate.[ch]` — UDS, peer-check, протокол/SHA-256,
  spawn sudo/child, parent poll/wait, child confirmation/flow, statuses;
  без прямых POSIX FS-вызовов (кроме socket/poll/fork/exec/wait/tty?).
- `src/platform/tty/tty_file_io.[ch]` — расширение единственного
  FS-владельца (политика `check_fs_policy_tty.cmake`):
  - identity/stat для preflight (stat/statvfs/immutable/readable);
  - private runtime dir/socket path (`mkdtemp`/chmod/unlink);
  - `/dev/tty` open helper (если политика требует);
  - `/proc/self/exe`, `/proc/<pid>/exe` stat/readlink, sudo stat;
  - canonical target через `/proc/self/fd`, verified elevated write
    (`openat`/temp/xattrs/fchown/fchmod/renameat/in-place/fsync/cleanup),
    read-back compare, final stat; Linux-специфика под `#ifdef __linux__`,
    macOS-компиляция сохраняется (stub/guard).
- `check_fs_policy_tty.cmake`: новые wrapper'ы и allowlist вызовов
  (`tty_elevate.c`, `tty_session.c` при необходимости); `tty_elevate.c`
  не получает прямых FS-токенов.
- `tty_main.c`: ранний разбор `--elevated-save` до `tty_app_init`/prefs/
  истории/recovery, строгий `argc==3`, fatal при смешении.
- `tty_prompt.h`/`tty_keys.c`/`tty_render.c`: `TTY_CONFIRM_ELEVATE`,
  `[y/N]` с Enter/Esc=No, вызов elevated-flow.
- `tty_session.c`: результат save с `NEED_ELEVATE`, обновление состояния
  после elevated success, интеграция с существующими confirm/overwrite/
  Save As/`save_resume`.
- CMake: `tty_elevate.c` в TTY sources (или app objs — решить при
  реализации с учётом `test_tty_*`), новый `test_tty_elevate` с seam;
  WSL/Linux сборка; Windows `gate.bat` не ломается (tty файлы не в
  Win32-сборке, но `check_fs_policy_tty` и mac-компиляция проверяются).
- `tests/test_tty_file_io`/новый `tests/test_tty_elevate.c`: unit-тесты
  seam (protocol/SHA/guard/metadata/symlink/hardlink/readback/статусы);
  ручной WSL чек-лист в `docs/notes/`.

## 10. Тестирование и приёмка

- CTest/unit на Linux без sudo: fake spawn/peer seam (как
  `tty_print_exec`/`tty_clip_exec`), проверка: SHA-256, codec
  roundtrip/tamper/limits, guard'ы (EACCES/0444/EROFS/immutable/каталог/
  ENOENT/stat EACCES/уже root), baseline/CHANGED, metadata copy (uid/gid/
  mode/user xattr/ACL при наличии), symlink/hardlink, readback normal/
  EACCES/stat EACCES/несовпадение, статусы/сообщения, cleanup temp/socket.
- `test_tty_file_io`/`test_tty_app`/`test_tty_prompt` (если затронуты)
  зелёные; `check_fs_policy_tty`, `test_hermetic`, `policy_selftest`
  зелёные; WSL Linux-сборка (`cmake`/ctest) без регрессий; Windows
  `gate.bat` Debug 83/83 + perf 6/6 без изменений.
- Ручная WSL-приёмка с настоящим sudo (пароль вводит пользователь):
  - обычный Save защищённого root-owned `0644`/`0600` в `/etc`-подобном
    каталоге: TUI `[y/N]`, пароль sudo, child `Continue? [y/N]`, `y` —
    запись/проверка/сообщение; `Enter`/`Esc` — отмена;
  - неверный пароль/Ctrl+C на sudo, нет sudo/не в sudoers, не-tty;
  - child Cancel/Enter/EOF/Ctrl+C, kill parent во время child-подтверждения
    (child завершается без записи), target изменён во время подтверждения
    (`CHANGED` без перезаписи);
  - Save As существующего `0600 root:root` (без preflight R_OK) и read-back
    `EACCES` → `Saved (elevated; verified by child)`;
  - `0444`/immutable/EROFS/каталог/новый файл — отказ без sudo;
  - symlink (сам symlink не меняется), hardlink `nlink>1` in-place,
    owner/group/mode/xattr/ACL сохранены, temp-файлов/каталога сокета не
    осталось;
  - изоляция: нет файлов root в `$HOME`, терминал восстановлен после
    ошибок/сигналов.

## 11. Риски/открытые вопросы для аудита

- Точный порядок revalidation перед `renameat` и остаточная TOCTOU-гонка.
- Как обрабатывать `stat(target) -> EACCES` после preflight (fallback
  notes vs строгий fail-closed).
- Job-control/signal-детали parent при запуске sudo (SIGINT/SIGTSTP/
  SIGTTOU, `tcsetpgrp`, восстановление на всех путях).
- Формат точных сообщений статуса и совместимость с `TTY_CONFIRM_*`.
- Границы Linux-only кода и сборка TTY на macOS.
