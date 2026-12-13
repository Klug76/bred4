# Аудит плана: закрытие остаточных дыр deny-list (2026-12-13)

**Вход:** `docs/notes/plan_denylist_2026-12-13.md`.
**Метод:** независимый read-only аудит отдельным агентом: план сверен с реальным
деревом (`src/platform/{win32,mac,tty}`, `src/core`), существующими политиками и
CMake 4.3.1; предложенные паттерны прогнаны по всем файлам, CMake-семантика
проверена экспериментами/документацией. Рабочие файлы не менялись.
**Вердикт: approve-with-changes** — направление верное, но до реализации нужны
поправки: в текущем виде план делает реальный TTY-гейт красным и содержит две
CMake-ошибки.

## Блокеры

1. **Реальное TTY-дерево уже нарушает новое правило `[ \t]*`.**
   `src/platform/tty/tty_menu.c:92` — комментарий `* access (the items live in
   g_dyn until the next build).`; после перевода токенов на boundary-хелпер с
   `[ \t]*` паттерн `access[ \t]*\(` совпадёт, `tty_menu.c` — не владелец, гейт
   на Linux/macOS станет красным. Windows этого не увидит: `fs_policy_tty`
   регистрируется только при `NOT WIN32` (`CMakeLists.txt:1414-1423`).
   **Правка:** переформулировать комментарий (`access; the items…`) и добавить
   fake-кейс `access (` — поведение должно быть явным.

2. **`check_fs_policy_tty.cmake` без `cmake_minimum_required`.**
   В скрипте нет version-pin, а wrapper-allowlist'ы используют `IN_LIST`
   (CMP0057). На старом script-mode CMake на mac это даст OLD-поведение.
   **Правка:** добавить `cmake_minimum_required(VERSION 3.28)`, как в трёх
   остальных скриптах.

3. **Win-заголовки не сканируются.** `check_fs_policy.cmake:24-26` глобит только
   `*.c`/`*.cpp`; `win_file_io.h` в таблицах D2 — мёртвые записи. Если «починить»
   glob, сломается canonical-guard: `win_file_io.h:116` объявляет
   `win_path_canonical`, а `canonical_owner_paths` содержит только `.c`.
   **Правка:** оставить заголовки вне скана (как в tty), убрать `win_file_io.h`
   из allowlist'ов; если когда-нибудь включать `.h` — добавить `win_file_io.h` в
   `canonical_owner_paths` и selftest на объявления.

4. **mac open-регэксп в плане записан с неверным CMake-квотингом.**
   В плане `\(` — identity escape, группа останется незакрытой, CMake упадёт.
   В кавычках нужно `\\(`, а `[ \t]`/`[^)]` — одиночные backslash'и; в bracket-
   аргументе `\t`/`\n` станут литеральными и классы сломаются.
   **Правка:** только quoted argument:
   `string(REGEX MATCH "(^|[^A-Za-z0-9_.])open(at)?[ \t]*\\([^)]*O_[A-Z]" m "${text}")`.

5. **Union владельцев для open-регэкспа не включал `state_owners`.**
   `io/RecoveryStore.swift:536` — `Darwin.open($0, O_RDONLY)`, а RecoveryStore —
   state-владелец. Отдельное правило «вне read/write/stat» завалило бы его.
   **Правка:** исключить `.` перед `open` (`.open(` — Swift-методы и
   `Darwin.open`, который закрыт отдельным токеном) и добавить `state_owners` в
   union; selftest: `Darwin.open` в RecoveryStore → pass.

## Major

6. **Win narrow CRT неполон:** нет `remove(`, `rename(`, `tmpfile(`, `tmpnam(`,
   `tempnam(`, `creat(`, `fopen_s(`, `freopen_s(`, `_wfopen_s(`, `_wfreopen_s(`,
   `_wsopen(`, `_wsopen_s(`, `_wcreat(`, `_access_s(`, `_waccess_s(`,
   `_mktemp_s(`, `_wmktemp_s(`, `_tmpnam_s(`, `_wtmpnam_s(`, `_utime(/_futime(/
   `_wutime(` и 32/64-вариантов. Boundary-матчинг не ловит `fopen_s(` через
   `fopen(`. `std::remove` в Win C++ сейчас отсутствует — добавить `remove(` и
   зафиксировать возможный ложный срабатывание как принятый риск.
7. **`_findfirst` неполон:** нет `_findfirst32/32i64/64i32`, `_findnext32/32i64/
   64i32` и `_w`-вариантов.
8. **TTY `*at` асимметричен mac:** нет `mkdirat(`, `linkat(`, `symlinkat(`.
9. **TTY не хватает `*64`/fd/link-метаданных:** `futimes`, `lchown`, `lchmod`,
   `utime`, `rmdir`, `creat`, `chdir`, `getcwd`, `open64`, `stat64`, `lstat64`,
   `fstat64`, `fstatat64`, `openat64`, `truncate64`, `ftruncate64`, `fopen64`,
   `freopen64`, `readdir64`, `readdir_r`, `mkfifoat`, `mknodat`, `statfs`,
   `statvfs`.
10. **mac неквалифицированный POSIX неполон:** нет `mkdir(`, `link(`, `symlink(`,
    `fopen(`, `freopen(`, `rmdir(`, `creat(`, `tmpfile(`, `mktemp(`, `futimes(`,
    `lutimes(`, `utime(`, `lchown(`, `lchmod(`. После их добавления
    `Darwin.mkdir/chmod/truncate/utimes/mkdtemp/link/symlink` избыточны (boundary
    видит `Darwin.x(` через `.`); оставить `Darwin.open(` (не-O_ формы) и
    `Darwin.remove(` (unqualified `remove(` осознанно не берём).
11. **mac xattr `f*` после boundary теряются:** plain FIND ловил `fgetxattr(`
    подстрокой; добавить `fgetxattr(`, `fsetxattr(`, `flistxattr(`,
    `removexattr(`, `fremovexattr(`.
12. **`[ \t]*` quoting-ловушка:** helper и mac-регэксп — только quoted argument;
    bracket-аргумент превращает `\t` в литерал. Добавить pass-кейсы `_opent(`,
    `opent(path, O_RDONLY)`, `statt(` и fail-кейсы `_open (`, `fopen\t(`,
    `open (path, O_RDONLY)`.
13. **mac open-регэксп:** `[^;\n]*` не пропускает переносы внутри аргументов;
    заменить на `[^)]*` (стоп на первой `)`); flags-переменная (`open(path,
    flags)`) остаётся документированной дырой; declaration с default
    `O_RDONLY` и `panel.open` — проверить тестами.
14. **`(at)?` нельзя передавать в helper:** helper вырезает `(`, получится
    несбалансированная группа. Жёсткое правило: helper принимает только токены,
    оканчивающиеся ровно одной `(`.
15. **CRLF/слэши:** риск переоценён; `[ \t]*` не включает `\r`, но обычный
    `_open(\r\n` матчится; `file(RELATIVE_PATH)` даёт `/`, существующие кейсы
    подтверждают.

## Wrapper-allowlists

16. **Составы вызовов верны** (включая определения и `win_print.cpp` как
    `win_print.cpp`); пропущенных легальных вызывающих и слишком широких записей
    нет.
17. **Коллизии префиксов:** `win_file_stat` не должен матчить
    `win_file_stat_ex(`, `win_file_read_bytes` — `_capped(`. Использовать
    boundary-helper для обёрток; добавить pass-кейсы `win_main_save.c` +
    `win_file_stat_ex(`, `win_session.c` + `win_file_read_bytes_capped(` и
    moved-copy fail-кейсы (`sub/win_main_mru.c`, `sub/tty_session.c`,
    `app/sub/MacSession.swift`).
18. Записи файлов-определений mac (`FileState.swift`, `DocLoader.swift`,
    `FileWriter.swift`) безвредны, но не нужны: определения неквалифицированы.

## Core

19. **Текущее дерево чисто**, размещение в `check_core_pure.cmake` корректно:
    miniz имеет `MINIZ_NO_STDIO`, `src/core/temp` — только `.txt`; рекурсия
    покрывает вендоренный каталог.
20. **Список неполон:** добавить `fopen_s(`, `freopen_s(`, `tmpfile_s(`,
    `tmpnam(`, `tempnam(`, `ftruncate(`, `fchmod(`, `fchown(`, `futimens(`,
    `futimes(`, `utimes(`, `_sopen(`, `_wsopen(`, `_creat(`, `_utime(`,
    `mkostemp/mkstemps/mkostemps`, `rmdir(`, `mkfifo(`; решить про `popen(`/
    `system(` (предлагается запретить как process/FS escape); убрать дубли
    `openat`/`fstat`.
21. **Производительность:** core — 31.6 МБ / 218 файлов, крупнейший
    `brd_lex_vm_blob_md.c` 10.7 МБ; ~47 regex-проходов могут дать ~19 с при
    TIMEOUT 60. **Правка:** перед regex — `string(FIND content name)` (дешёвый
    prefilter), замер до/после, при необходимости TIMEOUT 120 и запись в memo.

## Selftest

22. **Сообщения с `(` — невалидные CMake-regex:** `"CreateFileA("` — незакрытая
    группа. Экранировать `\\(` (`"CreateFileA\\("`) или брать фразы без скобок
    (`"outside the fs policy"`, `"O_RDONLY"`).
23. **Fail-кейсы должны падать по правильной причине:** матчить фразу правила +
    имя токена/обёртки; `Darwin.access(` сообщит unqualified `access(`, поэтому
    кейс должен проверять именно `Darwin`-правило или порядок/сообщение.
24. **Не хватает кейсов:** TTY `fstat(`, `futimes`, `mkdirat`, `linkat`,
    `symlinkat`; Win `_stat(`, `win_file_stat_ex(` pass, `_capped(` pass,
    пробел/таб перед `(`, `_opent(` pass, `SHGetFileInfoA` repo-wide; mac
    `lstat(`/`fstat(`, `Darwin.open` pass, open-негативы (`openDisk(`,
    `openDocument(`, `openGroup(`, `options.remove(`, `func open`, multiline,
    flags-variable), plain-токены `FileManager.`/`NSOpenPanel`; core
    `brd_mru_remove(` pass, `fopen_s(` fail, miniz-подкаталог fail.
25. **Windows-гейт не видит реальные tty/mac деревья.** `fs_policy_tty`
    (`NOT WIN32`) и `fs_policy_mac` (`APPLE`) на Windows не запускаются, а
    selftest использует fake-деревья — блокер 1 проскочил бы. **Правка:** в
    `gate.bat` добавить read-only preflight обоих скриптов по реальному дереву
    (они текстовые и работают на Windows).
26. **Memo/доки:** обновить `core_pure` runtime в `memo/facts-windows.md`,
    `memo/log-windows.md`; отметить mac-прогон как финальную проверку D4/D5;
    поправить шапки скриптов (tty «fd-level free», Win header glob, core FS,
    mac open-ограничения); исправить список коллизий `remove(` (реальные:
    `MruStore.swift:89`, `PrintJob.swift:158`, `PrintController.swift:94`,
    `AppController.swift:676`).
27. **mac-специфика:** `copyfile(`, `clonefile(`, `fclonefileat(`,
    `renamex_np(`, `exchangedata(`, `statfs(`, `getattrlist(` не покрыты — нет
    текущих вхождений; добавить или задокументировать. Unqualified `remove(`
    остаётся дырой (осознанно).
28. Регистрация/счётчики тестов не меняются — новых ctest-записей не нужно.

## Принятые поправки (внесены в план)

- D0: helper только для токенов с одной `(`, quoted args, `\\(`; prefilter для
  core.
- D1: добавлены narrow/secure/`_findfirst*`, `std::remove` риск зафиксирован.
- D2: `win_file_io.h` убран; заголовки Win не сканируются.
- D3: `cmake_minimum_required`, `*at`, `*64`, fd/link-метаданные, `rmdir/creat/
  chdir/getcwd/readdir_r`, `mkfifoat/mknodat/statfs/statvfs`; комментарий
  `tty_menu.c:92` переформулирован; `access (` — fake-кейс.
- D4: unqualified POSIX + xattr `f*` + mac-API; избыточные `Darwin.*` убраны
  (оставлены `Darwin.open`, `Darwin.remove`); regex `[^)]*`, dot-exclusion,
  state-владельцы; flags-переменная — документированная дыра.
- D5: полный список, `popen/system`, prefilter, замер.
- D6: экранирование сообщений, специфичные матчи, новые кейсы.
- D7: preflight tty/mac в `gate.bat`, обновление шапок/memo.
- Отложено осознанно: unqualified `remove(` на mac; `open(path, flags)`;
  комментарии/строки считаются; `.h` вне скана на Win/tty.
