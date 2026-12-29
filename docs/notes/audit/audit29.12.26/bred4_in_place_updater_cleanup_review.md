# Architectural Review: Safe In-Place Executable Cleanup for Bred4 in Protected Directories

## Executive Summary

When updating a single-binary Windows application installed in a protected directory (`C:\Program Files\...`) while keeping the running instance alive until the user closes it, **the recommended primary strategy is to combine an immediate `MoveFileExW(..., NULL, MOVEFILE_DELAY_UNTIL_REBOOT)` call during the elevated swap with a deterministic sweep on subsequent elevated updates.** 

Avoid granting user-writable ACLs to files inside `Program Files` (which introduces a privilege escalation / DLL-hijack or binary-planting vector if an unprivileged user can modify or replace files in the application directory) and avoid spawning long-lived elevated waiter processes (which complicate shutdown, crash handling, and multi-window edge cases).

---

## 1. Evaluation of Cleanup Strategies for Protected Directories

### Concrete Recommendation
**Use `MoveFileExW(old_path, NULL, MOVEFILE_DELAY_UNTIL_REBOOT)` inside the elevated updater child immediately after renaming the running executable, backed by a sweep of `*.old-*` during future elevated updates.**

During the elevated swap:
1. Rename `bred4.exe` -> `bred4.exe.old-<suffix>`.
2. Rename `bred4.exe.new-<suffix>` -> `bred4.exe`.
3. Immediately call `MoveFileExW(L"...\bred4.exe.old-<suffix>", NULL, MOVEFILE_DELAY_UNTIL_REBOOT)` while still holding the elevated token.
4. Attempt a best-effort `DeleteFileW` right away (which will fail with `ERROR_ACCESS_DENIED` while the image is mapped, which is expected and ignored).

### Comparison of Approaches

| Strategy | Predictability | Security / Integrity | Implementation & Support Burden | Primary Failure Modes |
| :--- | :--- | :--- | :--- | :--- |
| **`MoveFileExW` (`MOVEFILE_DELAY_UNTIL_REBOOT`)** *(Recommended)* | **High** — Windows Session Manager (`smss.exe`) deletes the file at next boot before user processes start. | **High** — Preserves strict `Program Files` ACLs; uses native OS mechanism (`PendingFileRenameOperations`). | **Low** — Single Win32 API call while already elevated; zero background processes. | Fast Startup (hybrid shutdown) skips full kernel/session reinitialization; registry value `PendingFileRenameOperations` can grow if never rebooted; requires `SeCreateGlobalPrivilege` / admin (already present in elevated child). |
| **Future Elevated Update Sweep Only** | **Medium** — Bounded to at most 1 stale binary on disk until the next update. | **High** — No ACL changes or extra processes. | **Minimal** — Already partially implemented in your current design. | Leaves 1 orphaned `.old-*` binary indefinitely if the user never updates again; triggers user/IT questions when auditing `Program Files`. |
| **Granting Delete/Modify ACL on `.old-*`** | **Medium** — Unelevated next launch can delete the file, provided no other window holds it open. | **Low / Risky** — Weakening ACLs in `Program Files` creates a local privilege escalation (LPE) / tampering risk; if an unprivileged user can delete/rename `bred4.exe.old-*`, or if ACL inheritance breaks, security scanners flag it. | **High** — Explicit DACL manipulation (`SetNamedSecurityInfoW`), handling inherited vs. explicit ACEs, and multi-instance file locks. | Fails if a second Bred4 window is still open on next launch; EDR/AV tools often flag programmatic ACL weakening inside `Program Files`; leaves orphaned files if user never relaunches. |
| **Short-Lived Elevated Waiter Helper** | **Medium-High** — Deletes as soon as all handles close. | **Medium** — Elevated process lingers indefinitely until user closes the editor. | **High** — Must track *all* open Bred4 PIDs (multiple windows), handle helper crashes, and avoid blocking OS shutdown or installer locks. | If user keeps Bred4 open for weeks, an elevated process stays resident; if multiple windows are open, waiting on only the triggering PID fails with `ERROR_ACCESS_DENIED` when other PIDs still map the image; AV heuristics dislike elevated processes waiting on user processes. |

### Why `MoveFileExW` Wins Here
* **Zero lingering processes:** Once the swap finishes, the elevated child exits cleanly.
* **No multi-window race conditions:** Because `smss.exe` runs early in the boot sequence before any user session starts, no Bred4 instance can possibly have the `.old-*` image mapped.
* **Bounded disk footprint:** Even on machines that rarely reboot (or use Windows Fast Startup), sweeping `*.old-*` on the next elevated update guarantees at most **one** leftover executable ever sits in `Program Files`.

---

## 2. Should Next-Launch Cleanup Be Required?

### Concrete Recommendation
**Do not require cleanup by the next launch.** Accept *"cleaned on reboot (`MOVEFILE_DELAY_UNTIL_REBOOT`) or on the next elevated update"* as the steady-state contract for protected directories.

### Why Next-Launch Cleanup Is Unnecessary (and Counterproductive)
1. **Single-binary footprint is small and bounded:** A single leftover `.old-*` executable consumes a few megabytes and is inert (not registered in Start Menu, file associations, or `PATH`). Because your next elevated update sweeps `*.old-*`, stale files do not accumulate unboundedly across versions.
2. **Multi-window reality breaks next-launch assumptions:** If a user has two Bred4 windows open, updates from Window A, closes Window A, and launches Window B (or restarts Window A while Window B is still open), the old image is *still mapped* by Window B. Even with elevated rights, Windows cannot delete a mapped executable image (`STATUS_CANNOT_DELETE` / `ERROR_ACCESS_DENIED`).
3. **Avoids UAC fatigue and training bad user habits:** Prompting for UAC on a routine launch—just to delete a harmless temp file—violates Windows UX guidelines and trains users to blindly click "Yes" on unexpected elevation prompts.

### Handling Unelevated Startup Sweep Safely
Keep `win_file_cleanup_update_files` on startup for **user-writable installs** (e.g., `%LocalAppData%\Programs\Bred4`), where it succeeds silently. In `Program Files`, treat `ERROR_ACCESS_DENIED` during startup cleanup as a silent, expected no-op (log at `DEBUG`/`TRACE` level only, never as an error or warning).

---

## 3. Simpler, Crash-Safe State Model for `new` / `old` / `lock` Files

### Concrete Recommendation
Replace suffix-proliferation (`*.old-<suffix>`, `*.new-<suffix>`) with a **deterministic, single-slot staging model** protected by an **OS-managed exclusive lock handle** (not a stale-prone lock file on disk) and a **strict 4-step atomic rename state machine**.

### Simplified File Naming & Locking Model

Instead of generating random suffixes for every attempt, use fixed deterministic names in the target directory (or stage downloads in `%TEMP%` and move into the target directory only at commit time):

1. **Locking (`bred4.exe.update.lock`):**
   * Open with `CreateFileW(..., GENERIC_WRITE, 0 /* no sharing */, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, NULL)`.
   * Because `dwShareMode = 0` and `FILE_FLAG_DELETE_ON_CLOSE` are used, **the OS kernel automatically releases the lock and deletes the file if the updater crashes, is killed, or loses power**. You never need stale-lock timestamp heuristics.
2. **Staging (`bred4.exe.staged`):**
   * Download and verify signature/hash/VERSIONINFO in `%TEMP%\bred4-update-<version>.exe`.
   * Only *after* full cryptographic verification succeeds, copy/move it into the target directory as `bred4.exe.staged` (overwriting any leftover `.staged` from a prior aborted attempt).
3. **Backup (`bred4.exe.previous`):**
   * Only one previous executable slot exists (`bred4.exe.previous`), eliminating directory clutter and simplifying recovery.

### 4-Step Atomic Commit & Rollback State Machine

| State / Step | Action | On Crash / Power Loss (Recovery on Next Start or Update) |
| :--- | :--- | :--- |
| **0. Idle** | Only `bred4.exe` exists (plus optionally `bred4.exe.previous` awaiting reboot deletion). | Normal startup. |
| **1. Staged** | Verified binary placed at `bred4.exe.staged`. Lock handle held. | `bred4.exe` is untouched. Next update simply overwrites `bred4.exe.staged`; unelevated startup ignores or deletes `.staged` if writable. |
| **2. Displaced** | Rename `bred4.exe` -> `bred4.exe.previous` (overwriting/sweeping any prior `.previous` first; if locked by an older process, fall back to `bred4.exe.previous.<pid>`). | **Critical Crash Window:** `bred4.exe` is missing, `bred4.exe.previous` and `bred4.exe.staged` both exist. Any bootstrapper or elevated retry sees `!Exists(bred4.exe) && Exists(bred4.exe.staged)` and completes Step 3 (or rolls back `.previous` -> `bred4.exe`). |
| **3. Committed** | Rename `bred4.exe.staged` -> `bred4.exe`. | Update is live! New launches run the updated `bred4.exe`. |
| **4. Cleanup** | Attempt `DeleteFileW(bred4.exe.previous)`. If `ERROR_ACCESS_DENIED` (running image still mapped), call `MoveFileExW(bred4.exe.previous, NULL, MOVEFILE_DELAY_UNTIL_REBOOT)` (when elevated). Release lock handle. | If crash occurs before `MoveFileExW`, `bred4.exe` is already valid; the next elevated update sweeps `bred4.exe.previous*`. |

### Handling Edge Cases in the Simplified Model
* **Multiple Open Windows:**
  * Window A triggers update -> acquires `bred4.exe.update.lock` (`dwShareMode = 0`).
  * If Window B also clicks *Check for Updates* while A is updating, `CreateFileW` fails immediately with `ERROR_SHARING_VIOLATION`, allowing Window B to show *"An update is already in progress"* cleanly.
  * When Window A commits (`bred4.exe` -> `bred4.exe.previous`), Window B continues running seamlessly because Windows tracks open image sections by file object/handle, not by path.
* **Rollback on Failed Commit:**
  * If Step 3 (`MoveFileExW(L"bred4.exe.staged", L"bred4.exe", 0)`) fails for any reason (e.g., antivirus quarantine lock on `.staged`), immediately execute `MoveFileExW(L"bred4.exe.previous", L"bred4.exe", 0)` while still holding the lock and elevation token, restoring the installation to a working state before exiting.
* **Fast Startup Caveat (`MOVEFILE_DELAY_UNTIL_REBOOT`):**
  * Windows Fast Startup hibernates the kernel session on "Shut down", meaning `PendingFileRenameOperations` executes on **Restart** (or cold boot), not always on **Shut down -> Power on**.
  * Documenting this in internal support notes—and sweeping `bred4.exe.previous*` at the start of every elevated update—ensures both support engineers and disk state remain predictable without extra background daemons.
