# TTY: recovery (TCR4 v1)

Дата: 2026-12-16. База: `main` после E9/handoff `handoff-2026-12-16-001333.md`.
Статус: **РЕАЛИЗОВАНО 16.12** (R1–R6). Решения автора по объёму и
поведению — из handoff 2026-12-16; аудит плана —
`audit_plan_recovery_tty_2026-12-16.md` (P1/P2 внесены в план до кода).
Код: `src/platform/tty/tty_recovery.{c,h}`, обёртки `tty_file_io`, интеграция
`tty_app/session/keys/menu/render/prompt`; тесты `test_tty_recovery` (8) и
recovery-кейсы `test_tty_app`; REQUIREMENTS **T19**, ARCHITECTURE
«tty-recovery», `docs/keys.md`. Гейт: Debug **77/77**, strict perf **2/2**,
DebugAsan tty **12/12**, `fs_policy_tty`/`test_hermetic` зелёные. Живая
приёмка Terminal.app пройдена 16.12 (SIGKILL/SIGTERM/SIGHUP, SIGTSTP через
`kill -TSTP` + `fg`, закрытие окна Terminal, restore → Save, Not now,
список/меню, два инстанса); WSL — за автором. Ctrl+Z в br4 — Undo (CUA),
suspend только внешним SIGTSTP.

## Цель и приёмка

Dirty-буфер `br4` переживает SIGKILL, краш и закрытие терминала: окно потери
≤3 с после последней правки (жёсткий максимум ~15 с непрерывного набора),
восстановление — всегда по явному prompt, контейнеры разных инстансов не
конфликтуют, пользовательские файлы без выбора не трогаются.

Полный recovery — отдельный этап; minimal/accepted limitation отвергнуты
16.12. Win/mac recovery-код не меняется, core snapshot (`BDR4` v2) остаётся
общим и не переделывается.

## Решения (из handoff, без изменений)

- Один процесс — один документ; tabs/multi-buffer, дочерние процессы и DnD в
  этап не входят.
- Несколько одновременно запущенных `br4` — норма: у каждого свой контейнер
  и claim.
- Recovery всегда включён; opt-out настройки нет. `BRED4_RECOVERY_DIR` —
  тестовый/advanced override.
- Periodic snapshot только для dirty: debounce 3 с после правки, жёсткий
  максимум 15 с непрерывного набора. Немедленный flush на
  SIGINT/SIGTERM/SIGHUP (тихо, без Save-диалога, затем выход); SIGTSTP —
  flush, затем suspend. Интерактивные Esc/Quit сохраняют обычный
  Save/Discard-confirm.
- Лимиты: periodic ≤16 MiB, suspend ≤64 MiB, сигналы без лимита. Документ
  больше periodic-лимита — один раз `recovery paused: document >16 MiB`,
  при уменьшении снова включить.
- Запись синхронная в главном цикле; worker/fork в v1 нет.
- Ошибка записи на сигнале/при suspend не блокирует выход; сообщение — в
  stderr после выхода из alt-screen (сигнал) или после resume (SIGTSTP).
- Каталог `${XDG_STATE_HOME:-$HOME/.local/state}/bred4/recovery`, 0700,
  файлы 0600; `BRED4_RECOVERY_DIR` заменяет каталог целиком.
- Контейнер `TCR4` v1: заголовок + общий core snapshot `BDR4` v2
  (`brd_doc_snapshot`). Совместимость с win/mac контейнерами не обещается.
- Claim — `flock` на `<container>.lock`, удерживаемый всю жизнь процесса;
  scanner делает `LOCK_NB` и пропускает живые. Crash/SIGKILL снимает lock
  ядром, контейнер остаётся.
- Штатные save/discard/reload/New/quit удаляют контейнер; при неудаче —
  rename в `.done`, чтобы он не всплыл.
- Restore восстанавливает текст/EOL, encoding/BOM/`eol_policy`, язык
  (`lang_manual`), view и baseline; буфер после restore всегда dirty до
  первого Save. Язык из контейнера побеждает MRU; после Save/Reload —
  обычные правила MRU.
- Header path не stat'ится, кроме явно requested path (CLI/Open/Open
  Recent). Относительный/пустой путь → untitled.
- Запрошенный путь, baseline совпал: `Restore / Discard / Cancel`; baseline
  изменился/файл исчез: `Restore Buffer / Open from Disk / Cancel`, при
  отсутствии файла `Open from Disk` скрыт. Default — Restore (Buffer), Esc =
  Cancel. Cancel оставляет контейнер и пустой документ (на старте).
- Старт без аргумента: один контейнер — прямой `Restore / Discard / Not
  now`; несколько — список, выделен самый новый; строки: путь или
  `untitled`, время с секундами, размер; Esc = Not now и обычный пустой
  редактор.
- `File → Recovery...` — сразу после Open Recent, menu-only, без hotkey;
  при отсутствии контейнеров недоступен. При dirty-документе — тот же
  dirty-confirm, что у Open, затем список.
- В списке только валидные незалоченные контейнеры известной версии:
  ↑/↓, Enter — Restore, `d` — Discard с подтверждением, Esc — Not now.
  Bulk-delete нет.
- Cleanup: валидные контейнеры по возрасту/количеству не удаляются;
  `.done` подметается на старте; `.tmp` старше 24 ч удаляется; `.bad` —
  через 30 дней; неизвестная версия → `.unsupported` (не удаляется);
  реально битый → `.bad`.

Уточнения, которых в handoff не было (внесены по аудиту
`audit_plan_recovery_tty_2026-12-16.md`):

- **Cancel в in-app Open/Open Recent** возвращает к текущему (уже clean
  после dirty-confirm) документу, а не открывает пустой: пустого «предыдущего
  состояния» на старте нет только у startup-prompt. Startup-Cancel — как в
  решениях (пустой документ, контейнер остаётся).
- **Discard/Open from Disk не удаляет контейнер до успешного открытия диска.**
  Если открыть не удалось — контейнер остаётся (данные не теряются), ошибка в
  статусной строке.
- **Лимит 16 MiB** проверяется по `brd_doc_text_bytes` до снятия snapshot и
  повторно по фактической длине blob; suspend-лимит 64 MiB — так же.
- **EOF (stdin закрыт)** — не интерактивный выход: flush без лимита, чтобы не
  терять последние ≤3 с; Save-диалога, как и раньше, нет.
- **16/64 MiB — только пороги записи, не предел формата.** Читатель обязан
  принимать контейнер до `TTY_REC_MAX_CONTAINER = 2 * BRD_MAX_FILE_SIZE +
  64 KiB` (текст до 256 MiB + line index); `snapshot_len` сверяется с
  размером файла, а не с порогом записи.
- **Порядок старта: `ensure dir → cleanup(now) → claim → scan`.** Cleanup
  до claim, иначе правило «`.lock` без контейнера удалить» снимет lock
  собственного живого процесса (P1.1).
- **Каждый контейнер, который собираемся читать/удалять, сначала берётся
  под `LOCK_NB`** (source-claim на время операции): два стартующих инстанса
  не восстановят/не удалят один и тот же контейнер. Занят — `in use`, строка
  списка остаётся, notice.
- **Приватный writer/reader не идут по симлинкам**: запись — `mkstemp` +
  `fchmod 0600` + `rename` поверх имени (без `resolve_write_target`);
  чтение — `O_NOFOLLOW` + `S_ISREG`. `tty_file_write_atomic` для
  пользовательских файлов не меняется.
- **Ошибка периодической записи** оставляет `rec_dirty`, ставит
  `due = now + 3s` (deadline сохраняется) и показывает notice один раз за
  сессию.
- **`recovered`** — поле `TtySession`, сбрасывается в `tty_app_install`,
  ставится restore'ом после install; все проверки dirty идут через
  `tty_session_dirty(a)`.
- **Один буфер не собираем**: writer принимает header и payload раздельно и
  пишет их в temp последовательно (без лишней копии до 256 MiB).

## Архитектура

Новый модуль `src/platform/tty/tty_recovery.{c,h}` (app-слой, кладётся в
`BRED4_TTY_APP_SOURCES`):

- **store** (static, без `BrdTtyApp`): `TCR4` заголовок, запись, чтение,
  peek, scan, delete/retire, cleanup, claim;
- **app-flow** (публичные функции с `BrdTtyApp *`): claim в init, планировщик
  (`note_edit/tick/flush/drop`), restore, startup-prepare/begin, overlay
  списка и 3-кнопочного prompt, refresh доступности меню.

Файловые операции — только через новые обёртки `tty_file_io.{c,h}`; policy
`tests/check_fs_policy_tty.cmake` дополняется именами обёрток и списками
владельцев. Прямых POSIX-вызовов в `tty_recovery.c` нет.

Новые обёртки `tty_file_io`:

| Обёртка | Смысл |
|---|---|
| `tty_file_state_dir(out,cap)` | `BRED4_RECOVERY_DIR` (непустой) иначе `${XDG_STATE_HOME:-$HOME/.local/state}/bred4/recovery` |
| `tty_file_make_dirs(path, final_mode)` | `mkdir -p`; промежуточные 0755, последний компонент — `final_mode` |
| `tty_file_write_atomic_private(path, hdr,hlen, body,blen,out_errno)` | `mkstemp` рядом, `fchmod 0600`, две записи (header, payload), fsync, `rename` **поверх имени без резолва симлинков**, fsync каталога |
| `tty_file_read_limited(path,max,out,out_len,out_stat,out_errno)` | чтение целиком с жёстким cap; `O_NOFOLLOW`, `S_ISREG`; отказ на симлинк/не-regular |
| `tty_file_read_prefix(path,cap,buf,out_len,out_stat)` | первые ≤cap байт (заголовок), те же `O_NOFOLLOW`/`S_ISREG` |
| `tty_file_remove(path)` | `unlink`, ENOENT = успех |
| `tty_file_move(from,to)` | `rename`, ошибка в errno |
| `tty_file_lock_path(path,lock,wait,create)` | `flock` на произвольном файле; `create=false` — liveness-проба без создания; `O_NOFOLLOW` |
| `tty_file_lock_release` | уже есть, используется |

`time()`/`localtime_r`/`getpid` — libc, не FS, остаются в `tty_recovery.c`.

Поток данных:

```
edit note ──► rec_due=now+3s, rec_deadline=now+15s (первая правка серии)
loop tick ──► dirty? due/deadline? ──► capture view + snapshot ──► TCR4 ──► atomic write
save/reload/new/install ──► drop own container
quit discard ──► drop;  сигнал ──► flush(unlimited) ──► выход
startup ──► ensure dir + cleanup + scan ──► prompt/list ──► restore | disk | not now
```

## Формат TCR4 v1

Little-endian, поля пишутся по одному (без struct dumping). Заголовок
переменной длины из-за UTF-8 path; `header_size` = смещение payload.

| Поле | Тип | Примечание |
|---|---|---|
| magic | u32 | `'TCR4'` = 0x34524354 |
| version | u32 | 1 |
| header_size | u32 | ≤ 8192 |
| header_crc | u32 | CRC32 по `[0,header_size)` с обнулённым полем crc |
| timestamp | u64 | unix seconds, время снимка (обновляется при перезаписи) |
| pid | u32 | диагностика/уникальность имени |
| flags | u32 | bit0 path absolute, bit1 bom, bit2 lang_manual, bit3 baseline exists |
| session_start | u64 | unix seconds старта процесса |
| encoding | u32 | `BrdEncoding` |
| lang | u32 | `BrdLang` |
| eol_policy | u8 | `BrdEol` |
| reserved | u8[3] | 0 |
| path_len | u32 | ≤4095 |
| view | | `BrdViewPersist`: flags u32, caret_row i32, caret_col i32, caret_cell i32, src_off u64, src_line_off u64, src_at_eol u8, caret_affinity u8, pad u16, h_scroll i32, v_scroll i32 |
| baseline | | exists u8, pad u8[7], size u64, mtime_ns u64 |
| snapshot_len | u64 | длина `BDR4` blob |
| path | u8[path_len] | UTF-8, абсолютный или пустой |

Инварианты чтения: `header_size == TCR4_FIXED + path_len` (TCR4_FIXED
фиксируется константой и проверяется roundtrip-тестом «поле → байты →
поле»), `header_size <= 8192`, `header_size + snapshot_len == file_size`,
CRC заголовка верен, `snapshot_len <= TTY_REC_MAX_CONTAINER -
TTY_REC_HEADER_MAX`, path NUL-свободен и ≤4095, encoding/lang/eol/view-флаги
валидны; payload проверяет `brd_doc_from_snapshot_ex` (CRC/аудит строк — его
дело). Path без ведущего `/` трактуется как untitled (контейнер не
бракуется).

Коды ошибок store: `OK`, `INVALID` (magic/CRC/размер — `.bad`),
`UNSUPPORTED` (version ≠ 1 — `.unsupported`), `IO`, `NO_POOL`, `OOM`.
Первые два — quarantine, остальные оставляют контейнер.

Имя контейнера: `rec-<pid>-<session_start>.tcr`, при занятом имени —
`rec-<pid>-<session_start>-<n>.tcr` (n = 2..). Проверка занятости — до
создания lock. Lock — `<container>.lock` (создаётся на старте, 0600).

## Store API

```c
typedef struct {
    char        dir[1024];
    char        path[1200];   /* container */
    char        lock_path[1210];
    TtyFileLock lock;
    bool        have_lock;
    uint64_t    session_start;
} TtyRecoveryClaim;

typedef struct {
    uint64_t timestamp, session_start;
    uint32_t pid, flags, encoding, lang;
    uint8_t  eol_policy;
    BrdViewPersist view;
    TtyFileStat baseline;
    char     path[4096];
    bool     has_path, bom, lang_manual;
    uint64_t snapshot_len;
} TtyRecoveryHeader;

typedef enum { TTY_REC_OK, TTY_REC_INVALID, TTY_REC_UNSUPPORTED,
               TTY_REC_IO, TTY_REC_NO_POOL, TTY_REC_OOM } TtyRecStatus;

/* claim: каталог + уникальное имя + lock на всю жизнь процесса */
bool tty_recovery_claim(TtyRecoveryClaim *c, uint64_t now_unix);
void tty_recovery_release(TtyRecoveryClaim *c);

bool tty_recovery_write(const TtyRecoveryClaim *c, BrdDoc *doc,
                        const TtyRecoveryHeader *h, uint64_t timestamp,
                        uint32_t *out_errno);
TtyRecStatus tty_recovery_peek(const char *container, TtyRecoveryHeader *h);
TtyRecStatus tty_recovery_load(const char *container, FloPool *pool,
                               TtyRecoveryHeader *h, BrdDoc **out_doc);
bool tty_recovery_delete(const char *container);
bool tty_recovery_retire(const char *container, const char *tag); /* .done/.bad/.unsupported */

/* scan: malloc'd массив валидных незалоченных контейнеров версии 1,
 * свежие первыми (timestamp, session_start, name по убыванию). Cap —
 * TTY_REC_MAX_LIST (256); *out_seen — сколько подходящих всего.
 * Чужие версии/битые quarantine'ятся в cleanup, а не в scan. */
TtyRecoveryHeader *tty_recovery_scan(int *out_count, int *out_seen);
void tty_recovery_scan_free(TtyRecoveryHeader *items);
void tty_recovery_cleanup(uint64_t now_unix);

/* Временный claim источника перед restore/delete (LOCK_NB на
 * <container>.lock): false = контейнер занят живым инстансом. */
bool tty_recovery_claim_source(const char *container, TtyFileLock *lock);
```

## App-flow

Поля `BrdTtyApp` (в `tty_app.h`):

```c
TtyRecoveryClaim rec;
bool       rec_enabled;        /* claim удался */
bool       rec_dirty;          /* правка была после последнего снимка */
uint64_t   rec_due_us, rec_deadline_us;
bool       rec_paused16;       /* показан "paused: >16 MiB" */
bool       rec_write_failed;   /* notice о первой ошибке записи */
bool       rec_need_notice;    /* ошибка после resume */
TtyRecoveryList  rec_list;     /* items/count/sel/top/avail */
TtyRecoveryPrompt rec_prompt;  /* header/container/buttons/... */
```

### Планировщик

- `tty_recovery_note_edit(a)` вызывается из `env_on_doc_note` (после правки,
  не при undo? undo тоже меняет документа — ок): если `rec_dirty` уже
  стоит — обновить только `rec_due = now + 3s`; иначе выставить
  `rec_dirty = true`, `rec_due = now + 3s`, `rec_deadline = now + 15s`.
- `tty_recovery_tick(a)` в конце `tty_app_iterate` (после scan/find):
  - нет document/claim → return;
  - `!tty_session_dirty(a)` → `rec_dirty=false`, due/deadline=0; если
    контейнер есть — удалить (undo к clean); return;
  - `now < min(due, deadline)` → return;
  - periodic: `brd_doc_text_bytes(doc) > TTY_REC_PERIODIC_MAX` → один раз
    notice `recovery paused: document >16 MiB`, `rec_paused16=true`, due=0;
    иначе снять snapshot, при `len > max` — тот же paused-путь; успешная
    запись снимает paused и `rec_dirty=false`, due=deadline=0;
  - ошибка записи: `rec_dirty` остаётся, `due = now + 3s`, deadline не
    сбрасывается, notice один раз за сессию (`rec_write_failed`), повтор на
    следующем тике.
- `TTY_REC_PERIODIC_MS 3000`, `TTY_REC_CONTINUOUS_MS 15000`,
  `TTY_REC_PERIODIC_MAX (16u<<20)`, `TTY_REC_SUSPEND_MAX (64u<<20)`,
  `TTY_REC_MAX_CONTAINER (2ull * BRD_MAX_FILE_SIZE + 64u * 1024u)`,
  `TTY_REC_MAX_LIST 256`.
- Debug-шов `tty_recovery_debug_set_limits(periodic_bytes, suspend_bytes)`
  для тестов (по образцу `brd_wrap_debug_set_byte_budget`).
- Тик просыпания: `app_idle_ms` не должен спать дольше, чем до
  `rec_due_us`, если `rec_dirty` (иначе снимок задержится на 120 мс — не
  критично, но добавить дедлайн в idle-вычисление честнее).

### Flush/drop lifecycle

- `tty_recovery_flush(a, reason)`:
  - `TTY_REC_FLUSH_PERIODIC` — лимит 16 MiB;
  - `SUSPEND` — лимит 64 MiB, ошибку запомнить (`rec_need_notice`), после
    `tty_app_resume` показать;
  - `SIGNAL`/`EOF`/`RESTORE` — без лимита; ошибка на сигнале пишется в
    stderr после `tty_app_leave_screen` (флаг + сообщение сохранить в app и
    напечатать в `tty_app_close`? нет — `main` после leave: новый
    `tty_recovery_print_signal_error(a)` до `tty_app_close`).
  - Header собирается в момент записи: path/encoding/BOM/eol/lang/
    lang_manual из `TtySession`, view — `brd_edit_capture_persist` активной
    панели, baseline — `s->disk`.
- `tty_recovery_drop(a)` (save/reload/new/quit-discard): `unlink` контейнера;
  ошибка → `retire(".done")`; сброс `rec_dirty/due/deadline`.
- `tty_app_install` (любая смена документа: open/new/reload/restore) вызывает
  `tty_recovery_drop(a)` до подмены (после проверки `doc != NULL`) и
  сбрасывает `s->recovered=false`, чтобы старый контейнер не описывал новый
  документ; restore ставит `recovered=true` уже после install.
- `tty_session_save` после успешной записи — `tty_recovery_drop(a)`.
- Quit-confirm: `y` → save (drop внутри); `n` → drop перед `quit=true`.
  EOF/сигнал — не drop.
- `tty_app_init`: `ensure dir → cleanup(time(NULL)) → claim → scan` позже;
  claim — `LOCK_NB` по именам `n=1,2,…`, занятое имя/контейнер → следующее
  имя. Claim до cleanup невозможен (P1.1).
- `tty_app_close`: освободить `rec_list.items`, снять lock при
  `have_lock` (нулевой app в тесте не должен трогать fd 0), best-effort
  unlink своего `.lock`; контейнер не удалять.

### Сигналы

- Обработчики остаются «флаг + store» (async-signal-safe); вся запись — в
  `tty_app_iterate`.
- `g_sig_quit` обрабатывается первым: `tty_recovery_flush(SIGNAL)`,
  `quit=true`, сброс `g_sig_quit=0` (тестовый повторный запуск не ломается).
- `g_sig_stop`: `tty_recovery_flush(SUSPEND)` → `tty_app_suspend` →
  `raise(SIGTSTP)` → resume → `rec_need_notice` → notice.
- EOF (`wait_ms < 0`): `tty_recovery_flush(EOF)` перед `quit=true`.
- Ошибка записи при SIGNAL: `a->rec_signal_errno`, печать
  `recovery: write failed (<reason>)` в stderr в `main` после
  `tty_app_leave_screen` (до exit), как требует handoff.

## Restore

`tty_recovery_restore(a, header, container, from_startup)`:

0. Взять источник под `tty_recovery_claim_source` (`LOCK_NB`); занят —
   `in use`, обновить список, выйти. Держать до adopt/delete.
1. `tty_recovery_load` → doc + header (payload через
   `brd_doc_from_snapshot_ex`).
2. `brd_cells_max_prime(doc)`.
3. `tty_app_install(a, doc->file, doc, h.has_path ? h.path : NULL)`
   (drop старого контейнера и `recovered=false` — внутри install).
4. Сессия: `encoding = h.encoding` (валидная, иначе `file->encoding`),
   `bom`, `eol_policy = h.eol_policy`; при `eol_policy != NONE` —
   `brd_doc_set_paste_eol(doc, eol_policy)`; head по path/документу,
   `auto_lang`, затем `lang = h.lang` при `lang_manual`, иначе auto;
   `tty_session_apply_policy(a)` (подсветка/диагностика);
   `disk = h.baseline`; `saved_once=false`; `recovered=true`.
5. `brd_edit_restore_persist(&edit[0], &h.view, &vp_reveal[0])` после
   `on_resize` (install его уже сделал) и до `tty_scan_prime`.
6. `tty_scan_prime`, затем `tty_recovery_flush(RESTORE)` в собственный
   контейнер; при успехе удалить/retire исходный контейнер (если имя
   другое), при ошибке — исходный оставить.
7. Dirty: новый хелпер `tty_session_dirty(a) =
   brd_edit_dirty(doc, saved_once || recovered)`; заменить все прямые
   вызовы `brd_edit_dirty(doc, s->saved_once)` (keys/render/session/тесты)
   на него. `recovered` сбрасывается в `tty_app_install`, restore ставит его
   после install; после `brd_doc_mark_saved` dirty=false по `has_saved`, как
   в mac `MacSession.dirty`.

Ошибки: `INVALID/UNSUPPORTED` → retire (lock источника снять после);
`NO_POOL/OOM/IO` → контейнер оставить, сообщение, остаться на текущем/пустом
документе. Пропавший между scan и Enter контейнер (`IO`) — убрать строку из
списка и notice, не зацикливаться.

### Startup

`tty_recovery_startup_prepare(a, const char *requested_path)` (до
`enter_screen`, без UI):

- claim в `tty_app_init` уже сделан; здесь — `cleanup`, `scan`;
- requested path: канонизировать (`realpath`), сравнить с header path
  (fallback — строковое сравнение запроса); при совпадении — stat
  requested пути и сравнить с baseline;
- результат: `TTY_REC_START_NONE` (грузить диск/пустой), `..._PROMPT`
  (есть совпавший контейнер), `..._LIST` (без аргумента, ≥2 контейнеров),
  `..._SINGLE` (без аргумента, 1 контейнер).

`main`: `tty_app_init` → `startup_prepare`:
- `NONE` и есть argv[1] → `tty_app_load` (ошибка в stderr, как сейчас) →
  `enter_screen`;
- `NONE` без argv → `enter_screen` (пустой документ);
- иначе → `enter_screen` → `tty_recovery_startup_begin(a, requested)`:
  - LIST → `TTY_MODE_REC_LIST` (выделен первый = самый новый по
    `(timestamp, session_start, name)`);
  - SINGLE → `TTY_MODE_REC_PROMPT` с кнопками `Restore / Discard / Not
    now`;
  - PROMPT → `TTY_MODE_REC_PROMPT`; кнопки по baseline:
    совпал — `Restore / Discard / Cancel`; иначе `Restore Buffer / Open
    from Disk / Cancel` (`Open from Disk` скрыт, если файла нет).

Prompt-состояние хранит: container, header, requested path + encoding
(для Open Recent), `startup` (влияет на Cancel), фокус кнопки, dirty-resume
флаг (in-app Open).

### In-app Open / Open Recent

`tty_recovery_open_request(a, path, encoding)`: scan matching container.

- нет контейнера → `tty_session_open_file_enc(a, path, encoding)`.
- есть → `TTY_MODE_REC_PROMPT`; `Restore` — restore; `Discard/Open from
  Disk` — открыть диск, при успехе удалить контейнер, при ошибке оставить;
  `Cancel`/Esc — вернуться к текущему документу (изменение относительно
  startup: там Cancel = пустой документ).
- Вызывается из `TTY_ACT_OPEN_RECENT` (после dirty-confirm и с сохранённой
  `pending_open_enc`), из `tty_minibuf` после ввода пути Open и из
  `tty_keys_confirm_resume` для OPEN/OPEN_RECENT.

### Список и меню

`TTY_ACT_RECOVERY` (`File → Recovery...`, после Open Recent):

- при dirty-документе — `TTY_CONFIRM_RECOVERY_OPEN` (y = Save, n =
  Discard, Esc = Cancel; Save идёт обычным путём, при untitled — Save As);
- после подтверждения `tty_recovery_list_begin(a)`: scan, `TTY_MODE_REC_LIST`;
- если контейнеров нет (успели удалить) — notice `no recovery files`.

List overlay: бокс `min(cols-4, 78) × min(count+6, rows-4)`, заголовок
`Recovery`, строки `path brief | YYYY-MM-DD HH:MM:SS | size` (время из
header timestamp, размер — humanized `snapshot_len`), выбранная — REVERSE,
подвал `Enter restore   d discard   Esc not now   ↑/↓`.
Клавиши: Up/Down (и PgUp/PgDn при переполнении), Enter — restore,
`d` — `TTY_CONFIRM_RECOVERY_DELETE` (y — source-claim, delete + обновить
список, вернуться в `TTY_MODE_REC_LIST`; n/Esc — назад), Esc — закрыть
(Not now, контейнеры остаются).
Клик по строке — выбор+restore, клик вне — Esc; колесо — прокрутка.
Только валидные незалоченные контейнеры версии 1; свой контейнер
залочен и в список не попадает.

Confirm-цели `TTY_CONFIRM_RECOVERY_OPEN` и `TTY_CONFIRM_RECOVERY_DELETE`
получают явные ветки в `confirm_answer`/`handle_confirm`/`status_details`
до generic-пути (иначе `y` уйдёт в Save текущего документа).

Меню: `en_recovery(a)` = `a->rec_list.avail`; обновляется
`tty_recovery_menu_probe(a)` при `tty_menu_toggle`/клике по менюбару (scan
заголовков, без списка). При открытии списка — свежий scan.

## Cleanup

`tty_recovery_cleanup(now_unix)` — на старте после ensure dir:

- `.done` — удалить все (подметаются на старте);
- `.tcr.tmp.*` с `mtime < now-24h` — удалить;
- `.tcr.bad` с `mtime < now-30d` — удалить;
- `.tcr.unsupported` — не трогать;
- `*.lock`, у которых нет одноимённого контейнера — удалить;
- `.tcr` с битым magic/CRC — `.bad`; version ≠ 1 — `.unsupported`;
  валидные — не трогать никогда.

Quarantine/retire — `rename` с суффиксом; при занятом имени — `.<n>`.
Возраст — по `st_mtime` из `TtyFileStat` (ns), сравнение с явным `now`.

## Этапы

### R1. Store/format/claim/scan/cleanup

- `tty_file_io`: новые обёртки + policy-списки + тесты обёрток в
  `test_tty_file_io`.
- `tty_recovery.{c,h}`: формат, write/peek/load/scan/delete/retire/cleanup,
  claim.
- CMake: файл в `BRED4_TTY_APP_SOURCES`, `test_tty_recovery`.
- Тесты: roundtrip (текст/EOL/encoding/BOM/lang/view/baseline, граничные
  path 4095 / src_off UINT64_MAX / baseline missing), CRC/версия/обрезка,
  lock-skip, ordering, cleanup (явный now), `.done/.bad/.unsupported`,
  cleanup не удаляет lock живого процесса, симлинк-контейнер не пишется и не
  читается.
- Гейт: `./build.sh Debug`; `ctest -L tty`.

### R2. Lifecycle и scheduler

- dirty-хелпер, поля app, `note_edit/tick/flush/drop`, drop в install/save/
  quit-discard, лимиты и paused-notice, debug-шов лимитов.
- Тесты: debounce 3 с, жёсткий 15 с, undo-к-clean, save/reload/new/quit
  удаляют, install дропает старый, paused >лимита и resume, view/encoding/
  eol/lang в контейнере.

### R3. Сигналы

- flush на SIGINT/SIGTERM/SIGHUP/SIGTSTP/EOF, stderr после alt-screen,
  notice после resume, сброс `g_sig_quit`.
- Тесты: `raise(SIGTERM)` + шаг, flush на suspend-причине, EOF-флеш,
  ошибка записи (read-only dir) не блокирует выход.

### R4. Restore и startup prompts

- load/restore/install/adopt, `recovered`, startup prepare/begin,
  `TTY_MODE_REC_PROMPT` (рендер/клавиши/клики), requested-path сценарии,
  in-app open_request.
- Тесты: baseline совпал/изменился/файл исчез; restore языка поверх MRU;
  dirty до Save; Cancel/Not now; adopt (исходный контейнер удалён/наш
  записан); ошибки INVALID/NO_POOL.

### R5. Список и меню

- `TTY_MODE_REC_LIST`, `TTY_ACT_RECOVERY`, `en_recovery`, dirty-confirm
  goal, `d`-подтверждение, мышь.
- Тесты: список/сортировка/скролл, Enter restore, d+y, d+n, Esc, меню
  disabled/enabled после появления контейнера, dirty-документ перед
  списком.

### R6. Документация и гейты

- REQUIREMENTS **T19**, ARCHITECTURE «tty-редактор» (recovery), `docs/keys.md`
  (меню/клавиши), PLAN; memo/facts.
- Гейт: `./build.sh Debug`, `ctest --test-dir build -LE perf`, strict perf,
  `./build.sh DebugAsan` + `ctest --test-dir build/DebugAsan -L tty`,
  `fs_policy_tty`/`test_hermetic`. Release — только по указанию.

## Тестовые швы и герметичность

- `test_tty_app` и `test_tty_recovery` в `main` ставят
  `BRED4_RECOVERY_DIR` в `mkdtemp` (рядом с `XDG_CONFIG_HOME`): реальный
  `~/.local/state` не трогается; в `test_tty_app` это единственный бинарник
  с `tty_app_init`.
- Все времена — виртуальные (`ops.now_us`); cleanup получает `now_unix`
  параметром.
- `tty_recovery_debug_set_limits` — только для размера, не для времени.
- Два инстанса: A держит claim → B scan пропускает; source-claim не даёт
  restore/delete занятого контейнера.
- `test_hermetic` не должен увидеть прямых FS-вызовов в новых тестах;
  пути — через `tty_file_*`.

## Риски и открытые вопросы

- Синхронная запись 16/64 MiB на главном цикле даёт паузу; worker не вводим
  (решение). Замеры — на реализации: 16 MiB snapshot+write в Debug.
- Периодический snapshot раз в 3 с на большом dirty-документе — заметная
  нагрузка; смягчение — лимит 16 MiB и debounce.
- Restore поверх текущего документа: drop контейнера происходит в
  `tty_app_install`; если восстановление сорвётся после install, текущий
  документ уже заменён (prompt об этом спрашивал заранее).
- `flock` на NFS/сетевых home может не работать; тогда два инстанса увидят
  контейнеры друг друга. Деградация безопасная (лишний prompt), но
  зафиксировать.
- TTY-UI списка — новый модальный режим; не ломать правило «menubar dim и
  клики игнорируются в модальных режимах».
- Живая приёмка Terminal.app пройдена 16.12 (SIGKILL/SIGTERM/SIGHUP,
  SIGTSTP через `kill -TSTP` + `fg`, закрытие окна Terminal, restore →
  Save, Not now, список/меню, два инстанса); WSL — за автором. Ctrl+Z в
  br4 — Undo, suspend только внешним SIGTSTP.
