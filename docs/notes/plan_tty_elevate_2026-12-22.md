# План: elevated-save в TTY (`br4`, Linux-first) через sudo + Unix socket

Статус: ред. 3 — реализовано и прошло ручную приёмку 2026-12-23
(отклонения и результаты — раздел 13).
Основание: grilling Q1–Q16 (`docs/notes/audit/audit22.12.26/2/`), аудит
`docs/notes/audit_plan_tty_elevate_2026-12-22.md`, second opinion
`docs/notes/audit/audit22.12.26/3/`, решения раунда 2026-12-22 (ниже —
итоговый контракт). Windows-реализация elevated save (`win_elevate.[ch]`) —
ориентир по security-контуру, но без переноса Win32-кода в POSIX.

## 1. Цель и границы

Дать TUI-редактору `br4` на Linux возможность сохранить открытый
защищённый файл (например root-owned `0644`/`0600` в `/etc`), когда
обычный `tty_file_write_atomic` вернул `EACCES`/`EPERM`, через явное
подтверждение в TUI, `sudo` и обязательное подтверждение в elevated-child,
с атомарной записью `temp + renameat`, сохранением метаданных и
fail-closed проверкой результата.

Не входит в этап:
- macOS GUI (не трогаем) и macOS TTY (отдельный этап позже; код
  Linux-first с `#ifdef __linux__`/заготовками под POSIX);
- создание нового файла в защищённом каталоге (Q7 — только существующий
  файл; при `ENOENT` elevated-save не предлагается);
- запись в файлы с несколькими жёсткими ссылками (`st_nlink > 1`) —
  отказ без sudo; in-place ветки нет (решение раунда);
- файлы со special bits (`07000`: setuid/setgid/sticky) и
  `security.capability`/`security.ima`/`security.evm` — отказ без sudo;
- `doas`/`pkexec`/`sudo` из `$PATH`, NixOS `/run/wrappers/bin/sudo`
  (backlog);
- принудительный `sudo -k` (Q3 — штатный кэш sudo);
- таймер/Cancel-кнопка в child-подтверждении (Q5 — интерактивный
  терминал, отмена по Ctrl+C/EOF/сигналу/закрытию сокета parent'а);
- изменение core и Win32-кода (Q12);
- seen-флаги/кэширование разрешения в редакторе (Q2 — всегда явный вопрос);
- content-hash в `disk_changed` (`s->disk` остаётся stat-only; hash-at-load —
  отдельная задача на потом);
- приёмка на sudo-rs — пункт отдельного чек-листа на другой машине,
  не блокирует этап.

## 2. Пользовательский сценарий и состояния

1. `Ctrl+S` / Save As проходит существующий путь `tty_session`:
   `tty_file_write_atomic` возвращает ошибку доступа (`EACCES`/`EPERM`);
   для disk-changed сначала работает существующий `TTY_CONFIRM_OVERWRITE`.
2. `tty_session_save` возвращает явный результат `OK` / `FAILED` /
   `NEED_ELEVATE`; обновляются все call sites (`tty_session_save_flow`,
   `TTY_CONFIRM_OVERWRITE` в `tty_keys.c`, Save As в `tty_prompt.c`).
3. Guard/preflight (раздел 3) решает, можно ли предлагать повышение, и
   выполняется **до** перехода в `TTY_MODE_CONFIRM`. Если можно — TUI-режим
   подтверждения `TTY_CONFIRM_ELEVATE` с целью
   `Save with administrator rights? [y/N]` (default **No**; только явный
   `y/Y` = Yes; `n/N/Enter/Esc` = No; без seen-флага, спрашивать каждый раз).
   При `NEED_ELEVATE` исходные `confirm_goal` и `save_resume` сохраняются.
4. На `No` (или `Enter`/`Esc`): сообщение `Save cancelled`, документ dirty,
   recovery не трогаем, `save_resume = false`, выход из confirm-mode; никаких
   автоматических Save As/диалогов.
5. На `y`: перед suspend актуализировать recovery snapshot
   (`tty_recovery_flush`), снять TUI (`tty_app_suspend`: выход из
   alt-screen, восстановление termios/cursor, сброс decoder/paste).
   Терминал становится обычным; parent запускает `sudo` (раздел 5) и
   обслуживает UDS-сокет, пока child работает.
6. `sudo` может спросить пароль/показать ошибку в терминале; child печатает
   в `/dev/tty` подтверждение `Continue? [y/N]` (канонический путь и
   `Requested path` при отличии, размер, `replacing existing file`,
   санитизация, default No; без таймера; отмена по
   `Ctrl+C`/EOF/сигналам/закрытию сокета parent'а).
7. После `waitpid` parent восстанавливает обработчики/терминал/TUI
   (`tty_app_resume`), делает `tcflush(STDIN_FILENO, TCIFLUSH)`,
   перечитывает `TIOCGWINSZ`, перерисовывается, проверяет результат
   (раздел 8), обновляет состояние или оставляет dirty и показывает
   короткое сообщение (раздел 8, тексты — раздел 10).
8. После успешного Save As/сохранения — обычный `save_resume`-контур
   (`tty_keys_confirm_resume`), как у обычного Save; при ошибке/отмене
   `save_resume` сбрасывается.

## 3. Preflight-guard'ы и baseline

Выполняются в parent до TUI-вопроса (без sudo):

- Уже `geteuid() == 0` — sudo не предлагать, обычная ошибка/Save As.
- Целевой путь резолвится в canonical path до промпта (symlink следует за
  целью); пользователю показывается реальная цель (и `Requested path`,
  если отличается). Работаем только с canonical path.
- Доверенная цепочка каталогов: все каталоги от `/` до родителя canonical
  path — `st_uid == 0` и `(st_mode & 0022) == 0`; обход через
  `openat(O_DIRECTORY|O_NOFOLLOW)`, работа через `dir_fd`. Любой непройденный
  каталог — отказ без sudo.
- `stat(canonical target)`:
  - ошибка `EACCES`/`ENOENT` → не предлагать sudo;
  - `!S_ISREG(st_mode)` (каталог/FIFO/device/socket) → отказ;
  - `st_nlink > 1` → отказ (`Cannot save elevated: file has multiple hard links`);
  - `(st_mode & 07000) != 0` или наличие `security.capability`/`security.ima`/
    `security.evm` → отказ без sudo;
  - `(st_mode & 0222) == 0` (0444/0440/0400) → отказ;
  - `statvfs` → `ST_RDONLY` → отказ;
  - immutable: parent пробует открыть target `O_RDONLY|O_CLOEXEC` (через
    `dir_fd` с `O_NOFOLLOW`) и `ioctl(FS_IOC_GETFLAGS)`; найден
    `FS_IMMUTABLE_FL` → отказ; если открыть не удалось по `EACCES`
    (root-only `0600`), проверку выполняет child до записи;
  - root-only `0600`/`0640` с write-битом разрешается (Q15) без preflight
    `R_OK`.
- Baseline для child: **свежий `stat(canonical target)`** непосредственно
  перед запуском sudo (после TUI-ответа `y` и после любого
  `TTY_CONFIRM_OVERWRITE`; для Save As — сразу перед spawn). Поля:
  `st_dev`, `st_ino`, `st_size`, `st_mtim` (sec+nsec), `st_ctim` (sec+nsec),
  `st_mode`, `st_uid`, `st_gid`, `st_nlink`. `s->disk` как baseline не
  использовать (после подтверждённого overwrite он описывает старую версию).
- Детект `disk_changed` в parent до промпта — по-прежнему `s->disk` vs
  свежий `stat` (stat-only). Content-hash — отдельная задача.
- Перед показом TUI-вопроса проверяются наличие/исполняемость фиксированного
  sudo, `/proc/self/exe` (не `" (deleted)"`) и валидность пути.

## 4. TTY-вопрос и state machine

- Новый `TtyConfirmGoal` `TTY_CONFIRM_ELEVATE` (в `tty_prompt.h`), отрисовка
  строки `Save with administrator rights? [y/N]` в `tty_render.c`.
- `tty_keys.c`: для `TTY_CONFIRM_ELEVATE` **не** использовать общее правило
  `Enter -> 'y'`; только `y/Y` = Yes, `n/N/Enter/Esc` = No. На Yes —
  elevated-save-flow; на No — `Save cancelled`, dirty/recovery нетронуты,
  `save_resume = false`, выход из confirm-mode.
- `tty_session_save` возвращает `OK`/`FAILED`/`NEED_ELEVATE`. При
  `NEED_ELEVATE` вызывающий код переходит в `TTY_MODE_CONFIRM` с целью
  `TTY_CONFIRM_ELEVATE`, сохраняя исходные `confirm_goal` и `save_resume`.
  Все call sites обновить; для `TTY_CONFIRM_OVERWRITE` после `y` — свежий
  baseline (раздел 3).
- Guard и preflight — до перехода в `TTY_MODE_CONFIRM`.
- После elevated success — обновление состояния как в `tty_session_save`,
  затем `tty_keys_confirm_resume`, если `save_resume`. При ошибке/отмене/
  `CHANGED`/`UNKNOWN` — dirty, recovery нетронуты, `save_resume = false`.

## 5. Терминал, sudo и elevated-child

### 5.1 Suspend/resume и job control

- Parent: `tty_app_suspend(a)` (выход из alt-screen, `term_raw_leave`,
  сброс decode/paste) + сброс курсора; перед suspend — `tty_recovery_flush`.
- Same-pgrp модель (как `system()`-shell-out): `sudo` запускается в
  **той же** foreground process group `br4`, **без** `setpgid` и
  `tcsetpgrp`. На время elevated-flow parent игнорирует `SIGINT`/`SIGQUIT`,
  а `SIGTSTP`/`SIGCONT` переводит в default (чтобы resume не входил в raw
  mode во время чужого промпта). Child перед `exec` сбрасывает `SIGINT`/
  `SIGQUIT` в default.
- `Ctrl+C` на пароле/child-промпте убивает только sudo/child (parent
  игнорирует), `Ctrl+Z` останавливает весь job и обрабатывается shell;
  после `waitpid` parent восстанавливает обработчики, терминал, перечитывает
  `TIOCGWINSZ` и перерисовывается (не полагаться на пришедший `SIGWINCH`).
- Учитывать `use_pty` по умолчанию в sudo ≥1.9.14 и sudo-rs: child может
  получить отдельный pty/сессию; протокол идёт только через UDS, не через
  tty; модель терминала на это не опирается.
- Восстановление терминала/обработчиков/foreground — на всех путях
  (fork/exec fail, ошибка, сигнал, kill).
- Если stdin не tty / нет controlling tty — повышение не предлагать,
  понятная ошибка.

### 5.2 Запуск sudo

- Только фиксированные пути: `/usr/bin/sudo`, `/bin/sudo` (без `$PATH`);
  `stat` проверяет `st_uid == 0`, `S_ISUID`, отсутствие group/other write
  (`(st_mode & 0022) == 0`); symlink (например `/bin/sudo -> /usr/bin/sudo`)
  допустим, `stat` следует по нему; иначе отказ без запуска.
- Абсолютный путь к `br4`: `/proc/self/exe`; если строка заканчивается на
  `" (deleted)"` или stat невалиден — отказ
  `Cannot elevate: editor binary was updated on disk, please restart br4`.
- argv строго: `sudo -- <abs_br4> --elevated-save <socket>`. `nonce` и
  payload в argv **не** передаются (только по UDS). `sudo -k` не используется.
- Очищенный `envp`: только `TERM`, `LANG`/`LC_ALL` (если валидны) и
  `PATH=/usr/sbin:/usr/bin:/sbin:/bin`; без `HOME`, `LD_PRELOAD`,
  `SUDO_ASKPASS`, пользовательских переменных.
- `--elevated-save <socket>` обрабатывается в `tty_main` до `tty_app_init`,
  prefs, истории и recovery; строго `argc == 3`; при смешивании с другими
  аргументами — fatal exit; child не создаёт файлов в `$HOME`.

### 5.3 Child: подтверждение и сигналы

- Child проверяет `geteuid() == 0` (иначе `not_root`), читает и валидирует
  request (magic/version/длины/SHA/target path: абсолютный, UTF-8, без NUL
  внутри, длина ≤ PATH_MAX) **целиком до промпта и до касания target**.
- Открывает `/dev/tty` (`O_RDWR|O_NOCTTY|O_CLOEXEC`); при ошибке — fail без
  записи.
- Перед промптом — `tcflush(TCIFLUSH)`. Печатает канонический путь (при
  отличии `Requested path`), размер, `replacing existing file`; экранирует
  управляющие ASCII `0x00–0x1F`, DEL `0x7F`, C1 `0x80–0x9F`, bidi
  `U+202A–U+202E`, `U+2066–U+2069`, `U+200E/U+200F/061C`.
- `Continue? [y/N]`: только явное `y/Y` = Yes; всё остальное (пустой
  `Enter`, `n/N`, любой другой символ) = No, без повторного цикла.
  `Ctrl+C`/EOF/сигнал/`POLLHUP|POLLERR` сокета parent'а — отмена без записи.
  Без таймера. `poll` одновременно `/dev/tty` и сокет.
- До начала commit любой из `INT/QUIT/TERM/HUP/TSTP` (или EOF/HUP сокета) —
  отмена без записи, temp удаляется. После входа в commit эти сигналы
  блокируются; операция доводится до конца, response отправляется;
  `SIGHUP` после commit'а не отменяет результат. `SIGKILL`/пропадание
  питания не покрываются (target не тронут до rename, temp может остаться).

## 6. UDS IPC и протокол

### 6.1 Каталог сокета

- Если `$XDG_RUNTIME_DIR` задан, существует, владелец — `euid`, mode
  `0700`, и путь помещается в `sun_path` (≤ 107 байт) — создаём подкаталог
  `mkdtemp` внутри него; иначе `mkdtemp("/tmp/bred4-elevate.XXXXXX")`
  (`0700`). Сокет `sock` внутри, `chmod 0600`.
- Сокет создаётся/привязывается до spawn sudo; при ошибке bind/accept —
  падение до запуска sudo.
- Очистка (`unlink` сокета + `rmdir` каталога) на всех путях; при
  `parent`, убитом `SIGKILL`, — cleanup в child при `POLLHUP`/выходе;
  остаток в `/tmp` приватный (`0700`).
- Все FS-вызовы — через `tty_file_io`-обёртки.

### 6.2 Аутентификация peer'а

- После `accept`: `SO_PEERCRED` (`uid == 0`), nonce 128-bit (CSPRNG) только
  по сокету + эхо от child, при наличии `pidfd`/`SO_PEERPIDFD` для привязки
  к PID и контроля выхода. Проверки `stat("/proc/<pid>/exe")` **нет**:
  non-root parent не проходит ptrace-проверку root-процесса (`EACCES`).
- В parent до spawn — только проверка своего `/proc/self/exe` на
  `" (deleted)"` и сравнение dev/ino при необходимости.
- Честно зафиксировать: это защита от путаницы/случайного подключения,
  не security boundary против root-процессов.

### 6.3 Event-loop parent'а

- Неблокирующий poll-цикл: слушающий/клиентский сокет + `pidfd` (или
  self-pipe по `SIGCHLD`), неблокирующий `accept`, обработка partial
  read/write, `EINTR`, сигналов, `POLLHUP`, `MSG_NOSIGNAL`/игнор `SIGPIPE`.
- sudo завершился, а child **ни разу не подключился** → отказ
  sudo/аутентификации с диагностикой (не `Save cancelled`).
- child подключился, но вышел/закрыл сокет без финального record → статус
  `UNKNOWN` (раздел 8).
- После получения результата/выхода — `kill`/`wait` оставшегося child при
  ошибке, закрытие сокета, очистка каталога сокета на всех путях.
- Parent не держит raw mode/alt-screen, пока работает sudo/child.

### 6.4 Формат и лимиты

- Framed binary, явный little-endian codec, `_Static_assert` на размеры,
  magic + version, unknown flags/version → fail-closed; все длины/размеры
  проверяются до выделения памяти, overflow-safe.
- Лимит payload — **600 MiB** (паритет с `WIN_ELEVATE_MAX_PAYLOAD`), только
  память, без спилла на диск; child принимает и проверяет длину/SHA до
  промпта и до касания target.
- request: magic/version/flags, nonce[16], target_len, target path (UTF-8,
  абсолютный, без NUL), baseline (dev/ino/size/mtime_sec/mtime_nsec/
  ctime_sec/ctime_nsec/mode/uid/gid/nlink), payload_len,
  payload_sha256[32], далее target bytes и payload.
- response: magic/version/status, errno, nonce[16], payload_size,
  payload_sha256[32], final_size, final_sha256[32], final stat
  (dev/ino/size/mtime_sec/mtime_nsec/ctime_sec/ctime_nsec/mode/uid/gid/nlink).
- Exit codes child: `0` успех, `10` changed, `11` write_failed, `12`
  cancelled, `13` bad_request, `14` not_root, `15` verify_failed (не `1`,
  который использует sudo). Отсутствие/невалидность финального record при
  состоявшемся подключении → `UNKNOWN`, не «не записано».
- SHA-256 — локальная реализация без внешних криптозависимостей.
- После передачи/обработки payload буферы и SHA-контексты затираются
  (`explicit_bzero`) перед `free`.

## 7. Child: запись, метаданные, revalidation

- Canonical path и `base_fd`: child проходит canonical path через тот же
  `dir_fd`-walk (все предки root-owned, не group/world-writable,
  `O_DIRECTORY|O_NOFOLLOW`), открывает target через `dir_fd` с
  `O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC`, требует `S_ISREG`, сверяет
  `fstat(base_fd)` с baseline (dev/ino/size/mtime/ctime/mode/uid/gid/nlink);
  mismatch → `CHANGED` без записи.
- Child повторно проверяет: `(mode & 0222) != 0`, `st_nlink == 1`,
  `(mode & 07000) == 0`, отсутствие `security.capability`/`ima`/`evm`,
  `statvfs` (`ST_RDONLY`), `FS_IMMUTABLE_FL` на `base_fd` — всё до записи.
- После подтверждения пользователя — **повторная** сверка
  `fstatat(dir_fd, leaf, AT_SYMLINK_NOFOLLOW)` и `fstat(base_fd)` перед
  созданием temp, и ещё раз непосредственно перед `renameat`. При
  расхождении — `CHANGED` без записи.
- Ветки in-place для `st_nlink > 1` **нет** (файлы с `nlink > 1`
  отклоняются preflight'ом/child'ом).
- Temp: `openat(dir_fd, tmp, O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,
  0600)` с случайным именем (`getrandom`), запись всех байт с обработкой
  short write.
- Порядок метаданных (после данных):
  1. `fsync(temp_fd)` после записи контента;
  2. `fchown(temp_fd, base_uid, base_gid)`;
  3. `fchmod(temp_fd, base_mode & 0777)`;
  4. копирование xattr из `base_fd` (`flistxattr`/`fgetxattr`/`fsetxattr`):
     набор **точный** — все атрибуты из base, лишние на temp (например,
     унаследованный default ACL) удаляются (`fremovexattr`);
     `ENOTSUP`/`EOPNOTSUPP` допустим **только** если атрибута нет на
     source; если атрибут есть на source, а установить не удалось —
     fail-closed; `EPERM/ENOSPC/EIO/EDQUOT` — всегда fail-closed;
  5. повторное чтение/верификация xattr temp против base;
  6. `fsync(temp_fd)`;
  7. повторная сверка `fstatat(dir_fd, leaf)` и `fstat(base_fd)` с baseline;
  8. `renameat(dir_fd, tmp, dir_fd, leaf)`;
  9. `fsync(dir_fd)`.
- При любой ошибке до `renameat` — `unlinkat(dir_fd, tmp)`; при ошибке
  после `renameat` (например, `fsync(dir_fd)` или чтение SHA/stat) target
  не удаляется.
- После записи child считает SHA-256 итогового содержимого (через fd),
  `fstat` final, отправляет response (status/errno/.../final SHA/final stat)
  и выходит с кодом. Ошибка `fsync(dir_fd)` → `COMMITTED_NOT_DURABLE`.

## 8. Parent: результат, верификация, commit

Статусы:
- `NOT_WRITTEN` — отказ/`CHANGED`/cancel/ошибка до rename: target не тронут,
  dirty, recovery не трогаем.
- `COMMITTED` — записано и синхронизировано; parent read-back совпал.
- `COMMITTED_UNVERIFIED` — child подтвердил запись (nonce + SHA), но
  parent не смог перечитать: `open(target)` → `EACCES`, а `stat(target)`
  совпал с `final_stat`; либо `stat(target)` тоже `EACCES` (тогда нет
  независимой проверки parent'ом). Считается успехом с предупреждением.
- `COMMITTED_NOT_DURABLE` — `renameat` прошёл, `fsync(dir_fd)` упал:
  target уже изменён, но буфер остаётся dirty, предупреждение.
- `UNKNOWN` — child подключился, но умер/закрыл сокет без финального
  record (commit мог начаться): dirty, без автоповтора, сообщение о
  неизвестном состоянии.
- read-back mismatch — конфликт (возможна чужая легитимная запись): dirty,
  не перезаписываем.

Проверка:
- `exit_code == 0`, response magic/version/status OK, nonce совпадает,
  `payload_size`/SHA совпадают с отправленным payload, `final_size`/
  `final_sha` согласованы с final stat.
- Независимый read-back parent'а: открыть target на чтение (через тот же
  `dir_fd`/canonical path, `O_NOFOLLOW`), сверить размер и содержимое с
  payload; `stat(target)` сверить с `final_stat` (dev/ino/size/mtime/ctime/
  mode/uid/gid/nlink). Ошибка открытия `EACCES` или `stat EACCES` — по
  правилам `COMMITTED_UNVERIFIED` выше.
- При `COMMITTED`/`COMMITTED_UNVERIFIED`: обновить состояние как в
  `tty_session_save` — `s->path`/canonical/abs, `tty_session_note_path`,
  `s->disk` из `final_stat` (`exists=true`, `size`, `mtime_ns`), без
  `tty_file_stat_ex` для 0600, `saved_once=true`,
  `brd_doc_mark_saved`, `tty_recovery_drop`, `brd_mru_touch`, encoding в
  MRU, `flo_squeeze`; затем `save_resume`/`tty_keys_confirm_resume`.
- При `CHANGED`/`cancelled`/ошибке/`UNKNOWN`/`COMMITTED_NOT_DURABLE`:
  dirty/recovery не менять, короткое сообщение, `save_resume = false`;
  на `CHANGED` следующий Ctrl+S идёт через существующий
  `tty_session_disk_changed` → `TTY_CONFIRM_OVERWRITE`.
- Тексты сообщений — раздел 10.

## 9. Файлы, fs policy, CMake

- `src/platform/tty/tty_elevate.[ch]` — UDS, peer-check, протокол/SHA-256,
  spawn sudo/child, parent poll/wait, child confirmation/flow, статусы;
  без прямых POSIX FS-вызовов (кроме socket/poll/fork/exec/wait/tty?).
- `src/platform/tty/tty_file_io.[ch]` — расширение единственного
  FS-владельца (политика `check_fs_policy_tty.cmake`):
  - canonical path / dirfd-walk с проверкой цепочки;
  - identity/stat/statvfs/immutable/readable/xattr-list для preflight;
  - private runtime dir/socket path (`mkdtemp`/`chmod`/`unlink`/`rmdir`);
  - `/dev/tty` open helper;
  - `/proc/self/exe`, sudo stat;
  - verified elevated write (`openat`/temp/xattrs/fchown/fchmod/renameat/
    fsync/cleanup), read-back compare, final stat; Linux-специфика под
    `#ifdef __linux__`, macOS-компиляция сохраняется (stub/guard).
- `check_fs_policy_tty.cmake`: новые wrapper'ы и allowlist вызовов
  (`tty_elevate.c`, `tty_session.c` при необходимости); `tty_elevate.c`
  не получает прямых FS-токенов.
- `tty_main.c`: ранний разбор `--elevated-save` до `tty_app_init`/prefs/
  истории/recovery, строгий `argc == 3`, fatal при смешении.
- `tty_prompt.h`/`tty_keys.c`/`tty_render.c`: `TTY_CONFIRM_ELEVATE`,
  `[y/N]` с Enter/Esc=No, вызов elevated-flow.
- `tty_session.c`: результат save с `NEED_ELEVATE`, обновление состояния
  после elevated success, интеграция с существующими confirm/overwrite/
  Save As/`save_resume`.
- CMake: `tty_elevate.c` в TTY sources (или app objs — решить при
  реализации с учётом `test_tty_*`), новый `test_tty_elevate` с seam;
  WSL/Linux сборка; Windows `gate.bat` не ломается (tty файлы не в
  Win32-сборке, но `check_fs_policy_tty` и mac-компиляция проверяются).

## 10. Тексты сообщений

UI English-only, через `session_message`/`session_set_error`; dirty/recovery
не затираются:
- вопрос: `Save with administrator rights? [y/N]`;
- No / отмена в child: `Save cancelled`;
- sudo не запустился / нет прав / неверный пароль / `Ctrl+C` на пароле
  (child не подключился): `Cannot save file: sudo ...` с диагностикой sudo;
- `CHANGED`: `The file changed on disk and was not saved. Press Ctrl+S
  again to resolve.`;
- успех с fallback-проверкой: `Saved (elevated; verified by child)`;
  если parent не смог даже `stat` — добавить, что независимая проверка не
  выполнена;
- `COMMITTED_NOT_DURABLE`: `Saved (elevated) but directory sync failed;
  file may not be durable`;
- `UNKNOWN`: `Cannot save file: elevated save result unknown; file may have
  changed on disk`;
- отказы preflight (hardlink, спецбиты/caps, read-only, immutable, не
  regular, symlink/недоверенный каталог, нет sudo): короткая причина в
  `Cannot save ...`/`Cannot elevate ...`;
- редкие ошибки (xattr/`EPERM`/`ENOSPC` и т.п.) — по образцу существующих
  `session_set_error`.

## 11. Тестирование и приёмка

- CTest/unit на Linux без sudo: `test_tty_elevate` с fake spawn/peer seam —
  codec/SHA-256, лимиты/overflow, guard'ы (EACCES/0444/EROFS/immutable/
  каталог/ENOENT/stat EACCES/уже root/hardlink/special bits/caps/symlink/
  недоверенный каталог), baseline/`CHANGED`/revalidation, xattr-точность
  (на temp под текущим uid), статусы/сообщения, cleanup temp/сокета,
  signal/commit-модель через seam.
- `test_tty_file_io`/`test_tty_app`/`test_tty_prompt` (если затронуты)
  зелёные; `check_fs_policy_tty`, `test_hermetic`, `policy_selftest`
  зелёные; WSL Linux-сборка (`cmake`/ctest) без регрессий; Windows
  `gate.bat` Debug + perf без изменений.
- Ручная WSL-приёмка с настоящим `sudo` (sudo.ws, `use_pty` on/off;
  пароль вводит пользователь):
  - обычный Save защищённого root-owned `0644`/`0600` в `/etc`-подобном
    каталоге: TUI `[y/N]`, пароль sudo, child `Continue? [y/N]`, `y` —
    запись/проверка/сообщение; `Enter`/`Esc` — отмена;
  - неверный пароль/`Ctrl+C`/`Ctrl+Z` на пароле sudo, `Ctrl+C`/`Ctrl+Z` на
    child-промпте, нет sudo/не в sudoers, не-tty;
  - `Ctrl+C` на пароле не убивает parent; `Ctrl+Z` останавливает job и
    корректно возобновляется;
  - child Cancel/Enter/EOF, kill parent во время child-подтверждения
    (child завершается без записи);
  - внешнее изменение target после загрузки, во время пароля и во время
    подтверждения → `CHANGED`/конфликт без перезаписи;
  - kill child на каждом шаге commit; полный диск/`fsync` failure через
    seam или отдельный тест;
  - Save As существующего `0600 root:root` (без preflight R_OK) и read-back
    `EACCES` → `Saved (elevated; verified by child)`;
  - `0444`/immutable/EROFS/каталог/новый файл/hardlink/setuid/caps — отказ
    без sudo;
  - symlink (работа по canonical, `Requested path`), FIFO, default ACL,
    SELinux enforcing (если доступен), owner/group/mode/xattr/ACL сохранены,
    temp-файлов/каталога сокета не осталось;
  - изоляция: нет файлов root в `$HOME`, терминал восстановлен после
    ошибок/сигналов.
- sudo-rs — пункт чек-листа на отдельной машине/дистрибутиве, не блокирует
  этот этап.

## 12. Остаточные риски

- Остаточная TOCTOU-гонка между последней сверкой и `renameat` (Linux не
  даёт compare-and-swap rename): ограничена доверенной цепочкой каталогов —
  гонка только с root-процессами; документируется и покрывается тестом.
- `SIGKILL`/пропадание питания во время commit: target не тронут до
  `renameat`, temp-файл может остаться; после rename — результат
  неопределён.
- Приватный каталог сокета в `/tmp` при `SIGKILL` parent'а может остаться
  до уборки; права `0700` не дают доступа другим пользователям.
- `security.selinux`/ACL/прочие xattr на специфических ФС: fail-closed при
  невозможности точного переноса.
- Hash-at-load для `disk_changed` — отдельная задача; текущий детект
  stat-only.

## 13. Статус реализации (2026-12-23)

**Сделано.** `src/platform/tty/tty_sha256.[ch]` (локальный SHA-256 +
`tty_secure_zero`), `src/platform/tty/tty_elevate.[ch]` (протокол,
UDS, peer-cred, parent poll/wait, child prompt/flow, тестовый backend-seam),
расширение `tty_file_io.[ch]` (canonical/trusted-walk, guard, open/revalidate,
verified temp+rename с exact xattr, fsync(dir) статус, readback, socket dir,
`/dev/tty`, `/proc/self/exe`, sudo stat). Интеграция: `TTY_CONFIRM_ELEVATE`
в `tty_prompt.h`/`tty_keys.c`/`tty_render.c`, `TtySaveResult`
(`OK/FAILED/NEED_ELEVATE`) в `tty_session.{c,h}`, Save As rollback в
`tty_prompt.c`, `--elevated-save` в `tty_main.c`, CMake и fs-policy allowlist.
Протокол расширен полем `requested_len` (+ байты requested path) — иначе
ребование показывать `Requested path` в child-промпте невыполнимо; guard
открытия вынесен в `tty_file_elev_guard_target`, чтобы child сравнивал
baseline до guard-проверок (изменённый mode даёт `CHANGED`, а не
`write_failed`).

**Проверено.** WSL Ubuntu 24.04: `test_tty_elevate` (12 кейсов: SHA-векторы,
codec/лимиты/tamper, write temp+rename/xattr/verify/revalidate, readback
`EACCES`, trusted chain/symlink), новые сценарии `test_tty_app` (вопрос/`No`/
`Esc`, preflight-отказ, commit + quit-resume, `CHANGED`, `UNVERIFIED`,
Save As rollback), полный `ctest -LE perf` — 66/66 (включая `fs_policy_tty`,
`test_hermetic`, `policy_selftest`). Реальный pty-smoke с `sudo 1.9.15p5`
(`use_pty` default on, NOPASSWD): happy path (edit → TUI `[y/N]` → child
`Continue? [y/N]` → `y` → запись, mode/owner сохранены, socket/temp убраны,
exit 0) и child-cancel (`n` → `Save cancelled`, target не тронут, dirty,
quit через confirm, exit 0) — зелёные. Временные sudo-правила и файлы
в WSL после прогона удалены.

**Ручная приёмка (23.12, WSL, `sudo 1.9.15p5`, реальный пароль).**
Пройдены сценарии: happy path `0644` (запись, mode/owner сохранены,
temp/сокета нет); отказы TUI (`Enter`/`Esc`/`n`) и child (`Enter`/`n`/
`Ctrl+C`) → `Save cancelled`, dirty; три неверных пароля, `Ctrl+C` и
`Ctrl+Z`+`fg` на приглашении sudo — parent жив, TUI восстановлен;
Save Over после внешнего изменения (baseline после подтверждения свежий,
`CHANGED` нет); изменение во время приглашения пароля → `CHANGED` без
записи; Save As в `0600 root:root` → `Saved (elevated; verified by
child)`; preflight-отказы `0444`/setuid/immutable/hardlink/`/tmp` — без
вопроса и без sudo; Save As по симлинку показал `Requested path`;
`use_pty` off — поведение без изменений; kill parent на child-промпте —
child отменил запись и убрал сокет-каталог; kill child — `UNKNOWN`,
dirty; файлов root в `$HOME` нет.

**Найдено и исправлено.** Notice после elevated-флоу гас в первом кадре:
`msg_hold_us` считался от `a->now_us`, замороженного на время sudo
(`tty_app_iterate` обновляет часы до диспетчера ввода). Фикс — обновлять
`now_us` в `tty_app_resume` (коммит `8948055b`), регрессионный тест
`TtyApp.ElevateNoticeSurvivesLongSudo` (fake-sudo сдвигает виртуальные
часы на 60 с; без фикса падает).

**Уточнения.** `Requested path` достижим только через Save As по
симлинку: открытие канонизирует `s->path` (`session_abs_path`) до
elevated-флоу. SIGKILL parent'а оставляет недописанную child-строку, prompt
шелла рисуется по неверной колонке — лечится `reset`, данных не касается.
FIFO (открытие на запись блокируется) и EROFS (обычная запись падает
раньше с `EROFS`, preflight недостижим) сняты с ручного прогона — guard
покрыт юнит-тестами; sudo-rs в WSL нет (отдельная машина). Backlog:
красный текст/фон для error-сообщений статус-строки (запрос 23.12).
