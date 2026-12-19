# Аудит правки: создание родителей config-каталога tty и холодные ini-файлы — 2026-12-19

**Вход:** правка `9abac85e` (`tty_file_make_dir` → `tty_file_make_dirs`)
и вопрос о других ini-файлах, создаваемых на холодную.
**Метод:** сверка диффа с `src/platform/tty/tty_file_io.c`,
`tty_session.c`, `tty_recovery.c`, `tty_settings.c`, тестами tty;
сравнение с mac (`MruStore.swift`, `SettingsStore.swift`) и Win32
(`win_state_file.c`, `win_recovery.c`, `win_mru.c`, `win_prefs.c`,
`win_find_store.c`). Проверки — WSL Ubuntu 24.04, `fs_policy_tty`,
`test_tty_app`, `test_tty_file_io`, `test_tty_scan`.

**Вердикт:** правка корректна, регрессий нет; все четыре tty-ini
(`mru.ini`, `paths.ini`, `find.ini`, `settings.ini`) получают фикс
централизованно. Найдено одно ограничение вне холодного дефолтного пути:
Win32 env-override `BRED4_SETTINGS_DIR`/`BRED4_RECOVERY_DIR` с отсутствующим
родителем (P3; исправлено рекурсивным `win_file_dir_ensure`).

## Проверка правки

- `tty_file_make_dir` теперь вызывает `tty_file_make_dirs(path, 0755)`:
  промежуточные каталоги создаются с `0755`, конечный — с прежним `0755`;
  `EEXIST` на каждом уровне идемпотентен; при компоненте-файле возвращает
  `false`; длина пути ограничена буфером `tmp[1200]`, а `tty_file_config_dir`
  принимает только результат `< 1024`, т.е. усечения нет.
- `lock_dir` по-прежнему вызывает `(void)tty_file_make_dir(dir)` перед
  `open(state.lock)`; теперь родители создаются до lock. Если создать
  каталог не удалось, поведение прежнее: lock не взят, вызывающий сообщает
  `state: lock unavailable` и не пишет файл.
- `fs_policy_tty` допускает `tty_file_make_dirs` только в `tty_file_io.c`;
  вызов внутри `tty_file_make_dir` остаётся в том же файле. `fs_policy_tty`
  и `core_pure` пройдены.

## Другие холодные ini-файлы

- **tty `mru.ini`, `paths.ini`, `find.ini`, `settings.ini`** — все записи
  (`tty_session_commit_mru`, `commit_paths`, `commit_prefs`,
  `commit_settings`, а также `clear_mru`) идут через
  `tty_file_lock_acquire` → `lock_dir` → `tty_file_make_dir` (либо явный
  `tty_file_make_dir(dir)` после lock). После правки все они создают
  отсутствующую цепочку `$XDG_CONFIG_HOME`/`~/.config/bred4`.
  `settings.ini` из `tty_settings.c` тоже пишется через
  `tty_session_commit_settings`. Добавлен регресс-тест
  `TtyApp.ColdConfigHomeCreatesAllInis`: `XDG_CONFIG_HOME=<temp>/fresh`
  с отсутствующим `fresh`, после коммитов созданы все четыре файла;
  `MruRoundtrip` также теперь проверяет отсутствующего родителя.
- **tty recovery/state** — `tty_recovery_begin` и `tty_recovery_write`
  используют `tty_file_make_dirs(dir, 0700)` (рекурсивно, уже было);
  `state.lock` создаётся через `lock_dir`. Проблемы нет.
- **tty print** — `tty_print.c` пишет пользовательский PDF-выход через
  `tty_file_write_atomic`; родительский каталог выбранного пользователем
  пути не создаётся намеренно (ошибка пути ожидаема), к ini/холодному
  конфигу не относится.
- **macOS** — `MruStore` и `SettingsStore` вызывают
  `createDirectory(at:withIntermediateDirectories: true)` и перед lock, и
  перед записью; `RecoveryStore` также создаёт каталог с
  intermediate-каталогами. Проблемы нет.
- **Win32 (дефолтный холодный профиль)** — `settings_dir` берёт
  `%LOCALAPPDATA%` через `SHGetFolderPathW(CSIDL_LOCAL_APPDATA |
  CSIDL_FLAG_CREATE)`, затем создаёт один дочерний `Bred4`; родитель уже
  создан/существует. `win_recovery.c` создаёт `Bred4`, затем `Recovery` —
  оба уровня с существующими родителями. `mru.ini`/`settings.ini`/
  `find.ini` используют `win_state_paths`, поэтому холодный дефолт
  безопасен.
- **Win32 env override (P3, исправлено)** — `win_state_file.c` и
  `win_recovery.c` переведены на общий рекурсивный `win_file_dir_ensure`
  в `win_file_io.c`: создаёт всю цепочку компонентов (drive/UNC/`\\?\`/
  относительные пути), существующий каталог — успех, путь-файл — ошибка;
  `win_file_io.c` включён владельцем в `fs_policy`, вызовы разрешены из
  `win_state_file.c`/`win_recovery.c`. Регресс-тесты:
  `IoFixture.EnsureDirCreatesMissingParents`, `MruStateDir.NestedOverrideCreatesParents`,
  `RecoveryStateDir.NestedOverrideCreatesParents`; `gate.bat` — 78/78,
  perf 6/6, `policy_selftest` зелёный.

## Проверка

- WSL Ubuntu 24.04: `test_tty_app` — **227/227** passed (включая новые
  `ColdConfigHomeCreatesAllInis` и `MruRoundtrip`); ранее в этой же
  сессии `test_tty_file_io`, `test_tty_scan`, `test_tty_paint` — passed;
  `core_pure`, `fs_policy`, `fs_policy_tty` — passed.
- Установленный `~/.local/bin/br4` пересобран после фикса (sha256
  `7f648dab…d30d4`); tmux-smoke с временными `HOME`/`XDG_CONFIG_HOME`
  подтвердил запись `mru.ini` на холодном вложенном config-пути.
- Win32: целевые тесты `test_file_io_win32`, `test_mru_win32`,
  `test_recovery_win32`, `test_find_store_win32`, `test_prefs_win32`,
  `test_find_win32`, `test_session_win32`, `fs_policy`, `policy_selftest`
  — passed; полный `gate.bat` — ctest **78/78**, perf **6/6**.
- `win_file_dir_ensure` проверен на вложенный отсутствующий путь,
  идемпотентность и отказ, если компонент — файл; `MruStateDir` и
  `RecoveryStateDir` доказывают создание `mru.ini` и recovery-контейнера
  через env override с отсутствующей цепочкой родителей.

**Что проверено и чисто:** все tty ini-writers; рекурсивность и права
`tty_file_make_dir`; recovery state dir; fs-policy; mac Directory-создание;
Win32 дефолтный путь `%LOCALAPPDATA%\Bred4`.
**Не просмотрено:** произвольные пользовательские `BRED4_*_DIR` на Win32
(только отмечено ограничение), файловые системы с не-локальными правами
и гонки между разными пользователями.
