# План: закрытие остаточных дыр deny-list (2026-12-13)

Вход: handoff `handoff/handoff-2026-12-13-013826.md` (пункт 3 «остаточные дыры
deny-list»), план/аудит этапа 5 (`plan_stage5_policy_2026-12-13.md`,
`audit_plan_stage5_policy_2026-12-13.md`), решения автора 2026-12-13:

1. fd-операции над метаданными в tty (`fchmod`/`fchown`/`ftruncate`/`futimens`)
   считаются fs-доступом — включать в политику;
2. mac: закрывать неквалифицированный POSIX `open` регэкспом по флагам `O_*`
   плюс токены `Darwin.open(`/`Darwin.remove(`;
3. запретить FS-вызовы в `src/core` repo-wide.

Скан текущего дерева (2026-12-13, точные границы идентификаторов): реальных
нарушителей нет — 0 raw FS-вызовов вне владельцев во всех трёх слоях, 0 FS-вызовов
в `src/core`. Дыры проспективные; исключения — `fchmod` в `tty_file_io.c` и
неквалифицированный `open` в `io/FileWriter.swift`, оба внутри владельцев.
Отдельная находка: политика не видит вызовы **обёрток** (`win_file_stat`,
`MacFileStat.capture`, `tty_file_stat_ex`, …), поэтому `win_file_stat(mru_path)` из
нового модуля пройдёт молча. Это закрывается allowlist'ом вызывающих.

## D0. Семантика сопоставления: границы идентификаторов

**Сейчас** во всех трёх скриптах `string(FIND "${text}" "${api}")` — литеральная
подстрока. Для новых токенов это непригодно: `_open(` совпадает с
`win_find_open(`, `_stat(` — с `win_file_stat(`, `link(` — с `unlink(`, `stat(` —
с `lstat(`/`fstat(`. Проверено: в текущем дереве такие совпадения есть в
`win_find.c`, `win_dlg_system.cpp`, `win_main.c`, `win_mru.c`,
`render/win_edit_renderer_d2d.c`.

**Правка.** Хелпер в каждом скрипте:

```cmake
function(policy_has_call text token out)
  string(REPLACE "(" "" name "${token}")
  string(REGEX MATCH "(^|[^A-Za-z0-9_])${name}[ \t]*\\(" m "${text}")
  set(${out} "${m}" PARENT_SCOPE)
endfunction()
```

- Хелпер принимает только токены, оканчивающиеся ровно одной `(`. Формы вида
  `open(at)?` идут отдельным регэкспом, не через хелпер.
- Все паттерны — только quoted-аргументы CMake: `\\(` для литеральной скобки,
  `[ \t]`/`[^)]` с одиночным backslash'ем. Bracket-аргумент (`[[...]]`) не
  использовать: в нём `\t`/`\n` литеральны и классы ломаются.
- Win32: все `fs_api_calls` — call-токены, перевести на хелпер (список целиком).
- tty: все `fs_tokens` — call-токены, перевести на хелпер.
- mac: разделить списки. Call-токены (`FileHandle(`, `stat(`, `Darwin.open(`,
  `realpath(`, `mkstemp(`, `fchmod(`, `rename(`, `unlink(`, `Darwin.unlink(`,
  `fsync(`, xattr) — на хелпер; plain-токены (`Data(contentsOf:`,
  `String(contentsOf`, `FileManager.`, `.write(to:`, `NSOpenPanel`,
  `NSSavePanel`) остаются `string(FIND)`.
- `[ \t]*` допускает пробелы/табы перед `(`; перенос строки между именем и `(` не
  поддерживается (осознанно).
- Комментарии и строки по-прежнему считаются совпадением (как и раньше;
  фиксируется в шапке скриптов).

Проверено CMake 3.28/4.x: `(^|[^A-Za-z0-9_])_open[ \t]*\\(` ловит `_open(` и
`_open (`, не ловит `win_find_open(`, `_wopen(`, `_opent(`; `open[ \t]*\([^)]*O_[A-Z]`
ловит `open(path, O_RDONLY)` и `open (path, O_RDONLY)`, не ловит
`func open(path:`.

## D1. Win32: токены

Добавить к `fs_api_calls` (все — call-токены):

- ANSI-варианты: `CreateFileA(`, `DeleteFileA(`, `CopyFileA(`, `CopyFileExA(`,
  `MoveFileA(`, `MoveFileExA(`, `MoveFileWithProgressA(`, `ReplaceFileA(`,
  `FindFirstFileA(`, `FindFirstFileExA(`, `FindNextFileA(`,
  `GetFileAttributesA(`, `GetFileAttributesExA(`, `SetFileAttributesA(`,
  `CreateDirectoryA(`, `RemoveDirectoryA(`, `GetFullPathNameA(`,
  `GetShortPathNameA(`, `GetFinalPathNameByHandleA(`, `GetDriveTypeA(`,
  `GetCurrentDirectoryA(`, `SetCurrentDirectoryA(`, `GetTempPathA(`,
  `GetTempPath2A(`, `GetTempFileNameA(`, `SHGetFolderPathA(`, `CreateProcessA(`,
  `GetOpenFileNameA(`, `GetSaveFileNameA(`, `GetModuleFileNameA(`.
- narrow CRT/stdio: `fopen(`, `freopen(`, `_fsopen(`, `fopen_s(`, `freopen_s(`,
  `_wfopen_s(`, `_wfreopen_s(`, `_open(`, `_sopen(`, `_sopen_s(`, `_wsopen(`,
  `_wsopen_s(`, `creat(`, `_wcreat(`, `_stat(`, `_stat64(`, `_stat64i32(`,
  `_stat32(`, `_stat32i64(`, `_stati64(`, `_findfirst(`, `_findfirst64(`,
  `_findfirsti64(`, `_findfirst32(`, `_findfirst32i64(`, `_findfirst64i32(`,
  `_findnext(`, `_findnext64(`, `_findnexti64(`, `_findnext32(`,
  `_findnext32i64(`, `_findnext64i32(`, `_access(`, `_access_s(`, `_chmod(`,
  `_unlink(`, `_remove(`, `_rename(`, `_mkdir(`, `_rmdir(`, `_getcwd(`,
  `_chdir(`, `_fullpath(`, `_mktemp(`, `_mktemp_s(`, `_tmpnam(`, `_tmpnam_s(`,
  `tmpfile(`, `tmpfile_s(`, `tmpnam(`, `tempnam(`, `remove(`, `rename(`.
- wide-родня, которой нет в списке: `_wstat64i32(`, `_wstat32(`, `_wstat32i64(`,
  `_wstati64(`, `_wfindfirst(`, `_wfindfirst64(`, `_wfindfirsti64(`,
  `_wfindfirst32(`, `_wfindfirst32i64(`, `_wfindfirst64i32(`, `_wfindnext(`,
  `_wfindnext64(`, `_wfindnexti64(`, `_wfindnext32(`, `_wfindnext32i64(`,
  `_wfindnext64i32(`, `_waccess(`, `_waccess_s(`, `_wchmod(`, `_wunlink(`,
  `_wgetcwd(`, `_wchdir(`, `_wfullpath(`, `_wmktemp(`, `_wmktemp_s(`,
  `_wtmpnam(`, `_wtmpnam_s(`, `_utime(`, `_utime32(`, `_utime64(`, `_futime(`,
  `_futime32(`, `_futime64(`, `_wutime(`, `_wutime32(`, `_wutime64(`.

`std::remove(` в Win C++ TU сейчас отсутствует; добавление `remove(` принимает
возможный ложный срабатывание на `std::remove` как осознанный риск (boundary
матчит `std::remove(` — перед `remove` стоит `:`, не word).

Проверка: с boundary-семантикой в текущем дереве вне владельцев — 0 совпадений
(литеральные `_open(`/`_stat(`/`_unlink(`/`_remove(` дали бы 14 ложных файлов).

Repo-wide forbid (второй цикл `check_fs_policy.cmake`) дополнить A-вариантами:
`SHGetFileInfoA`, `GetVolumeInformationA`, `GetLongPathNameA`. `GetLogicalDrives`
и `SHAddToRecentDocs` вариантов не имеют.

## D2. Win32: guard обёрток

Политика ловит raw API, но не обёртки. Добавить в `check_fs_policy.cmake` карту
«обёртка → разрешённые относительные пути». Заголовки Win32 не сканируются
(`check_fs_policy.cmake:24-26` глобит только `*.c`/`*.cpp`), поэтому
`win_file_io.h` в таблице нет; если когда-нибудь добавить `.h`, придётся внести
`win_file_io.h` и в `canonical_owner_paths` (там объявлен `win_path_canonical`).

| Обёртка | Разрешённые пути |
|---|---|
| `win_file_read_bytes(` | `win_file_io.c`, `win_main.c` |
| `win_file_read_bytes_capped(` | `win_file_io.c`, `win_session.c` |
| `win_file_write_atomic(` | `win_file_io.c`, `win_main_save.c`, `win_print.cpp` |
| `win_file_temp_reserve(` | `win_file_io.c`, `win_print_gdi.c` |
| `win_file_temp_commit(` | `win_file_io.c`, `win_print_gdi.c` |
| `win_file_temp_discard(` | `win_file_io.c`, `win_print_gdi.c` |
| `win_file_write_bytes_direct(` | `win_file_io.c`, `win_state_file.c` |
| `win_file_write_parts_direct(` | `win_file_io.c`, `win_recovery.c` |
| `win_file_stat(` | `win_file_io.c`, `win_main.c`, `win_main_mru.c`, `win_print_gdi.c`, `win_session.c` |
| `win_file_stat_ex(` | `win_file_io.c`, `win_main_save.c`, `win_session.c` |

Ключи обёрток сопоставляются тем же boundary-хелпером: `win_file_stat(` не
матчит `win_file_stat_ex(`, `win_file_read_bytes(` — `_capped(`.

Вызов вне списка — `FATAL_ERROR "<rel>: '<wrapper>(' is outside the fs policy
(owner callers: …)"`.

Не включаются: `win_path_canonical` (уже отдельный список),
`win_path_media_class`/`win_path_media_store_allowed` — читают mount manager, не
медиа; текущие вызывающие (`win_mru.c` на touch, `win_session.c` на open) —
явные действия. Причина фиксируется комментарием.

## D3. tty: токены и guard обёрток

Первым делом в `check_fs_policy_tty.cmake` добавить
`cmake_minimum_required(VERSION 3.28)` — wrapper-allowlist'ы используют
`IN_LIST` (CMP0057), без pin'а на старом script-mode CMake поведение будет OLD.

**Токены** (call, boundary): `fchmod(`, `fchown(`, `ftruncate(`, `futimens(`,
`futimes(`, `utimensat(`, `utime(`, `lchown(`, `lchmod(`, `fstat(`, `chmod(`,
`chown(`, `link(`, `symlink(`, `linkat(`, `symlinkat(`, `utimes(`, `mkfifo(`,
`mkfifoat(`, `mknodat(`, `statx(`, `statfs(`, `statvfs(`, `creat(`, `rmdir(`,
`chdir(`, `getcwd(`, `openat2(`, `renameat2(`, `renameat(`, `unlinkat(`,
`readlinkat(`, `fchmodat(`, `fchownat(`, `faccessat(`, `mkdirat(`,
`mkostemp(`, `mkstemps(`, `mkostemps(`, `open64(`, `fopen64(`,
`freopen64(`, `stat64(`, `lstat64(`, `fstat64(`, `fstatat64(`, `openat64(`,
`truncate64(`, `ftruncate64(`, `readdir64(`, `readdir_r(`. `stat(`/`lstat(`/
`fstatat(`/`truncate(`/`readdir(` уже есть; `fstat(` добавляется явно (сейчас
его ловит только литеральный `stat(`, после D0 — нет).

Реальное дерево: комментарий `tty_menu.c:92` содержит `access (…` и после
boundary-хелпера с `[ \t]*` попадёт под `access(`; переформулировать на
`access; the items…`. Добавить fake-кейс `access (` → fail (поведение явное).

**Guard обёрток** (политика сканирует только `*.c`, объявления в
`tty_file_io.h` не проверяются — осознанно):

| Обёртка | Разрешённые пути |
|---|---|
| `tty_file_read_bytes(` | `tty_file_io.c`, `tty_cli.c`, `tty_session.c` |
| `tty_file_write_atomic(` | `tty_file_io.c`, `tty_session.c`, `tty_print.c` |
| `tty_file_write_direct(` | `tty_file_io.c` |
| `tty_file_temp_write(` | `tty_file_io.c`, `tty_print.c` |
| `tty_file_temp_cleanup(` | `tty_file_io.c`, `tty_print.c` |
| `tty_file_stat_ex(` | `tty_file_io.c`, `tty_prompt.c`, `tty_session.c` |
| `tty_file_canonical(` | `tty_file_io.c`, `tty_session.c`, `tty_prompt.c` |
| `tty_file_is_dir(` | `tty_file_io.c`, `tty_prompt.c` |
| `tty_file_list_dir(` | `tty_file_io.c`, `tty_prompt.c` |
| `tty_file_config_dir(` | `tty_file_io.c`, `tty_session.c` |
| `tty_file_make_dir(` | `tty_file_io.c`, `tty_session.c` |
| `tty_file_lock_acquire(` | `tty_file_io.c`, `tty_session.c` |
| `tty_file_lock_try_acquire(` | `tty_file_io.c` |
| `tty_file_lock_release(` | `tty_file_io.c`, `tty_session.c` |
| `tty_file_expand_path(` | `tty_file_io.c`, `tty_path_hist.c`, `tty_prompt.c` |

`fstat(`/`fchmod(` в `tty_file_io.c` — владелец, проходят.

## D4. mac: токены, регэксп open и guard обёрток

**Read-токены добавить:** `lstat(`, `fstat(`, `fstatat(`, `access(`,
`faccessat(`, `readlink(`, `readlinkat(`, `opendir(`, `readdir(`, `readdir_r(`,
`closedir(`, `statfs(`, `getattrlist(`, `fgetxattr(`, `flistxattr(`,
`fopen(`, `freopen(`, `tmpfile(`, `mktemp(` (открытие на чтение/любой режим —
допускаются всем FS-владельцам, см. ниже).

**Write-токены добавить:** `chmod(`, `chown(`, `truncate(`, `fchown(`,
`ftruncate(`, `futimens(`, `futimes(`, `utimensat(`, `utime(`, `lutimes(`,
`lchown(`, `lchmod(`, `mkdtemp(`, `mkfifo(`, `utimes(`, `mkostemp(`,
`mkstemps(`, `mkostemps(`, `unlinkat(`, `renameat(`, `linkat(`, `symlinkat(`,
`mkdirat(`, `fchmodat(`, `fchownat(`, `mkdir(`, `link(`, `symlink(`, `rmdir(`,
`creat(`, `removexattr(`, `fremovexattr(`, `fsetxattr(`, `copyfile(`,
`clonefile(`, `fclonefileat(`, `renamex_np(`, `exchangedata(`, `Darwin.remove(`,
`fopen(`, `freopen(`, `tmpfile(`, `mktemp(`.

Unqualified-токены с boundary ловят и `Darwin.x(` (перед `x` стоит `.` — не
word), поэтому отдельные `Darwin.mkdir/chmod/truncate/utimes/mkdtemp/link/
symlink/access/readlink/opendir/fstatat` не нужны. Остаются два исключения:
`Darwin.open(` (ловит открытие без `O_*`-флагов) и `Darwin.remove(` (unqualified
`remove(` осознанно не берём).

**Неквалифицированный POSIX open:** отдельное правило-регэксп по каждому Swift
файлу, только quoted-аргумент:

```cmake
string(REGEX MATCH "(^|[^A-Za-z0-9_.])open(at)?[ \t]*\\([^)]*O_[A-Z]" m "${text}")
```

- `.` исключён перед `open`, чтобы не ловить Swift-методы (`panel.open`),
  `Darwin.open` закрыт отдельным токеном.
- `[^)]*` допускает переносы внутри аргументов и останавливается на первой `)`.
- `openat` разбирается этой же формой (флаги `O_*` обязательны).
- Вне `read_owner ∪ write_owners ∪ stat_owners ∪ state_owners` — `FATAL_ERROR`.
- Остаточные дыры (документируются): `open(path, flags)` с флагами в переменной;
  unqualified `remove(path)` (совпал бы со Swift-методами `MruStore.swift:89`,
  `PrintJob.swift:158`, `PrintController.swift:94`, `AppController.swift:676`).

**Guard обёрток:**

| Обёртка | Разрешённые пути |
|---|---|
| `MacFileStat.capture(` | `io/FileState.swift`, `io/DocLoader.swift`, `app/MacSession.swift`, `app/AppController.swift` |
| `MacFileStat.isDirectory(` | `io/FileState.swift`, `io/DocLoader.swift` |
| `DocLoader.load(` | `io/DocLoader.swift`, `app/MacSession.swift` |
| `DocLoader.createEmpty(` | `io/DocLoader.swift`, `app/MacSession.swift` |
| `FileWriter.write(` | `io/FileWriter.swift`, `app/MacSession.swift` |

## D5. `src/core`: запрет FS-вызовов

В `tests/check_core_pure.cmake` (сканирует все `src/core/**/*.c|*.h`, включая
вендоренный `lex/miniz`) добавить call-токены с boundary-семантикой:
`fopen(`, `freopen(`, `fopen_s(`, `freopen_s(`, `tmpfile(`, `tmpfile_s(`,
`tmpnam(`, `tempnam(`, `open(`, `openat(`, `open64(`, `stat(`, `lstat(`, `fstat(`,
`fstatat(`, `access(`, `unlink(`, `remove(`, `rename(`, `mkdir(`, `rmdir(`,
`opendir(`, `readdir(`, `readdir_r(`, `closedir(`, `readlink(`, `realpath(`,
`truncate(`, `ftruncate(`, `chmod(`, `fchmod(`, `chown(`, `fchown(`, `utimes(`,
`futimes(`, `futimens(`, `utimensat(`, `link(`, `symlink(`, `mkfifo(`,
`mkstemp(`, `mkostemp(`, `mkstemps(`, `mkostemps(`, `mkdtemp(`, `_open(`,
`_sopen(`, `_wsopen(`, `_creat(`, `_wcreat(`, `_stat(`, `_wstat(`, `_utime(`,
`_wutime(`, `_wfopen(`, `_wfsopen(`, `CreateFileW(`, `CreateFileA(`,
`popen(`, `system(` (process/FS escape hatch: ядро не запускает процессов).
Дубли `openat`/`fstat` из первой редакции убрать.

Ошибка: `  <rel>: filesystem call '<tok>' is forbidden in core`. `src/core/temp/`
(untracked scratch) содержит только `.txt`; если появится `.c`, он попадёт под
скан — это ожидаемо.

Производительность: core — 31.6 МБ / 218 файлов, крупнейший
`lex/types/brd_lex_vm_blob_md.c` 10.7 МБ. Сопоставление — один alternation-regex
на файл (`policy_calls_in`), а не проход на каждый токен; generated-данные
`lex/types/` исключены из FS-скана (это байтовые таблицы, а не код; их
корректность стерегут `generated_tables`/`generated_lex_vm`). `core_pure` на
Windows — ~3.0 с (было ~2.2 с), `fs_policy` — ~3.0 с (было ~1.5 с): TIMEOUT 60
не трогаем, цифры пишем в memo.

## D6. `policy_selftest`: кейсы

Все — fake-деревья; проверка rc **и** подстроки сообщения. В CMake-строках
`run_case` скобки экранируются (`"CreateFileA\\("`) или берутся фразы без
скобок (`"outside the fs policy"`, `"O_RDONLY"`), иначе `MATCHES` получает
незакрытую группу. Кейс обязан проверять фразу правила/имя токена, а не только
имя файла — иначе он пройдёт при сломанном boundary.

- win: `CreateFileA(` вне владельца → fail (`outside the fs policy`);
  `_wstat64i32(` → fail; `_stat(` → fail; `fopen(`/`fopen_s(` → fail; `_open (`
  (пробел) → fail; `void win_find_open(void);`, `_opent(`, `statt(` → pass
  (граница); `win_find.c` с `win_file_stat(` → fail (`win_file_stat`);
  `win_main_mru.c` с `win_file_stat(` → pass; `sub/win_main_mru.c` с ним же →
  fail (точный путь); `win_main_save.c` с `win_file_stat_ex(` → pass;
  `win_session.c` с `win_file_read_bytes_capped(` → pass; `win_file_io.c` с
  ANSI/wstat → pass; `src/evil.c` с `SHGetFileInfoA` → fail (repo-wide).
- tty: `fchmod(` вне владельца → fail; `futimes(`/`mkdirat(`/`linkat(`/
  `symlinkat(`/`unlinkat(` → fail; `access (` (комментарий-форма) → fail;
  `tty_render.c` с `tty_file_stat_ex(` → fail (wrapper); `sub/tty_session.c` с
  ним же → fail (точный путь); `tty_session.c` с ним же → pass; `tty_file_io.c`
  с `fchmod(`/`unlinkat(` → pass.
- mac: `Darwin.access(` вне владельца → fail (проверять `Darwin`);
  `open(path, O_RDONLY)`, `open (path, O_RDONLY)`, multiline `open(\n path,
  O_RDONLY)` → fail; `func open(path: String)`, `openDisk(`, `openDocument(`,
  `openGroup(`, `options.remove(.x)`, `open(path, flags)` → pass; `Darwin.open($0,
  O_RDONLY)` в `io/RecoveryStore.swift` → pass; `app/Evil.swift` с
  `MacFileStat.capture(` → fail; `sub/MacSession.swift` с ним же → fail (точный
  путь); `app/MacSession.swift` с ним же → pass; `FileManager.`/`NSOpenPanel` в
  не-владельце → fail (plain-токены); `fgetxattr(`/`fsetxattr(` → fail.
- core: `brd_bad.c` с `fopen(` → fail; `fopen_s(` → fail; `brd_doc.c` с
  `brd_doc_open(` → pass; `brd_mru.c` с `brd_mru_remove(` → pass;
  `lex/miniz/evil.c` с `fopen(` → fail (рекурсивный вендоренный скан).

## D7. Документация, gate и memo

- Шапки скриптов: tty — «fd-level read/write свободен, fd-метаданные — нет»;
  Win — заголовки не сканируются (glob `.c/.cpp`), wrapper-allowlist; core —
  FS-call ban; mac — ограничения open-регэкспа (flags-переменная, unqualified
  `remove`).
- `gate.bat`: перед ctest добавить read-only preflight реальных tty/mac деревьев
  (скрипты текстовые, работают на Windows):
  `cmake -DBRED4_SOURCE_DIR="%ROOT%." -P "%ROOT%tests\check_fs_policy_mac.cmake"`
  и то же для `check_fs_policy_tty.cmake`; иначе блокер класса `access (` не
  виден на Windows-гейте.
- `docs/ARCHITECTURE.md` §policy: boundary-семантика, wrapper-allowlists, core
  FS-deny, mac open-регэксп, новый состав токенов.
- `memo/log-windows.md`: запись по этапу; `memo/facts-windows.md` — runtime
  `core_pure`/`fs_policy` после замера (счётчики тестов не меняются).
- mac-машина: `memo/log-macos.md`/`facts-macos.md` — после прогона реальных
  деревьев (`ctest --test-dir build -L policy`), это финальная проверка D3/D4.
- План и аудит — `docs/notes/plan_denylist_2026-12-13.md`,
  `docs/notes/audit_plan_denylist_2026-12-13.md`.

## Гейты

- После пакета: `build.bat Debug` + `test.bat fast` + `ctest -R policy_selftest`.
- Конец: `gate.bat` (Debug 74/74 + skip-check + perf + tty/mac preflight).
  Asan/Release не нужны: C-код не меняется, только CMake-политики.
- Mac-машина после pull: `ctest --test-dir build -L policy` (реальные деревья).

## Риски

- Regex-цена: win ~80 файлов × ~180 токенов; core — 31.6 МБ с prefilter'ом.
  Замерить `fs_policy`/`core_pure` до/после (сейчас ~1.5 с / ~2.2 с, TIMEOUT 60).
- Комментарии/строки по-прежнему дают совпадения; новый токен в комментарии
  не-владельца валит тест — осознанно (реальный случай `access (` уже есть).
- Wrapper-allowlist может пропустить легального вызывающего: проверка — реальный
  прогон политик на дереве (в т.ч. preflight в `gate.bat`), не только fake-кейсы.
- mac-скрипт на Windows гоняется по реальному дереву preflight'ом; окончательно —
  на mac.
- `file(RELATIVE_PATH)` даёт прямые слэши; allowlist'ы пишутся с `/`.
- CRLF: `[ \t]*` не включает `\r`, но обычная форма `_open(\r\n` матчится;
  перенос строки между именем и `(` не поддерживается.
- `std::remove(` в Win C++ даст ложное срабатывание на `remove(` — сейчас
  вхождений нет, риск принят.
