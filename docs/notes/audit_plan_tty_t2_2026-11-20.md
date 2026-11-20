# Аудит docs/notes/plan_tty_t2_2026-11-20.md (план T2)

Дата: 2026-11-20. Метод: вёрка адресов плана с кодом (grep по
определениям), проверка CMake-точек врезки. Код не менялся.

**Вердикт.** Противоречий нет; адреса подтверждены, поправок не требуется.

## Подтверждено

1. **tests/posix_vmem.c** — контракт подтверждён телом (:39-78):
   reserve mmap PROT_NONE+MAP_NORESERVE, release munmap, commit
   mprotect RW (zero-init ядром), decommit madvise MADV_DONTNEED +
   PROT_NONE; page-align range обтягивается до страниц (win-поведение
   VirtualAlloc); `_DEFAULT_SOURCE` для madvise на glibc — включить и
   в tty_vmem.c.
2. **win_file_io.c** — адреса: `win_file_read_bytes` :6,
   `win_file_write_bytes_direct` :115, `win_file_write_atomic` :122
   (tmp + ReplaceFileW, fallback на direct для hardlink/reparse —
   в POSIX не переносится, rename(2) атомарен на той же ФС),
   `win_file_stat_ex` :226, `win_file_stat` :254,
   `win_file_stat_equal` :261. BRD_MAX_FILE_SIZE = 256 МиБ
   (brd_file.h:26).
3. **win_edit_input.c** — `edit_char_input` :928 (WM_CHAR-поток),
   WM_KEYDOWN-диспатч :1475/:1151; WM_CHAR вызывает
   `edit_char_input(st, (WCHAR)wp, shift)` :1499-1501 — декодер TTY
   заменяет оба входа событиями TEXT/KEY.
4. **win_edit_clipboard.c** — маркеры: `MSDEVColumnSelect` :147,
   `vscode-editor-data` :148, `CF_UNICODETEXT` :206/:255. Подтверждено:
   column-payload существует только как OS-формат; OSC 52 text-only —
   решение §1 корректно, реестр расхождений — design
   `design_edit_state_core_2026-11-20.md` §6 (:100).
5. **win_edit_renderer_d2d.c** — `d2d_paint_rows` :1729 (paint-вход
   рендера; painter TTY — только буфер/дифф/SGR, клеточный пайплайн
   ядра подключает T3).
6. **tests/check_fs_policy.cmake** — форма токенов подтверждена
   (:30/:35 — подстроки с открывающей скобкой); tty-токен-лист §5
   следует той же конвенции.
7. **CMake**: `bred4_add_test` :529 (tests/${name}.c + VMEM_SRC +
   bred4_core_test + FLO_DEBUG_MODE=2 + warnings_as_errors + TIMEOUT
   120 LABELS fast;core), `VMEM_SRC` win/posix-гейт :523-526,
   policy-тесты :885-905 (fs_policy :891, fs_policy_mac в
   BRED4_MAC_SWIFT-гейте), `bred4_warnings_as_errors` :70 (MSVC /WX,
   иначе -Werror). core_pure сканирует только src/core — tty не задет;
   test_hermetic запрещает desktop-токены — FS в тестах допустим.
8. **docs/keys.md** — снимок CUA-таблицы от k_hotkeys[] (win_edit_edit.c)
   — отдаётся T3, в срезе T2 не нужен.

## Примечания (принято)

- SIGWINCH-флаг — единственный async-путь: хендлер пишет
  volatile sig_atomic_t, consume через `winch_pop` сейма; никаких
  вызовов из хендлера.
- OSC 52 decode принимает ответ только целиком на вход (поиск
  `ESC]52;` внутри буфера — не задача декодера клипа; T3 стримит).
- base64 — свой минимальный кодек (pad '='; без алфавитных опций),
  декод строго отказывается на мусоре.
- tty-тесты получают метку `tty` дополнительно к `fast;core` — T6
  отфильтрует линуксовый прогон; на Windows tty-таргеты не строятся.
