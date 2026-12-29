# План фиксов по аудиту TTY (`br4`) 2026-12-25

Источник — `docs/notes/audit_tty_2026-12-25.md` (34 находки: 4 P1, 14 P2,
16 P3; все E2). План составлен до правок; порядок — P1 → P2 → P3; каждый
срез самостоятелен, заканчивается regression-тестом и прогоном tty-набора
(WSL Debug + ASan).

**Статус (2026-12-29): T1–T11 сделаны, live-приёмка WSL/WT пройдена.**
Закрыты все 4 P1, 14 P2, 16 P3. Гейт: WSL Debug (`/home/admin/b4-tty`)
`ctest -L tty` 13/13, `fs_policy_tty` и `test_hermetic` passed; WSL ASan
(`/home/admin/b4-tty-asan`) `ctest -L tty` 13/13. Live-приёмка 29.12 (WSL
Ubuntu-24.04 + WT 1.25): CLI/санитайзер/FIFO/NOT_DURABLE/hardlink, SIGHUP и
SIGTSTP+fg recovery, tmux split CSI/OSC и DCS/C1, незакрытая paste, большая
копия, elevated save под `sudo 1.9.15p5` (`use_pty` on/off: happy path,
Ctrl+C/`n`/SIGTERM/10-мин таймаут, suspend после sudo), два параллельных
recovery-контейнера, OSC 52 в буфер Windows через WT-direct. Не выполнялись:
macOS-сборка и `poll` на устройстве, настоящий ssh-разрыв.

## Принципы

- P1 закрываются первыми, отдельными коммитами; P2 — следующими; P3 —
  сводными проходами внутри тематических срезов (карта ниже).
- Каждый фикс приходит с regression-тестом на свой класс. Где сценарий
  недостижим герметично (root-ребёнок, реальный termios, sudo), тестируется
  выделенный чистый helper или шов; сам сценарий остаётся в live-check.
- Инварианты проекта не двигаются: `src/core/**` остаётся POSIX-free; тесты
  без реального tty, фокуса и `Sleep`; `test_hermetic` зелёный; `fs_policy_tty`
  — все FS-вызовы только в `tty_file_io.c` (новые `tty_file_*` обёртки и
  удалённые добавляются в `tests/check_fs_policy_tty.cmake`).
- Комментарии в коде — только английский и только там, где код не говорит
  сам; контракты в заголовках обновляются честно (`.h` — часть фикса).
- WSL-сборка вне дерева (Windows `build/` не трогаем); после правок на
  `/mnt/e` — `--clean-first` или явная пересборка затронутых таргетов
  (mtime drvfs, `memo/facts-windows.md`).

## Карта находок → срезы

| Срез | Находки | Итог |
|---|---|---|
| T1 | P1-1, P3-13 | root-ребёнок ничего не удаляет по недоверенному пути; сокет/peer проверены |
| T2 | P1-2 | ошибка `fsync` каталога = NOT_DURABLE, сохранение не лжёт |
| T3 | P1-3 | не-TUI диагностики идут через один байтовый санитайзер |
| T4 | P1-4, P3-14 | idle-flush резолвит только одиночный ESC; split-invariance; длинная CSI/переполнение параметров |
| T5 | P2-1, P2-2, P3-1, P3-2, P3-3, P3-5, P3-7 | контракт терминала: isatty/SIGPIPE, HUP во время кадра, частичный вход, termios-верификация, сигналы, POLLHUP/POLLIN, молчаливый отказ входа |
| T6 | P2-3, P2-4, P3-4, P3-12 | ограниченные/отменяемые ожидания: elevate-родитель, `flock`, синхронные дети, гонка отмены в child |
| T7 | P2-5, P2-6, P2-7, P3-9, P3-10, P3-11 | чтение/атомарная запись/recovery-файлы: FIFO, short-read, `mkstemp`/`unlink`, метаданные, drop, каталог/имена |
| T8 | P2-8, P2-9 | Save As не мутирует сессию до записи; recovery claim/cleanup/retire без TOCTOU и без retire живого |
| T9 | P2-10 | elevated save сверяет xattr по обновлённому списку temp |
| T10 | P2-12, P3-6, P3-15, P3-16 | декодер/ключи: C1/DCS/APC/PM/SOS, CRLF, NUL, строгий UTF-8 в CONFIRM |
| T11 | P2-11, P2-13, P2-14, P3-8 | paste/OSC 52/примитив вывода: кап OSC 52, привязка paste к поверхности, незакрытая paste, `text_out` |

## Порядок и зависимости

1. T1 → коммит, tty-прогон.
2. T2 → коммит, tty-прогон; нужен новый результат записи для T8.
3. T3 → коммит, tty-прогон (нужен T5 для сообщений о termios-ошибках).
4. T4 → коммит, tty-прогон; конец блока P1 — полный Debug + ASan tty-прогон.
5. T5 → коммит, tty-прогон (общий модуль сигналов нужен T6).
6. T6 → коммит, tty-прогон.
7. T7 → коммит, tty-прогон (швы чтения/записи нужны T8).
8. T8 → коммит, tty-прогон; конец блока P2 — полный Debug + ASan tty-прогон.
9. T9 → коммит, tty-прогон.
10. T10 → коммит, tty-прогон.
11. T11 → коммит, tty-прогон; итоговый полный Debug + ASan tty-прогон.

T5 и T6 делят файлы сигналов (`tty_app.c`, новый `tty_signal.*`) — идти
последовательно. T7 и T8 делят `tty_recovery.c`/`tty_file_io.c` — идти
последовательно. T1 и T6 не пересекаются по функциям, но оба в
`tty_elevate.c`: T6 идёт после T5/T4, чтобы не смешивать диффы.

## Гейт и среда

WSL Debug (вне дерева, `/tmp/b4-tty`):

```
cmake -S /mnt/e/cpp/work/bred4 -B /tmp/b4-tty -DCMAKE_BUILD_TYPE=Debug
cmake --build /tmp/b4-tty -j"$(nproc)" --target bred4_tty test_tty_term \
  test_tty_decode test_tty_paint test_tty_clip test_tty_file_io \
  test_tty_elevate test_tty_path_hist test_tty_theme test_print_tty \
  test_tty_app test_tty_prompt test_tty_recovery test_tty_scan
ctest --test-dir /tmp/b4-tty -L tty --output-on-failure
ctest --test-dir /tmp/b4-tty -R fs_policy_tty --output-on-failure
```

ASan-дерево (`/tmp/b4-tty-asan`, `-DBRED4_ASAN=ON`) — тем же набором в конце
P1, в конце P2 и в конце прохода. `test_hermetic` и policy-тесты — в полном
`ctest -L tty`/`fs_policy_tty`; Windows `gate.bat` не требуется, пока не
затронут core (он в плане не затрагивается). Новые цели/файлы добавляются в
`BRED4_TTY_SOURCES` (базовые объекты) или `BRED4_TTY_APP_SOURCES` (app).

---

## T1 — elevated save: root-ребёнок не чистит сокет; peer/socket проверяются

### Изменения

1. Убрать `tty_file_elev_socket_cleanup_path(socket_path)` из
   `tty_elevate.c:1434` и `:1498`; удалить саму функцию
   (`tty_file_io.c:1764-1776`), стаб (`:1932-1935`) и объявление
   (`tty_file_io.h:259`). Единственная точка уборки — родитель
   (`tty_elevate.c:1065`), который владеет своим `mkdtemp 0700`/`0700`-каталогом.
   Из `tests/check_fs_policy_tty.cmake` убрать обёртку из `tty_wrappers` и
   `wrap_tty_file_elev_socket_cleanup_path`.
2. Родительский `tty_file_elev_socket_cleanup(dir, sock)` сделать fail-closed:
   открыть `dir` с `O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW`, `fstat`
   (`S_ISDIR`, `st_uid == geteuid()`, `(st_mode & 0777) == 0700`), проверить
   `sock == dir + "/" + leaf` (один компонент, без `/`), `unlinkat(dirfd, leaf,
   0)`, закрыть, затем `rmdir(dir)` (или `unlinkat(AT_FDCWD, dir, AT_REMOVEDIR)`).
   Ошибки не логируются как фатальные, но и не выполняют удаление.
3. Ребёнок (`tty_elevate.c:1301-1318`) до `connect` проверяет путь новым
   `tty_file_elev_socket_verify(const char *sock, uint32_t *out_owner, uint32_t *out_errno)`:
   открыть каталог сокета `O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW`, `fstat`
   (S_ISDIR, mode 0700), `fstatat(dirfd, leaf, AT_SYMLINK_NOFOLLOW)`
   (S_ISSOCK, uid сокета == uid каталога, mode 0600); `out_owner` получает uid
   каталога/сокета. После `connect` — `SO_PEERCRED` (`getsockopt`),
   `cr.uid == sock_owner`; несовпадение → `close`, выход
   `TTY_ELEV_EXIT_BAD_REQUEST` до чтения запроса и без ответа. Ожидаемый
   владелец берётся из каталога сокета, а не из `getuid()`: `sudo` может
   выставить real uid 0, а родитель-сокет создан вызывающим пользователем.
4. `tests/check_fs_policy_tty.cmake`: `tty_file_elev_socket_verify` в
   `tty_wrappers`, `wrap_... "tty_file_io.c;tty_elevate.c"`.

### Тесты

`test_tty_elevate.c`:
- `SocketVerifyRequiresPrivateDirAndSocket` — `mkdtemp` 0700, `bind` AF_UNIX на
  `<dir>/s`, `chmod(0600)` → `verify` true и owner == `getuid()`; варианты с
  каталогом 0755, симлинком-каталогом и сокетом 0644 → false;
- `SocketCleanupRemovesOwnAndRefusesSymlink` — cleanup удаляет `s` и каталог;
  `link -> dir`, cleanup(link, link/s) → файл в `dir` цел;
- под `#if defined(__linux__)`: `PeerCredMatchesConnectedUid` —
  `socketpair(AF_UNIX, SOCK_STREAM, 0, sv)`, `SO_PEERCRED` на `sv[0]`, helper
  true для `getuid()`, false для `getuid()^1` (helper принимает fd и
  ожидаемый uid).

Прямой root-сценарий (подмена каталога сокета на симлинк с `sudo`) в ctest не
воспроизводится: закрывается удалением вызовов и live-проверкой на WSL/Linux
с `sudo`.

### Гейт и приёмка

Debug + `ctest -L tty`, `fs_policy_tty`; ASan в конце P1-блока. Live: обычный
elevated save на WSL проходит (peer/uid проверки не ломают sudo).

### Риски

- `SO_PEERCRED.uid == sock_owner` опирается на то, что родитель-сокет создан
  под uid вызывающего пользователя (его `mkdtemp`/сокет в 0700-каталоге);
  live-проверка на WSL с `sudo` подтверждает, что peer uid совпадает с
  владельцем сокета (sudo может менять real uid, поэтому `getuid()` не
  используется).
- `tty_file_elev_socket_verify` проверяет только последний каталог (mkdtemp
  под `/tmp` или `$XDG_RUNTIME_DIR`); промежуточные компоненты контролирует
  ОС/пользователь, для root это defense-in-depth, не граница.

### Оценка

M (≈0.5–1 дня).

---

## T2 — `fsync` каталога: честный NOT_DURABLE

### Изменения

1. `fsync_parent_dir` (`tty_file_io.c:99-116`) → `bool` + `out_errno`: открыть
   `dir` с `O_RDONLY|O_DIRECTORY|O_CLOEXEC`, проверить `fsync` и `close`;
   ошибка любого шага — false с errno. `dir` — каталог уже разрешённого
   `target` (после `resolve_write_target`).
2. Новый результат записи в `tty_file_io.h`:
   `typedef enum { TTY_FILE_WRITE_OK, TTY_FILE_WRITE_NOT_DURABLE,
   TTY_FILE_WRITE_FAILED } TtyFileWriteResult;` и
   `TtyFileWriteResult tty_file_write_atomic_ex(path, bytes, len, out_errno)`.
   Существующий `bool tty_file_write_atomic(...)` остаётся обёрткой
   (`== TTY_FILE_WRITE_OK`), чтобы не трогать десятки тестовых call site'ов;
   `tty_session.c` переходит на `_ex`. `tty_file_write_atomic_private` при
   ошибке dir-fsync возвращает false (аудит: «для `.tcr` — вернуть false»),
   errno — ошибка fsync.
3. `tty_session.h`: `TTY_SAVE_NOT_DURABLE` в `TtySaveResult`.
   `tty_session_save` (и новый `save_to` из T8): при
   `TTY_FILE_WRITE_NOT_DURABLE` — файл уже заменён rename'ом, поэтому
   обновить путь (для Save As), `s->disk` (stat/идентичность нового файла),
   `tty_session_note_path`, но **не** выставлять `saved_once`, **не** звать
   `brd_doc_mark_saved`, **не** вызывать `tty_recovery_drop`; вернуть
   `TTY_SAVE_NOT_DURABLE`, сообщение «Saved but directory sync failed; file
   may not be durable» (в стиле elevated NOT_DURABLE). Следующий Ctrl+S
   повторяет запись без «changed on disk».
4. `tty_keys.c` (`handle_confirm`, `save_flow`): `NOT_DURABLE` — не
   возобновлять confirm-цель (`save_resume=false`), dirty остаётся;
   `tty_prompt.c` `save_as_commit`: путь/опции нового файла остаются
   применёнными (файл записан), но confirm-цель не возобновляется.
5. Шов для тестов: `void tty_file_debug_set_dir_sync_fail(int err)` (0 =
   выключен) — `fsync_parent_dir` возвращает false с этим errno.

### Тесты

`test_tty_file_io.c`:
- `AtomicWriteDirSyncFailureIsNotDurable` — шов EIO: `_ex` →
  `TTY_FILE_WRITE_NOT_DURABLE`, `out_errno == EIO`, файл содержит новые байты,
  temp не остался;
- `PrivateWriteDirSyncFailureReturnsFalse` — `_private` false, файл обновлён;
- существующие тесты `tty_file_write_atomic` (bool) остаются зелёными.

`test_tty_app.c`:
- `SaveNotDurableKeepsDirtyAndRecovery` — правка, шов EIO, Ctrl+S: dirty
  остаётся, recovery-контейнер существует, сообщение про directory sync,
  цель на диске новая, `s.disk` обновлён; снять шов, Ctrl+S → `TTY_SAVE_OK`,
  clean, recovery удалён.
- `SaveAsNotDurableKeepsNewPath` — Save As в новый путь при шве: путь остаётся
  новым, dirty/recovery живы, повтор Ctrl+S коммитит.

### Гейт и приёмка

Debug + `ctest -L tty`; ASan в конце P1-блока. Live-check на WSL: каталог
0300 (без чтения) как цель сохранения → предупреждение, recovery на месте.

### Риски

- `fsync` каталога на некоторых ФС возвращает EINVAL (старые FS); по контракту
  это NOT_DURABLE, а не тихий успех — сообщение увидят, данные не потеряны.
- `tty_file_write_atomic` обёртка теперь возвращает false и при NOT_DURABLE
  (MRU/settings покажут ошибку «state: …»); это редкий путь и честнее лжи.

### Оценка

M (≈0.5–1 дня).

---

## T3 — один байтовый санитайзер для не-TUI вывода

### Изменения

1. Новый модуль `src/platform/tty/tty_diag.{c,h}` в `BRED4_TTY_SOURCES`
   (доступен `tty_main`, `tty_cli`, `tty_print`, `tty_recovery`, `tty_elevate`,
   `tty_term`):
   - `size_t tty_diag_sanitize(const uint8_t *in, size_t len, uint8_t *out,
     size_t cap)` — printable ASCII `0x20..0x7E` и валидные UTF-8 > U+009F
     проходят как есть; LF (`0x0A`) сохраняется (конец строки форматтера);
     C0/DEL, сырые C1 (`0x80..0x9F`), UTF-8 C1 (`C2 80..9F`), битый/overlong
     UTF-8 и суррогаты кодируются как `\xNN` (по байту); результат никогда не
     содержит C0 (кроме LF), DEL или C1.
   - `void tty_diag_printf(const char *fmt, ...)` и `_eprintf` — форматируют
     в буфер (malloc, растёт), прогоняют через `tty_diag_sanitize`, пишут в
     stdout/stderr; шов `void tty_diag_set_streams(FILE *out, FILE *err)` для
     тестов (NULL/вызов без шва = `stdout`/`stderr`).
2. Заменить прямые `fprintf(stdout/stderr, ...)` на `tty_diag_*`:
   `tty_main.c:23,32,38,44,55` (включая `app.msg` при init/load/enter и
   usage), `tty_cli.c:184,191,206,213,236,239,247,250`, `tty_print.c`
   (сообщения, попадающие в `msg`, уже печатаются через `tty_cli`/`tty_main`;
   отдельных `fprintf` там нет — проверить `rg fprintf src/platform/tty`),
   `tty_recovery.c:723-726`, `tty_elevate.c:1298,1303,1539`, `tty_app.c:30`
   (OOM-репорт). Статические строки тоже идут через санитайзер — единый путь.
3. `tty_main.c` при отказе `tty_app_enter_screen` печатает `app.msg` (P3-7
   закрывается здесь же, чтобы не оставить сырой stderr).

### Тесты

`test_print_tty.c` (плюс санитайзер-кейсы):
- `DiagSanitizeEscapesControls` — вход с ESC, BEL, CR, DEL, сырым `0x9B`,
  UTF-8 `C2 9B`, валидной кириллицей и LF: на выходе нет C0 кроме LF, DEL,
  C1; кириллица сохранена; ESC → `\x1b`;
- `CliErrorOutputIsSanitized` — `tty_diag_set_streams(tmp_out, tmp_err)`,
  `tty_cli_run` с несуществующим путём, содержащим `\x1b]52;c;eA==\x1b\\`:
  в err нет ESC/C1;
- `CliOutSuccessOutputIsSanitized` — временный файл + `--out <путь с ESC>`,
  успех: stdout санитизирован (путь без управляющих байт);
- `LpFailureOutputIsSanitized` — `tty_print_exec_set_backend` возвращает
  строку с ESC/C1: err/stdout санитизированы; вернуть backend NULL.
- Unit-кейсы на границы буфера `sanitize` (cap меньше входа — не пишет за
  предел).

### Гейт и приёмка

Debug + `ctest -L tty`; ASan в конце P1-блока. Smoke на WSL:
`br4 $'x\e]52;c;eA==\e\\' 2>&1 | od -c` — нет `033` в stderr.

### Риски

- Санитайзер может удлинить строку до 4×; `tty_diag_*` выделяет динамически,
  сообщения `app.msg`/`msg[256]` уже ограничены до форматирования.
- LF сохранён как разделитель; путь с LF напечатается в две строки, но без
  исполнения управляющих последовательностей.

### Оценка

M (≈0.5–1 дня).

---

## T4 — decoder: idle-flush только для одиночного ESC; split-invariance

### Изменения

1. `tty_decode.c:686-691`: `tty_decode_flush` резолвит **только**
   `seq_len == 1 && seq_esc && seq[0] == 0x1B` в `BRD_TTY_KEY_ESC` и сбрасывает
   состояние. При любом частичном состоянии (CSI, SS3, OSC, Alt-UTF-8,
   `utf8_hold`, `in_paste`) flush — no-op: состояние держится до следующего
   `tty_decode_feed`.
2. `tty_app.c:446-458` `app_idle_ms`: 16-мс poll нужен только для одиночного
   ESC (`dec.seq_len == 1 && dec.seq_esc`), а также `paste_pending`/`paste_on`/
   `find_hl_pending`/`tty_scan_pending`; частичная последовательность/idle
   ждёт обычные 120 мс (данные будят `poll` сами).
3. `tty_app.c:599-615`: на таймауте `tty_decode_flush` + `dispatch_popped` —
   без изменений вызова; если flush ничего не сделал, событий нет.
4. Переполнение `seq[64]` (P3-14, хвост длинной CSI): новое состояние
   `csi_drop` в `BrdTtyDecode` (рядом с `osc_skip`): при заполнении `seq`
   недополненной CSI — не `seq_reset` + парсинг хвоста как текста, а
   проглатывать байты до финального байта CSI (`0x40..0x7E`), затем сброс.
   `tty_decode_reset_input` чистит `csi_drop`. В `csi_param`
   (`tty_decode.c:144-167`) насыщать значение (`v > 0x0FFFFFFF ?` — кламп
   до `UINT32_MAX/10`), чтобы `ESC[4294967496~` не сворачивался в `200`
   (paste) и не давал отрицательных координат в `CSI 8;…t`.

### Тесты

`test_tty_decode.c`:
- `SplitWithPauseMatchesWholeFeed` — хелпер `rec_run_paused(bytes, cut)`:
  feed(prefix) → `tty_decode_flush` → feed(suffix) → flush; сравнить
  нормализованные события с целым входом. Гонять по всем позициям разреза
  для фикстур: `ESC[200~…ESC[201~`, `ESC]52;c;<b64>ESC\`, SS3, Alt+UTF-8,
  kitty CSI u, SGR-мышь, обычный текст. Позиция сразу после первого ESC
  исключается (принятый ESC-таймаут 16 мс, см. «Принятые решения»);
- `FlushKeepsPartialSequence` — feed `ESC [` → flush: событий нет; feed `A`
  → `KEY_UP` (не ESC+`[`+`A`); аналогично OSC/SS3/Alt-UTF-8;
- `LoneEscStillResolvesOnFlush` — существующий кейс остаётся;
- `LongCsiTailIsDropped` — `ESC [` + >64 цифр/байт + `~` + `a`: хвост не
  становится текстом, `a` доходит как текст; `CsiParamSaturates` —
  `ESC[4294967496~` не открывает paste и не даёт отрицательный resize.

`test_tty_app.c`:
- `IdleFlushHoldsPartialCsi` — fake ops отдаёт `ESC[` , `wait_rc=0` (iterate
  с flush), затем `200~`…; документ не получает `200~`; после `ESC[201~`
  вставка paste не происходит/происходит как положено; позиция после
  одиночного ESC по-прежнему даёт ESC-клавишу.

### Гейт и приёмка

Debug + `ctest -L tty`; ASan в конце P1-блока. Live/tmux — см. Needs live
check аудита (split на реальном ssh/tmux >16 мс) как необязательная сверка.

### Риски

- Разрез ровно после ESC и пауза >16 мс по-прежнему даёт ESC-клавишу —
  это определённый таймаут, а не регрессия; тест исключает эту позицию.
- Частичная последовательность без продолжения висит в состоянии до
  следующего ввода/сброса (suspend `reset_input` её чистит); память не растёт.

### Оценка

M (≈0.5–1 дня).

---

## T5 — терминал и сигналы: isatty/SIGPIPE, HUP во время кадра, режимы, termios

### Изменения

1. Новый модуль `src/platform/tty/tty_signal.{c,h}` в `BRED4_TTY_SOURCES`:
   общие `volatile sig_atomic_t` флаги quit/stop, установка через `sigaction`
   (SIGINT, SIGTERM, SIGHUP, SIGQUIT → quit; SIGTSTP → stop; SIGPIPE → ignore
   в редакторе), сохранение прежних disposition на время сессии и
   восстановление в `tty_app_close` (важно тестам); `sigaction`-ошибки
   возвращаются bool (init завершается ошибкой с сообщением). Геттеры
   `tty_signal_quit_pending()`/`stop_pending()`/`clear_*`; хелпер
   `tty_signal_reset_child()` (SIGINT/SIGQUIT/SIGTERM/SIGHUP/SIGTSTP/SIGPIPE/
   SIGCHLD → SIG_DFL) для детей; тестовый шов
   `tty_signal_debug_set_quit(bool)`.
   `tty_app.c` переводит `sig_quit_handler`/`sig_tstp_handler` на модуль.
2. P2-1: `tty_main.c` после разбора аргументов и до `tty_app_init` требует
   `isatty(STDIN_FILENO) && isatty(STDOUT_FILENO)` (иначе санитизированное
   сообщение и exit 1); `tty_app_init` игнорирует SIGPIPE (см. модуль);
   дочерние спавны `tty_clip_exec.c`/`tty_print_exec.c`/`tty_elevate.c`
   вызывают `tty_signal_reset_child()` в ребёнке перед `exec*` (у elevate
   частично уже есть — выровнять).
3. P2-2: в `tty_app_iterate` перед любым ранним возвратом по
   `a->quit || a->failed` (после `drain_and_dispatch` и после
   `tty_render_paint`): если грязный документ и (`a->failed` или
   `tty_signal_quit_pending()`), выполнить `tty_recovery_flush` (`SIGNAL` при
   флаге сигнала, `EOF` при отказе вывода без сигнала) до возврата; при
   `write_out` EPIPE/EIO (`a->failed`) — тот же flush. Обычный
   пользовательский quit (Esc/Esc, y/n сохранён/отброшен) не трогаем.
4. P3-5 (`tty_term.c:94-103`): в `term_wait_ms` сначала `POLLIN` (даже вместе
   с `POLLHUP`), затем `POLLHUP|POLLERR|POLLNVAL` → -1; `POLLERR` без HUP не
   крутит CPU-спин. `term_read_bytes`: `EINTR`/`EAGAIN` → 0, прочие ошибки →
   -1; `drain_and_dispatch` при `n < 0` ставит `failed/quit` (дальше flush по
   п.3), `n == 0` — как сейчас.
5. P3-1 (`tty_app.c:342-381`): `bracketed = true; dec.paste_bracketed = true`
   сразу после успешной записи `?2004h`; `leave_screen` шлёт `?2004l` при
   `bracketed`, `?1000;1002;1006l` и `?1049l` при `alt_entered`; частичный
   отказ входа не оставляет bracketed paste.
6. P3-2 (`tty_term.c:22-45`): `g_saved` сохраняется один раз
   (`g_saved_valid`); `term_raw_enter` после `tcsetattr` сверяет `tcgetattr`
   с ожидаемым raw-состоянием; `term_raw_leave` проверяет результат
   `tcsetattr` (повтор + сообщение через `tty_diag_eprintf`), `SIGWINCH`
   ставится/снимается через `sigaction` с сохранением прежней disposition.
7. P3-3: `SIGQUIT` ловится как quit; все установки — `sigaction` с проверкой
   ошибки; `SIGWINCH` не затирает прежний обработчик насовсем.
8. P3-7: `tty_main.c` при отказе `tty_app_enter_screen` печатает `app.msg`
   (см. T3).

### Тесты

`test_tty_app.c`:
- `PartialEnterLeavesBracketedOff` — FakeOps падает на 2-й/3-й записи
  (`write_ok` по счётчику вызовов): после `tty_app_enter_screen` false и
  `tty_app_leave_screen` в выводе есть `\x1b[?2004l` и `\x1b[?1049l`,
  `leave` вызван;
- `HupDuringPaintFlushesRecovery` — FakeOps: при `write` поднять `raise(SIGHUP)`
  и вернуть false; правка → `iterate`; recovery-контейнер существует,
  `a.quit`/`a.failed` true, документ не помечен saved;
- `ReadErrorFlushesRecovery` — FakeOps `read` возвращает -1; dirty → recovery
  записан, цикл выходит;
- `SigquitFlushesAndQuits` — `raise(SIGQUIT)` → recovery записан, `quit`;
- `SigpipeIgnoredAfterInit` — после `tty_app_init` `sigaction(SIGPIPE)` =
  SIG_IGN; в конце теста восстановить прежний handler;
- `WriteEpipeFlushesRecovery` — FakeOps write false без сигнала (эмуляция
  EPIPE при игнорируемом SIGPIPE) → recovery записан.

`test_tty_file_io.c`/`test_print_tty.c`: `tty_signal_reset_child` — fork-ребёнок
после вызова проверяет `sigaction` на SIGPIPE/SIGINT = SIG_DFL и `_exit(0)`
(без `exec`, герметично); `tty_exec_wait`/`clip`/`print` — см. T6.

### Гейт и приёмка

Debug + `ctest -L tty`; ASan в конце P2-блока. Live (WSL/tmux): закрытие
терминала (SIGHUP) с dirty-документом оставляет recovery; `br4 file | cat`
печатает отказ «requires a terminal» (до входа в alt-screen); suspend/resume
после sudo (use_pty) не оставляет raw.

### Риски

- `isatty(stdout)` отсекает `br4 file | pager`/`> log` — это требование
  контракта (полноэкранный редактор), но поведенческое изменение: печатать
  понятную причину.
- `term_read_bytes` теперь возвращает -1 на жёсткую ошибку; fake ops в старых
  тестах возвращают 0/число — контракт расширяется документально.
- Глобальные обработчики сигналов в тестах: модуль сохраняет/восстанавливает
  прежние действия по `tty_app_close`; новые тесты с `raise()` возвращают
  сигналы в исходное состояние.

### Оценка

M–L (≈1–1.5 дня).

---

## T6 — ограниченные и отменяемые ожидания; синхронные дети

### Изменения

1. P2-3 (`tty_elevate.c:864-1063`):
   - `real_run` всегда использует конечный таймаут `poll` (например 250 мс),
     даже при `pidfd`; общий дедлайн `TTY_ELEV_WAIT_MAX_MS` (10 мин, константа)
     и проверка `tty_signal_quit_pending()` на каждой итерации;
   - по дедлайну/сигналу — отмена: закрыть `cfd`/`lfd`, `kill(pid, SIGTERM)`,
     ограниченный reap (grace 2 с) → `SIGKILL` → ограниченный reap (2 с);
     результат `TTY_ELEV_RES_FAILED` с `errno = ETIMEDOUT`/`EINTR` (не
     `OK`); `tty_file_elev_socket_cleanup` вызывается всегда (родитель);
   - после `response_full` больше нет `waitpid(pid, ..., 0)`: ограниченный
     reap (3 с ожидания выхода, затем TERM→KILL с bounded wait); если процесс
     в D-state не подтверждает смерть — вернуть `TTY_ELEV_RES_UNKNOWN`, не
     блокируя UI (риск зомби до выхода процесса — задокументировать);
   - `SIGINT`/`SIGQUIT` при ожидании остаются ignored (Ctrl+C идёт sudo), а
     `SIGTERM`/`SIGHUP` поднимают общий флаг `tty_signal` и отменяют ожидание.
2. P3-12 (`tty_elevate.c:1238-1279`): `child_read_answer` — убрать гонку
   «проверка флага → `poll(-1)`»: использовать `ppoll` с маской, разблокирующей
   обрабатываемые сигналы только внутри ожидания (Linux-ветка), после
   `EINTR`/`ppoll` проверять `g_child_cancel`; либо self-pipe. Конечного
   таймаута для ожидания ответа пользователя нет (промпт интерактивный), но
   отмена сигналом и закрытие сокета родителем её прерывают.
3. P2-4 (`tty_file_io.c:640-718`, `tty_session.c:906,926,1020,1487,1628`,
   `tty_main.c:78`):
   - `lock_dir` → неблокирующий цикл `flock(LOCK_EX|LOCK_NB)` с коротким
     backoff (10 мс) и дедлайном `TTY_FILE_LOCK_WAIT_MS` (по умолчанию 1000 мс,
     монотонные часы); таймаут — false, вызывающие уже показывают
     «lock unavailable» и пропускают коммит;
   - `tty_file_lock_acquire_timeout(dir, lock, ms)` для тестов; `lock_path`
     с `wait=true` тоже с пределом (по умолчанию тот же бюджет);
   - `tty_session_commit_exit` в `tty_main.c` переносится **после**
     `tty_app_leave_screen(&app)` (терминал уже восстановлен), но до
     `tty_app_close`.
4. P3-4 (`tty_exec.c:30-43`, `tty_print_exec.c:39-88`,
   `tty_clip_exec.c:99-264`, `tty_app.c:419-441`):
   - `tty_exec_wait` проверяет `tty_signal_quit_pending()`/`stop_pending()` в
     цикле (и на EINTR), возвращает false при отмене; `run_fork`/clip/print
     циклы делают то же, при отмене убивают группу и ограниченно ждут;
   - дети получают `tty_signal_reset_child()` перед `execvp` (сброс
     унаследованного SIG_IGN);
   - `drain_and_dispatch`/`dispatch_popped` прекращают разбор очереди, если
     поднят quit-флаг (typeahead не превращается в правки).

### Тесты

- `test_tty_elevate.c` (Linux): `ReapBoundedKillsTermIgnoringChild` — fork
  ребёнка, игнорирующего SIGTERM и спящего; `tty_elevate_debug_reap(pid,
  timeout_ms, &status)` (новый шов рядом с `tty_elevate_*` или внутренняя
  функция с тестовым объявлением) возвращает за < ~timeout+grace, ребёнок
  мёртв (`kill(pid,0)`/`waitpid`), без зависания; `ReapBoundedReturnsChildExit`
  — ребёнок `_exit(7)` до дедлайна.
- `test_tty_file_io.c`: `LockAcquireTimesOutWhenHeld` — держать `state.lock`
  отдельным fd, `tty_file_lock_acquire_timeout(dir, &lock, 20)` → false;
  после release → true; `LockPathWaitIsBounded` — то же для `lock_path`.
- `test_tty_app.c`/`test_print_tty.c`: `SyncExecAbortsOnQuitFlag` — через
  `tty_signal_debug_set_quit(true)` `tty_exec_wait` на спящем forked-ребёнке
  возвращает false (< дедлайн), ребёнок убит; `ChildResetsSignals` — см. T5;
  `TypeaheadNotDispatchedAfterQuit` — поднять флаг во время `iterate` с
  несколькими чанками, правки после флага не применены.
- `tty_app` тест отмены elevate-родителя остаётся live (sudo); bounded reap
  и таймаут poll закрыты helper'ом.

### Гейт и приёмка

Debug + `ctest -L tty` (ASan — в конце P2-блока). Live WSL: `sudo` с
неверным паролем/зависшим промптом отменяется Ctrl+C/закрытием терминала;
`kill -TERM` во время elevated prompt завершает br4 без вечного ожидания.

### Риски

- 10-минутный предел на sudo-промпт: длинный ввод пароля может не уложиться;
  при необходимости константа меняется/делается env-override в debug.
- Bounded reap после `response_full` может убить ребёнка, который уже записал
  файл и завис перед выходом; результат — `UNKNOWN` (родитель не считает
  сохранение успешным) — безопасная сторона.
- `tty_signal_quit_pending()` в `tty_exec_wait` делает синхронные дети
  прерываемыми; родитель обязан корректно убить pgid (у print/clip уже
  `setpgid`, проверить все ветки).

### Оценка

M (≈1 день).

---

## T7 — файловое чтение, атомарная запись и recovery-файлы

### Изменения

1. P2-5 (`tty_file_io.c:46-50`, `:311-333`):
   - `tty_file_read_bytes`: `open(path, O_RDONLY|O_CLOEXEC|O_NONBLOCK)`;
     `fstat`; отвергать `!S_ISREG` (`EISDIR` для каталога, иначе `EINVAL`);
     FIFO не блокирует (O_NONBLOCK), каталог/устройство отвергаются до
     `malloc`/чтения;
   - `read_open_regular`: добавить `O_NONBLOCK` (для regular файлов
     игнорируется), `fstat` уже есть; `S_ISREG` уже проверяется.
2. P2-6 (`tty_file_io.c:75-90`, `:360-390`, `:389-418`;
   `tty_recovery.c:139-160`, `:303-330`):
   - короткое чтение (`n == 0` при `got < len`) в `read_bytes`/`read_limited`
     и `read_prefix` (got < want) → ошибка `EIO` (не частичный документ);
   - `tty_recovery_load` передаёт в `parse_header` фактически прочитанный
     `len` как размер файла (не `st.size`); `parse_header` дополнительно
     отвергает `snapshot_len > len - header_size` для полного чтения;
     `tty_recovery_peek` по-прежнему использует `st.size` (читает только
     префикс, тело не разбирает);
   - тестовый шов `void tty_file_debug_set_read_cap(size_t bytes)` (0 = выкл):
     цикл чтения останавливается как при EOF после N байт.
3. P2-7 (`tty_file_io.c:231-251`, `:272-304`): флаг `created` (или
   `tmp[0]=0` при `fd<0`); `unlink(tmp)` только если `mkstemp` succeeded.
   Шов `void tty_file_debug_set_mkstemp_fail(int err)`.
4. P3-9 (`tty_file_io.c:203-213`, `:249`): после записи temp и до rename
   скопировать метаданные цели best-effort: `fchmod` уже есть; `fchown` к
   uid/gid цели, если отличается (ошибка игнорируется); xattr цели на temp
   (`flistxattr`/`fgetxattr`/`fsetxattr`; на macOS — те же имена с её
   сигнатурами, `#if defined(__APPLE__)`; ошибки `ENOTSUP`/`EACCES`/`EPERM`
   игнорируются). Всё до финального `fsync(fd)`. Обновить контракт
   `tty_file_io.h:27-31`: владелец/xattr сохраняются best-effort, жёсткие
   ссылки при atomic replace разрываются (другие имена остаются на старом
   inode) — явно задокументировать.
5. P3-10 (`tty_recovery.c:609-620`): `tty_recovery_drop` не теряет ошибки:
   при неудаче `remove`/`retire` оставить `rec_dirty`/pending-drop и
   повторить в `tty_recovery_tick` на следующем тике; одно уведомление при
   первой неудаче (или молча до успеха); на `tty_recovery_end` не считаем
   dropped, если не удалось (контейнер остаётся — пользователь увидит).
   Тест: шов отказа `remove` (или `chmod` каталога, если не root) →
   контейнер жив после drop, после снятия отказа тик его удаляет.
6. P3-11 (`tty_file_io.c:617-633`, `tty_recovery.c:461-524`):
   - `tty_file_make_dirs(path, 0700)`: после `mkdir`/`EEXIST` проверять
     финальный компонент `lstat`/`open(O_DIRECTORY|O_NOFOLLOW)` → `S_ISDIR`
     (не симлинк), `st_uid == geteuid()`, `(st_mode & 0777) == 0700`;
     существующий каталог не chmod'им — при несоответствии возвращаем false
     (recovery выключается, `tty_recovery_begin` показывает notice
     `recovery disabled: private directory required`). Для `0755` (конфиг)
     достаточно `S_ISDIR`; промежуточные родители — как сейчас;
   - `tty_recovery_scan`/`cleanup`: работать только с именами вида
     `rec-<digits>-<digits>[-<digits>].tcr` и производными
     (`.tcr.bad/.tcr.done/.tcr.lock/.tcr.tmp.*`); `recovery.lock` (см. T8) —
     служебный, не трогать; чужие `.tcr`, `*.done`, `*.lock`, `*.tmp.*` не
     удалять. Обновить тесты, использующие `x.tcr.tmp.ABC`/`rec-gone` и
     т.п., на канонические имена.

### Тесты

`test_tty_file_io.c`:
- `FifoAndDirectoryRejected` — `mkfifo` (без writer) и каталог:
  `tty_file_read_bytes` возвращает false быстро (`EINVAL`/`EISDIR`), не
  блокируется; `read_limited` на FIFO — false;
- `ShortReadIsError` — файл 10 байт, шов read cap 5 → `read_bytes` false,
  `out_errno == EIO`; `read_limited` — то же;
- `MkstempFailureKeepsTemplateFile` — в каталоге файл
  `<target>.tmp.XXXXXX`, шов mkstemp EEXIST → вызов false, файл-шаблон цел;
- `AtomicWritePreservesXattr` (поддержка xattr — как в `XattrCopyWhenSupported`):
  `user.test` на цели сохраняется после `tty_file_write_atomic`; при отказе
  xattr-API сохраняется поведение без падения (best-effort);
- `PrivateWriteUsesCreatedFlag` — аналогично для `_private` (через mkstemp
  fail).
- `FifoRejectedByReadPrefix/limited` — при необходимости.

`test_tty_recovery.c`:
- `LoadRejectsTruncatedBodyWithoutReadingGarbage` — валидный контейнер, шов
  read cap = header+2: `tty_recovery_load` возвращает IO/INVALID и не читает
  неинициализированное; ASan чист;
- `DropFailureRetriesOnTick` — шов/права; контейнер остаётся после неудачного
  drop и исчезает на следующем тике;
- `CleanupIgnoresForeignNames` — файлы `foo.tcr.tmp.1`, `bar.done`,
  `baz.lock`, `other.tcr` в каталоге остаются; канонические `rec-1-2.tcr.tmp.X`
  старше 24 ч и `.done` удаляются;
- `MakeDirsRejectsSymlinkAndNonPrivateMode` — symlink-каталог → false;
  существующий каталог 0755 → `make_dirs(0700)` false и mode остаётся 0755
  (не chmod'им); отсутствующий каталог создаётся с 0700.

### Гейт и приёмка

Debug + `ctest -L tty`; ASan в конце P2-блока. Live WSL: `mkfifo /tmp/p;
br4 /tmp/p` сразу показывает ошибку, не зависает; `br4` на файле с
hardlink — документ сохраняется, второе имя остаётся старым (ожидаемо,
задокументировано).

### Риски

- `O_NONBLOCK` на macOS/прочих POSIX для regular — безопасен по POSIX;
  для `/proc` на Linux `open(O_RDONLY|O_NONBLOCK)` работает так же (файлы
  нулевого размера остаются пустыми — как и раньше).
- Копирование xattr на macOS требует отдельных сигнатур в `#if`; при
  отсутствии поддержки — no-op с сохранением прежнего поведения.
- `tty_file_make_dirs` с проверкой владельца ломает сценарий, где recovery
  каталог принадлежит другому uid (осознанный fail-closed: recovery
  отключается).

### Оценка

L (≈1.5–2 дня).

---

## T8 — Save As без преждевременной мутации; recovery-локи без TOCTOU

### Изменения

1. P2-8 (`tty_prompt.c:897-921`, `tty_session.c:558-620`, `:631-776`,
   `:650-660`, `tty_recovery.c:592-607`):
   - сессия меняет `path/encoding/bom/eol_policy` только после успешной
     записи. Новый `TtySaveResult tty_session_save_to(BrdTtyApp *a,
     const char *path, BrdEncoding enc, bool bom, BrdEol eol, bool resume)`
     (или внутренний helper): сериализует с переданными опциями, пишет в
     `path`, на `OK`/`NOT_DURABLE` применяет путь/опции/диск (см. T2), на
     `NEED_ELEVATE` заполняет pending-поля `TtyElevPending`
     (`pending_path/enc/bom/eol`, `apply_language/resume`) и `elev.requested/
     canonical`; `TtySession` не трогает;
   - `TtyElevPending` хранит pending-путь/опции вместо rollback
     (`restore_save_as`, `old_*` убираются); `tty_session_elevate_answer`
     сериализует с pending-опциями, на успехе применяет pending-путь/опции
     и вызывает `session_saved_commit`; на отказе ничего восстанавливать не
     нужно — сессия всё ещё на старом пути; `elevate_restore_save_as`
     удаляется;
   - `save_as_commit` в `tty_prompt.c` вызывает `tty_session_save_to` и
     `tty_minibuf_close`; при `NEED_ELEVATE` входит в elevate; при
     `OK`/`NOT_DURABLE` — `apply_language` (для OK) и resume;
   - recovery `rec_fill_header` всегда видит последний зафиксированный
     путь/опции/baseline; периодический тик/сигнал во время диалога elevation
     больше не пишет контейнер с новым путём и старым baseline.
   - `tty_session_save` для текущего пути — тонкая обёртка над `save_to` с
     текущими полями.
2. P2-9 (`tty_recovery.c:201-247`, `:365-378`, `:461-535`, `:819-916`):
   - новый служебный лок каталога `<dir>/recovery.lock` (0600, создаётся и
     не удаляется); `claim` и `cleanup` берут его (bounded, через T6-лок с
     малым бюджетом) на критические секции: проверка имени/создание
     `.tcr.lock`+flock NB; удаление orphan-локов, quarantine/retire;
   - `tty_recovery_release` больше **не** удаляет `.tcr.lock` (только
     `flock(LOCK_UN)`+close); удаление orphan-локов — только cleanup под
     dir-локом; `container_is_live` остаётся NB-пробой (held → жив, free →
     мёртв; файл контейнера при живом владельце всегда имеет свой `.lock`);
   - `cleanup` не retire'ит INVALID/UNSUPPORTED контейнер, если
     `container_is_live(path)` (закрывает и старый бинарник рядом с живой
     сессией новой версии); retire под dir-локом;
   - `rec_source_release` не удаляет lock-файл (только release); `claim_source`
     создаёт/держит `.tcr.lock` как раньше (лок файла — под dir-локом или
     после проверки? открыть/флокнуть; удаление делает cleanup).
   - `tty_recovery_claim_source` и restore/delete пути: после удаления
     контейнера lock-файл остаётся свободным; cleanup его уберёт (или
     `release` оставляет, как выше).

### Тесты

`test_tty_app.c`:
- `ElevateSaveAsKeepsCommittedPathUntilConfirm` — заменить/обновить
  `ElevateSaveAsRollsBackPathOnCancel`: во время подтверждения
  `a.sess.path` равен старому каноническому, `tty_recovery_flush` пишет
  header со старым путём/baseline; cancel — старый путь/опции; confirm —
  новый путь/опции, clean;
- `SaveAsFailureKeepsPathAndOptions` — запись в недоступный путь (или шов
  ошибки) не меняет `sess.path/encoding/bom/eol`, recovery остаётся старым;
- `RecoveryWhileElevationPendingUsesOldHeader` — dirty, Save As в защищённый
  путь (FakeElev), принудительный flush recovery до ответа → header path ==
  старый, baseline == старый.

`test_tty_recovery.c`:
- `LiveUnsupportedContainerNotRetired` — claim + запись файла с чужим
  version под `claim.path` (или свой контейнер с version 2) при удерживаемом
  lock: cleanup не переименовывает в `.unsupported`; после release/cleanup
  (lock свободен) — retire работает;
- `ReleaseKeepsLockFileForCleanup` — после `tty_recovery_release` `.tcr.lock`
  существует; cleanup удаляет его как orphan; `claim` другого имени не
  страдает;
- `ClaimCleanupDoNotUnlinkFreshLock` — существующие `ClaimSourceRejectsLiveOwner`,
  `CleanupSweepsOrphanLocks`, `CleanupKeepsLiveLockWithoutContainer`,
  `ScanSkipsLiveAndOrders` обновить под новую семантику release/имён (см. T7).

### Гейт и приёмка

Debug + `ctest -L tty`; ASan в конце P2-блока. Live WSL: два `br4` с
разными dirty-документами одновременно; recovery-список видит оба; закрытие
одного не делает контейнер другого «мёртвым».

### Риски

- `recovery.lock` — новая зависимость всех recovery-операций на быстрый
  `flock`; бюджет T6-лока ограничен, при недоступности cleanup пропускается,
  не блокируя старт.
- Старые контейнеры без `.lock`-файла рядом: `container_is_live` вернёт
  «мёртв» (как и раньше); несовместимость не ломает чтение, cleanup
  quarantine'ит битые как обычно.
- `tty_recovery_release` больше не освобождает имя-лок; накопление orphan
  `.lock` до следующего cleanup (он вызывается на старте) — приемлемо.

### Оценка

M–L (≈1–1.5 дня).

---

## T9 — elevated save: xattr сверяется по обновлённому списку temp

### Изменения

`tty_file_io.c:1410-1447`: после удаления лишних xattr с temp перечитать
список имён (`xattr_list_alloc(temp_fd, &tnames, &tlen, &tsup, ...)`,
освободив старый) и сравнивать `xattr_names_equal_sets(bnames, blen, tnames,
tlen)` с обновлённым; значения сверять по обновлённому списку. Вынести
копирование xattr в helper, доступный тесту (например
`tty_file_elev_copy_xattrs(int base_fd, int temp_fd, uint32_t *out_errno)` в
`tty_file_io.h` под секцией elevated primitives / test seam), чтобы
инъектировать лишний xattr на temp.

### Тесты

`test_tty_elevate.c` (как `XattrCopyWhenSupported`, под `#if __linux__` или
поддержкой xattr):
- `XattrCopyRemovesExtraAndMatches` — base с `user.base`, temp с `user.base`
  и `user.extra`: helper удаляет `user.extra` и возвращает true (старый код
  возвращал false из-за устаревшего `tnames`); повторный `listxattr(temp)`
  равен base;
- существующий `XattrCopyWhenSupported` остаётся.

### Гейт и приёмка

Debug + `ctest -L tty` (ASan в конце прохода). Live не требуется (EIO
fail-closed до фикса, после — успех на каталогах с default ACL/SELinux).

### Оценка

S (≈0.25 дня).

---

## T10 — декодер/ключи: C1/DCS, CRLF, NUL, строгий UTF-8 в CONFIRM

### Изменения

1. P2-12 (`tty_decode.c:548-561`, `:656-682`):
   - на верхнем уровне до UTF-8-ветки распознавать C1: `0x9B` = CSI
     (эквивалент `ESC [`), `0x9D` = OSC (эквивалент `ESC ]`, канонически
     seed `ESC ]` в `osc_buf`), `0x90` DCS / `0x98` SOS / `0x9E` PM / `0x9F`
     APC — войти в `str_skip` (проглатывать до `ST`: `ESC \`, `0x9C`, или
     BEL для совместимости); прочие C1 (`0x80..0x9F`) и stray `0x9C`
     игнорировать, не отдавать текстом;
   - UTF-8-форму C1 (`C2 80..9F`) обрабатывать так же (декодировать как C1
     контрол, не как текст);
   - 7-битные `ESC P`/`ESC X`/`ESC ^`/`ESC _` в `seq_esc` — до Alt-ветки:
     войти в `str_skip`; `ESC \` завершает OSC/str_skip; `str_skip` уже
     переживает разрез по feed;
   - `tty_decode_reset_input` чистит `str_skip`;
   - терминатор `0x9C` в состоянии OSC завершает `osc_emit`.
2. P3-6 (`tty_decode.c:630-633`): флаг `prev_cr` в декодере: `\r` → ENTER +
   `prev_cr=true`; `\n` при `prev_cr` → пропустить (один ENTER на CRLF),
   иначе ENTER; любой другой обработанный байт (включая начало/конец
   последовательности) сбрасывает `prev_cr`; состояние переживает границу
   feed. Внутри paste не применяется (paste raw).
3. P3-15 (`tty_decode.c:645-652`): порядок веток: `c == 0x00` проверять до
   `c <= 0x1A`, чтобы NUL давал задуманный `TEXT ' ' + MOD_CTRL` (не
   Ctrl+`` ` ``); ветка `c == 0` перестаёт быть мёртвой.
4. P3-16 (`tty_keys.c:130-147`): `tty_ev_first_cp` — строгий UTF-8 декодер:
   проверять continuation (`(b & 0xC0) == 0x80`), overlong, суррогаты,
   `> 0x10FFFF`, достаточность длины; невалидная последовательность → 0
   (не матчится `y`/`n`). Для `CONFIRM` (и остальных call sites) это
   сохранение поведения «мусор не подтверждает».

### Тесты

`test_tty_decode.c`:
- `C1CsiOscAndDcsConsumed` — raw `0x9B 41` → KEY_UP; raw `0x9D 52;...0x9C`
  → EV_OSC52 (или ровно один owning-event, payload не текст); `ESC P 1$r
  ESC \` и `0x90 ... 0x9C`, `ESC _ ... ESC \`, `ESC ^ ...` — ноль событий
  текста; `a` после терминатора → TEXT `a`; вложенные ESC/OSC в payload не
  эмитятся;
- `Utf8C1ControlsConsumed` — `C2 9B 41` ведёт себя как CSI (не текст);
- `CrLfSingleEnter` — `"\r\n"` → один ENTER; `"\r\n\r\n"` → два; разрез
  между `\r` и `\n` по feed; `"\rX"` → ENTER + текст `X`;
- `NulIsCtrlSpace` — байты `{'a', 0, 'b'}` с явной длиной: NUL даёт TEXT ` `
  с MOD_CTRL, не `` ` ``; следующий текст цел.

`test_tty_app.c`:
- `ConfirmRejectsOverlongUtf8` — `TTY_MODE_CONFIRM` (quit/replace), подать
  `\xC1\xB9` (overlong `y`) → ответ не принят, режим остался CONFIRM; валидный
  `y` работает.

### Гейт и приёмка

Debug + `ctest -L tty` (ASan — в конце прохода). Live: tmux/probe_keys —
C1/DCS-ответы не печатают payload в документ (по возможности).

### Риски

- Терминал в UTF-8 может никогда не слать raw C1, но потребление безопасно;
  главное — не принять байты `C2 80..9F` за печатаемый U+0080..U+009F.
- `prev_cr` должен сбрасываться в том числе при переходах в paste/sequence,
  иначе «`\r` в конце текста, `\n` в начале следующего feed» склеится —
  это желаемое CRLF-поведение; проверить тестом с последовательностью между
  ними.

### Оценка

M (≈0.5–1 дня).

---

## T11 — paste/OSC 52/примитив вывода

### Изменения

1. P2-11 (`tty_clip.c:102-128`, `tty_app.c:96-114`):
   - константа `TTY_CLIP_OSC52_MAX_BYTES` (256 KiB сырого выделения) и helper
     `bool tty_clip_osc52_publish_ok(size_t len)`; тестовый шов
     `tty_clip_debug_set_osc52_max(size_t)` (0 = default);
   - `clip_publish`: при `len > max` не звать `tty_clip_osc52_encode`
     (в терминал не пишется гигантский OSC); всё равно вызвать
     `tty_clip_exec_write`; если OSC пропущен и exec не сработал — notice
     «clipboard: selection too large for the terminal» (внутренний store уже
     обновлён); если OSC отправлен и exec не сработал — поведение как сейчас
     (терминал мог принять).
2. P2-13 (`tty_keys.c:229-251`, `:1231-1257`; `tty_app.c:584-590`;
   `tty_prompt.c:116-123`, `tty_prompt.c` minibuf begin):
   - в `BrdTtyApp`: `uint32_t mb_gen` (инкремент в `tty_minibuf_begin` и
     `tty_minibuf_close`), `TtyMode paste_target_mode`, `int
     paste_target_pane`, `uint32_t paste_target_gen`, `const BrdDoc
     *paste_target_doc`;
   - `start_paste` запоминает цель (режим, pane, `mb_gen`, doc); перед
     доставкой в `tty_app_iterate` (таймаут) и в обработчике `EV_OSC52`
     проверять `paste_target_alive(a)`: `a->mode == target_mode`,
     `a->pane == target_pane`, при PROMPT — `a->mb_gen == target_gen`, doc
     не сменился; при несовпадении — сбросить `paste_pending`/`paste_plain`
     и не вставлять (текст ответа всё равно положить в store — он получен);
   - `tty_minibuf_close`/смена режима (в т.ч. `tty_app_suspend`) чистят
     `paste_pending`, если цель умерла;
   - `tty_keys_paste_via_exec` при таймауте вызывать только при живой цели.
3. P2-14 (`tty_decode.c`, `tty_decode.h`, `tty_app.c:446-458`,
   `:584-615`, `tty_keys.c:1125-1171`):
   - новый `void tty_decode_paste_expire(BrdTtyDecode *d)`: если `in_paste`,
     выдать `paste_hold` как `EV_PASTE`, `in_paste=false`,
     `paste_hold_len=0`, `EV_PASTE_END`; вызывать из app по idle-таймауту
     `TTY_PASTE_IDLE_US` (2 с);
   - в `BrdTtyApp` `uint64_t paste_last_us`, обновлять при обработке
     `EV_PASTE_BEGIN`/`EV_PASTE`; в `tty_app_iterate` после `drain_and_dispatch`
     (и перед ожиданием): если `dec.in_paste && now_us - paste_last_us >=
     TTY_PASTE_IDLE_US` → `tty_decode_paste_expire`, `dispatch_popped` (придёт
     `PASTE_END` → `paste_end` отдаст накопленное); `app_idle_ms` при
     `paste_on` возвращает оставшийся idle-интервал (не более
     `TTY_IDLE_SLOW_MS`, минимум 1);
   - `paste_chunk` при `!a->paste_on` сразу return (после cap/OOM не спамит
     сообщением и не realloc'ит); `paste_end`/`tty_app_suspend` чистят
     `paste_len`/`paste_on`; `tty_decode_reset_input` уже чистит `in_paste`.
4. P3-8 (`tty_render.c:705-714`): `tty_render_text_out` проверяет каждый cp
   через `tty_paint_cp_safe` и заменяет небезопасные на `'?'` (или caret-
   нотацию); `cell_put` больше не получает C0/DEL/C1, Debug `paint_check` не
   абортит.

### Тесты

`test_tty_clip.c`:
- `Osc52PublishSizeLimit` — `tty_clip_osc52_publish_ok(0/..., max)` границы;
  `tty_clip_debug_set_osc52_max(8)` → 8 байт ok, 9 нет.

`test_tty_app.c`:
- `LargeCopySkipsOsc52` — шов max=4, fake clip exec write запоминает вызов;
  выделение 10 байт + Ctrl+C: в выводе нет `\x1b]52;c;<b64>` (кроме возможного
  query), fake exec получил 10 байт; сообщение при отказе exec;
- `PastePendingDroppedAfterPromptCloses` — Ctrl+V в PROMPT (store пуст,
  OSC52 query отправлен), Esc закрывает prompt, часы +300 мс: паст в
  документ не вставлен; поздний `EV_OSC52` с текстом: store обновлён, в
  документ/новый prompt не вставлено;
- `PastePendingDroppedWhenPromptReopens` — Ctrl+V в prompt, закрыть и
  открыть другой prompt (mb_gen изменился), ответ приходит → в поле не
  вставлено;
- `PastePendingDroppedOnPaneOrDocChange` — Ctrl+V в документе, сменить
  панель/F6 или Reload до ответа → не вставлено;
- `UnterminatedPasteFinalizesOnIdle` — `ESC[200~abcdef` без closer, advance
  `now_us` > 2 с, step → документ содержит `abcdef`, `dec.in_paste` false,
  следующий `X` — обычная правка; с задержкой < 2 с paste ещё открыт;
- `PasteChunkAfterCapIgnored` — после `paste_on=false` (искусственно
  выставить) чанки не меняют буфер/не копят сообщения (по возможности через
  прямой вызов или шов);
- `RenderTextOutRejectsControls` — `tty_render_text_out` со строкой с
  `\x01`/DEL/`\x9b`: клетки содержат `?`/безопасные cp, аборта нет.

### Гейт и приёмка

Debug + `ctest -L tty`; ASan и итоговый полный tty-прогон. Live tmux:
большой Ctrl+C не вешает сессию; незакрытая `200~` (эмуляция через
`send-keys -H 1b 5b 32 30 30 7e …` без closer) через 2 с возвращает обычный
ввод (документ получает текст paste).

### Риски

- 256 KiB на OSC 52 — продуктивный порог: слишком низкий лишит OSC 52 на
  средних выделениях, слишком высокий оставит блокировку на медленном pty;
  значение в одном месте, тест на границе.
- Таймаут 2 с для незакрытой paste может разрезать очень медленную
  (ssh/tmux) легитимную вставку, если пауза между чанками превысит 2 с;
  это осознанный размен против зависания, порог константой.
- `paste_target_doc` — сравнение указателя: после `close`/новый `BrdDoc`
  возможен тот же адрес; дополнительно сравнивать `doc_id`/`content_version`
  или генерировать счётчик документа при install (уточнить при реализации).

### Оценка

M (≈1 день).

---

## Принятые решения (согласовано 2026-12-25)

1. **NOT_DURABLE для документа (P1-2/T2).** После успешного rename, но ошибке
   `fsync` каталога — обновить путь и `s->disk` (файл на диске новый), но
   **не** помечать документ saved (`saved_once`, `brd_doc_mark_saved` не
   трогать), оставить dirty и recovery-контейнер, показать предупреждение
   `Saved but directory sync failed; file may not be durable`; повторный
   Ctrl+S пишет снова. `.tcr` и конфиги трактуют ошибку dir-fsync как обычный
   отказ (retry/сообщение).
2. **Пауза >16 мс сразу после первого ESC (P1-4/T4).** Принято как
   определённый ESC-таймаут: 16 мс оставляем; такой разрез резолвится как
   одиночный ESC; split-тест исключает ровно эту позицию, все остальные
   разрезы внутри CSI/OSC/SS3/Alt-UTF-8 обязаны совпадать с целым feed.
3. **Кап OSC 52 (P2-11/T11).** 256 КиБ сырого выделения (≈340 КиБ base64);
   выше — OSC 52 не отправляется, вызывается exec-бэкенд (`xclip`/`pbcopy`),
   внутренний store обновлён; если и exec недоступен — notice. Порог —
   константа `TTY_CLIP_OSC52_MAX_BYTES`.
4. **Незакрытая bracketed paste (P2-14/T11).** Idle **2 с** без байт paste →
   финализировать накопленное как вставку (`PASTE_END`), хвост `paste_hold`
   отдать как содержимое; обычный ввод восстанавливается. `paste_chunk` после
   `paste_on=false` игнорируется.
5. **Метаданные при обычном atomic save (P3-9/T7).** Best-effort `fchown` к
   uid/gid цели (если отличается) + копирование xattr/ACL цели (Linux и
   macOS-ветка); ошибки `ENOTSUP`/`EACCES`/`EPERM` игнорируются, сохранение
   не падает; mode — как сейчас; жёсткие ссылки остаются разорванными и это
   документируется в `tty_file_io.h`.
6. **Recovery-каталог и имена (P3-11/T7).** Финальный каталог — настоящий
   каталог (не симлинк), владелец euid, mode ровно 0700; существующий каталог
   не chmod'им — при несоответствии recovery выключается с notice
   `recovery disabled: private directory required`; cleanup/scan трогают
   только `rec-<pid>-<unix>[-<n>].tcr*` и служебный `recovery.lock`.
   `BRED4_RECOVERY_DIR` подчиняется тем же правилам (тестовые mkdtemp 0700
   подходят); тесты переводятся на канонические имена.
7. **Предел ожидания elevated-родителя (P2-3/T6).** Тик `poll` 250 мс, общий
   дедлайн 10 минут, отмена по `SIGTERM`/`SIGHUP`; при отмене/дедлайне —
   закрыть сокет, `SIGTERM` группе ребёнка, grace 2 с, `SIGKILL`, bounded reap
   2 с; результат `TTY_ELEV_RES_FAILED` (`errno = EINTR`/`ETIMEDOUT`) с
   сообщениями cancel/timeout. После `response_full` — bounded reap 3 с,
   затем TERM→KILL; не вышел — `TTY_ELEV_RES_UNKNOWN`.

## Общие критерии готовности

- Ни один P1/P2-сценарий аудита не воспроизводится по коду; на каждый есть
  regression-тест или явно указанный live-пункт.
- `ctest -L tty` зелёный в WSL Debug и ASan после P1-блока, P2-блока и в
  конце; `fs_policy_tty` зелёный после каждого среза.
- `test_hermetic` зелёный: новые тесты без реального tty, фокуса, `Sleep` и
  реальных часов; `fork`-тесты герметичны (без `exec`), `raise()`-тесты
  восстанавливают обработчики.
- `src/core/**` не изменён; новые файлы добавлены в CMake; policy-списки
  `check_fs_policy_tty.cmake` обновлены.
- Контракты в заголовках обновлены: `tty_file_io.h` (dir fsync, NOT_DURABLE,
  метаданные/hardlink), `tty_decode.h` (flush, C1/DCS, paste expire),
  `tty_session.h` (`TTY_SAVE_NOT_DURABLE`, Save As pending),
  `tty_recovery.h` (локи/живость), `tty_diag.h`/`tty_signal.h` — новые.
- В `memo/log-windows.md` — запись на блок P1 и на завершение остальных
  срезов; при изменении фактов — `memo/facts-common.md` (TTY-инварианты).

## Что не входит

- Приёмка самого skill `tty-audit` на коммите 2026-11-23 (recall/precision/
  repeatability) — отдельный проход по решению автора.
- Live-check пункты E3 (macOS `poll` на stdin, реальные ssh/tmux-разрывы,
  OSC 52 через tmux, sudo `use_pty`, внешние SIGTERM во время `flock`) — вне
  герметичного набора; часть закрывается попутно на стенде, остальное
  остаётся в отчёте аудита.
- Win32/mac-GUI слои и `src/core/**`; релизные скрипты/подписи.
- Изменение поведения суффиксных версий апдейтера (закрыто отдельно).
