# План: P2 data-loss в Win32-слое — 2026-12-14 (ред. 2)

**Вход:** `docs/notes/audit_2026-12-14.md` P2 №6–9; аудит плана
`docs/notes/audit_plan_p2_data_loss_2026-12-14.md` (approve-with-changes,
блокеры C/S7, major A/C/D). P1-трио закрыто.
**Границы:** только четыре data-loss пути; остальные P2/P3 — следующими пакетами.
**Инварианты:** Win7-пол (`_WIN32_WINNT=0x0601`), core остаётся C17 без
`windows.h`, тесты герметичны, policy-гейты не ослабляются; каждый фикс — с
regression-тестом; конец пакета — `gate.bat` и VM S7.

## A. End-session блокирует завершение при неудачной recovery-записи

**Сейчас:** `win_main.c:1331-1336` вызывает `recovery_write_if_dirty()` (void) и
безусловно возвращает TRUE; `win_main_recovery.c:164-198` только логирует отказ.
**Дизайн:**
- `recovery_write_if_dirty()` → bool: true — писать нечего или запись удалась;
  false — `win_recovery_write` отказал.
- `WM_QUERYENDSESSION`: при false — `ShutdownBlockReasonCreate(g_main, L"Bred4
  could not save a recovery copy. Save your changes before shutting down.")`,
  INFO-строка `endsession: blocked (recovery write failed)` (её читает S7),
  WARN и `return FALSE`; при true — `ShutdownBlockReasonDestroy(g_main)` и
  `return TRUE`. Ошибка Create логируется, возврат всё равно FALSE.
- `WM_ENDSESSION`: при `wp == 0` (завершение отменено) снять reason; при TRUE —
  ничего; retry не нужен — Create обязан быть до возврата из query.
- `recovery_session_end_unblock(void)` — `win_main_recovery.c`; проверяет
  `IsWindow(g_main)` (WM_DESTROY обнуляет `g_main`); INFO-строка
  `endsession: unblocked`.
- Централизация: `recovery_forget()` вызывает unblock **до** попытки удалить
  файл; так покрыты save (`win_main_save.c:188-200`), new doc, open/reload и
  WM_CLOSE discard (`win_main_save.c:57`, `win_main.c:629,1324`). Unblock после
  commit, не после успешного delete.
**Тест:** VM S7 (см. ниже): dirty + read-only recovery dir → query 0 и строка
`endsession: blocked`; save (`IDM_FILE_SAVE=202`) → повторный query **1**
(окно больше не блокирует); закрытие, `flo exit: 0`. Кросс-процессный
`ShutdownBlockReasonQuery` не используется (MSDN: только поток окна).
**Риски:** Windows может завершить принудительно после таймаута; reason —
уведомление, не гарантия. API Vista+; Win7-пол не нарушается.

## B. Atomic save: fallback `ReplaceFileW` → `MoveFileExW`

**Сейчас:** `win_file_io.c:253-266` при отказе `ReplaceFileW` удаляет temp и
возвращает ошибку; `win_file_temp_commit` (`:314-339`) уже делает fallback.
**Дизайн:**
- Общий helper в `win_file_io.c`:
  ```c
  typedef struct {
      BOOL (*replace)(const WCHAR *target, const WCHAR *temp, DWORD flags);
      BOOL (*move)(const WCHAR *temp, const WCHAR *target, DWORD flags);
  } WinFileCommitOps;
  bool win_file_commit_temp(const WCHAR *tmp, const WCHAR *path,
                            const WinFileCommitOps *ops, DWORD *out_err);
  ```
  `exists` вычисляется **внутри** helper'а (`GetFileAttributesW`), без
  TOCTOU-подсказки. exists: replace `REPLACEFILE_IGNORE_MERGE_ERRORS`; отказ →
  move `REPLACE_EXISTING|WRITE_THROUGH`; move успешен — WARN «metadata may be
  lost», true; оба отказали — `DeleteFileW(tmp)`, ошибка move (как в
  `win_file_temp_commit`), false. !exists — только move.
- Production ops — тонкие обёртки `ReplaceFileW`/`MoveFileExW`; helper
  используется и `win_file_write_atomic`, и `win_file_temp_commit`; дублирование
  удаляется. `WinFileCommitOps`/helper — в `win_file_io.h` (низкоуровневый
  контракт, как `win_file_temp_commit`); альтернатива «просто вызвать
  `win_file_temp_commit`» отклонена ради детерминированного теста fallback.
**Тесты:** `test_file_io_win32` fake ops:
  - exists=true, replace fail `ERROR_NOT_SUPPORTED`, move ok → true, move вызван;
  - exists=true, replace ok → move **не** вызван;
  - exists=false → только move;
  - оба fail → false, err = move, target цел, temp удалён.
  Существующие `AtomicSave*` проверяют production-ops; `AtomicSaveFailureKeepsOriginal`
  после fallback может увидеть код move — сверить; ожидается
  `ERROR_SHARING_VIOLATION` (MoveFileExW падает на том же share-0 handle).
**Риски:** fallback теряет метаданные (ACL/ADS) — уже политика
`win_file_temp_commit`, фиксируется WARN.

## C. Recovery: transient OOM/I/O не карантинит snapshot

**Сейчас:** `recovery_install` (`win_main_recovery.c:97-101`) при отказе
`win_pool_create` не пишет статус → caller с `INVALID` карантинит `.bad`;
`win_recovery_load_ex` (`:597-600`) при malloc-отказе тоже `INVALID`; core
`brd_doc_from_snapshot`/`brd_doc_from_file` возвращают NULL на OOM без статуса
(`brd_snapshot.c:361-370`, `brd_doc.c:1100,1171-1176`); loop останавливается
только на `NO_POOL`.
**Дизайн (core):**
- `BrdDocLoadStatus { OK, INVALID, POOL, OOM }` в `brd_doc.h`.
- `brd_doc_from_file_ex(BrdFile*, FloPool*, BrdDocLoadStatus*)`; старый
  `brd_doc_from_file` — обёртка. INVALID — аргументы/инварианты; POOL — guard
  `need > avail`; OOM — `brd_calloc`/`flo_try_alloc_kind` (после guard).
- `brd_doc_from_snapshot_ex(...)`; старый — обёртка. Валидация magic/version/
  CRC/audit → INVALID; `brd_malloc/brd_calloc` file/lines/raw → OOM; статус
  `brd_doc_from_file_ex` пробрасывается; `brd_file_close` на отказе.
- `brd_snapshot.c` переходит с `calloc/malloc` на `brd_calloc/brd_malloc`
  (OOM-репорт и `brd_alloc_fail_at` для теста).
**Дизайн (Win32):**
- `WIN_RECOVERY_LOAD_NO_MEMORY` и `WIN_RECOVERY_LOAD_IO` (retryable) в
  `win_recovery.h`.
- `win_recovery_status_retryable(status)` → true для NO_POOL/NO_MEMORY/IO;
  `win_recovery_restore_loop` останавливается на retryable;
  `recovery_quarantine_claim` **делегирует** этой функции (unclaim + WARN
  «kept for retry»), иначе `.bad` — политика покрыта матрицей helper'а.
- `recovery_install`: отказ `win_pool_create` → `NO_MEMORY` (out_status
  non-NULL), тост/лог остаются.
- `win_recovery_load_ex`: `CreateFileW` — not-found/path → INVALID, прочие
  ошибки → IO; header/`ReadFile` → IO; malloc snap → NO_MEMORY;
  `brd_doc_from_snapshot_ex`: POOL→NO_POOL, OOM→NO_MEMORY, INVALID→INVALID.
  Логи: "pool budget", "out of memory", "I/O error", "invalid".
**Тесты:** `test_brd_snapshot` — OOM через `brd_alloc_fail_at` на file/lines/raw
и на `brd_doc_from_file_ex`; `test_recovery_win32` — `RetryableStatus` матрица,
`RestoreLoop.StopsOnNoMemory`/IO. `recovery_quarantine_claim` сама не в тестах,
но её решение — протестированный helper.
**Риски:** retryable snapshot остаётся в `.brd` и повторяется каждый запуск,
пока ресурс не появится; это лучше карантина. Per-launch тост — как сейчас.

## D. Claim: handoff-родитель→ребёнок защищён grace

**Сейчас:** `win_recovery.c:894-907` сначала `older_than(REC_STALE_SECS)`
(24 ч), только потом `claim_owner_alive`; свежий `.claim` мёртвого процесса
висит сутки. Owner-first без grace украдёт claim ребёнка: claim назван pid'ом
родителя (`win_recovery.c:769`), путь передан ребёнку (`win_recovery_spawn.c:51`),
ребёнок не делает cleanup (`win_main.c:1834-1835`) и unclaim'ит после install.
**Дизайн:** `REC_CLAIM_GRACE_SECS 300` (5 мин) для dead-owner claim:
- `.claim`: `claim_base`/pid; `claim_owner_alive` → keep; мёртв и
  `older_than(times[i], REC_CLAIM_GRACE_SECS)` → `win_recovery_unclaim`;
  иначе keep (handoff-окно).
- `REC_STALE_SECS` остаётся только для `.tmp`; `touch_now`/mtime claim остаются
  нужны для grace.
**Тесты:** `CleanupKeepsFreshLiveClaim` (current pid), `CleanupKeepsYoungDeadClaim`
(dead pid, без backdate), `CleanupReclaimsDeadClaimAfterGrace` (dead pid,
backdate >5 мин), существующий 2-дневный кейс; `FreshClaimSurvivesCleanup`.
**Риски:** pid-reuse — живой чужой процесс с тем же pid удержит claim; это
консервативно, не хуже текущего.

## VM S7 (end-session)

`driver.ps1`:
- До `Start-App` при `Want 'S7'`: `C:\testshare\ro-recovery`, deny-write ACE
  (`icacls ... /deny "$env:USERNAME:(W)"`), `$env:BRED4_RECOVERY_DIR`; в
  `finally` снять ACE и удалить каталог. Каталог не чистится setup'ом
  `%LOCALAPPDATA%\Bred4`; существующий проходит `dir_ensure` независимо от ACL.
- S7: найти видимый `Bred4EditCtrl`, `WM_CHAR 'x'` (без фокуса работает),
  дождаться `*` в заголовке; `WM_QUERYENDSESSION` → 0; прочитать
  `bred4_dbg.log` и найти `endsession: blocked`; `Post-Cmd` `IDM_FILE_SAVE=202`
  (`win_main_internal.h:48-52`), дождаться заголовка без `*`; повторный
  `WM_QUERYENDSESSION` → 1; закрытие; `flo exit: 0`/`no LEAK`.
- `ShutdownBlockReasonQuery` не использовать (кросс-процессно запрещён);
  `SendMessageTimeoutW` с `IntPtr`-lp для query.
- S7 после S6 в main; обновить header и README.

## Тест-матрица и приёмка

- Core: `test_brd_snapshot` OOM/status; `test_brd_doc`/`test_brd_save` — без
  регрессий (обёртки старых API).
- Win32: `test_recovery_win32` (retryable/loop/claims), `test_file_io_win32`
  (commit ops/failure).
- VM: S6 (theme/toolbar) + S7 (end-session);
  `run-acceptance.ps1 -Mode smoke -Scenarios S6,S7`.
- Гейт: `build.bat Debug`, `test.bat fast`, `gate.bat`; VM PASS; memo log.

## Не входит

`win_file_stat_equal` (size+mtime), prefs per-type merge, long-path atomicity,
stale doc temp, renderer/print P2, P3 — следующими пакетами.
