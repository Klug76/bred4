# TTY audit — run A (independent, blind snapshot audit)

## Input

- Snapshot: `E:\cpp\work\bred4-accept2` (read-only; no `.git` present), base commit `e1511efcb1e47aaf91e892ad1446316cc635520b`.
- Task: run the `tty-audit` skill method over `src/platform/tty/**` and `tests/test_tty*`.
- Audit date: 2026-12-29.
- Blindness: no files outside the snapshot and the report path were read or listed; no audit/acceptance notes exist or were sought. No file in the snapshot was modified. No build, test, or probe was executed.

## Method

1. Read `.agents/skills/tty-audit/SKILL.md` and followed its method only.
2. Built the file registry from `CMakeLists.txt:359-424`: `BRED4_TTY_SOURCES` (22), `BRED4_TTY_APP_SOURCES` (8), and `src/platform/tty/tty_main.c` = 31 files. No directory glob was used for the registry.
3. Read the high-risk modules first and walked invariants in the skill priority order: I10 (elevated save), I8 (save/recovery truth), I1 (terminal modes/mode gate), I11 (layout/geometry), I6 (output sanitization), I5/I3/I4 (parser/read/write), I2 (signals), I7/I9 (children/waits).
4. Evidence is labelled E2 (full static path) for every scored finding; nothing was executed (no hermetic reproducer was built in this run). Anything not inspected is `not reviewed` or explicitly listed as a partial gap below.
5. Budget: 76 tool calls used (limit 100); stopped when the remaining registry files would need more calls than the budget allowed, and wrote the report from verified evidence.

## Verdict

Seven verified findings: **1×P1, 3×P2, 3×P3** (all E2). The elevated-save root boundary (I10), output sanitization of document/name/message/overlay content (I6), termios/signal lifecycle (I1/I2), and most of the save/recovery state machine hold up under static review. The worst defect is a false-"saved" path in TTY serialization: `BrdSaveStats` is discarded, so unrepresentable-character replacement and UTF-16 odd-tail corruption are saved silently and marked clean, contradicting the documented platform contract (`docs/ARCHITECTURE.md:1623-1628`). Two further P2 gaps affect input liveness (unterminated/oversized OSC/DCS swallows typing) and clipboard truth (unsolicited OSC 52 response accepted; cut acts on unverified publication). Several modules remain not reviewed (font/PDF/renderer helpers, CLI, scan, history, theme, SHA-256, vmem) and are marked as such in the ledger.

## Dynamic baseline

Supplied by the coordinator, not re-run in this read-only audit (the instructions forbid rebuilding/testing):

- Platform: Ubuntu 24.04 (WSL), gcc 13.3.0, cmake 3.28.3.
- Build: Debug build succeeds.
- TTY tests: `ctest -L tty` = 13/13 passed.
- Snapshot tree: read-only, no `.git`.

## Findings

### TTY-1 — [P1][E2] Save discards `BrdSaveStats`: silent '?' replacement / UTF-16 odd-tail corruption with false "saved"

- **Invariant:** I8 (save truth; `BrdSaveStats.unrepr_count`/`odd_tail_shifted` must be checked before `mark_saved`).
- **Platform:** Linux and macOS (TTY front end; logic shared by all TTY saves).
- **Location:** `src/platform/tty/tty_session.c:607-622` (`session_serialize_write`), `src/platform/tty/tty_session.c:747-750` (`tty_session_elevate_answer`), `src/platform/tty/tty_session.c:573-584` (`session_saved_commit`), `src/platform/tty/tty_session.c:643-666` and `:771-776` (commit call sites). Contract: `src/core/brd_save.h:7-17,26-32`; `docs/ARCHITECTURE.md:1623-1628`.
- **Summary:** Both serialization paths declare `BrdSaveStats stats` and pass it to `brd_doc_serialize()`, then never read it. `session_handle_write`/`tty_session_elevate_answer` proceed straight to `session_saved_commit()`, which sets `saved_once`, calls `brd_doc_mark_saved()`, and `tty_recovery_drop()`. `brd_save.h` explicitly says replacements are "counted in stats — the save layer toasts them"; `docs/ARCHITECTURE.md` says TTY-class platforms must warn for `odd_tail_shifted` and toast `?` replacements (Windows/Mac do).
- **Scenario:** (a) Open a UTF-8 document containing Cyrillic or emoji, Save As, cycle the encoding row to ASCII/Latin-1 (the Save As dialog offers every `brd_enc_list()` entry via `enc_step`, `tty_prompt.c:845-859,935-953`), and save. Core writes `?` bytes (`brd_save.c:106` counts them) and reports `unrepr_count > 0`; TTY displays no warning, marks the document clean, drops the recovery snapshot, and keeps the old encoding state only on disk. Closing and reopening loses the original characters. (b) Open a UTF-16 file with a raw escape (`U+DC00..U+DCFF`) at an odd tail position, edit near it, Ctrl+S. With `odd_tail_shifted`, the written file's UTF-16 alignment is shifted; TTY reports a normal save, marks it clean and deletes recovery; the next open decodes corrupted text. This is a false-"saved" plus data corruption path.
- **Why tests don't catch it:** TTY tests never assert `BrdSaveStats` or warning text. `tests/test_tty_app.c:1012-1061` (`SaveAsOptionsEncodingBomEol`) saves ASCII `"abc"` as UTF-16 (representable); `test_tty_recovery.c:123` only uses a local `BrdSaveStats` variable in a test helper. No TTY test exercises unrepresentable characters or `odd_tail_shifted`.
- **Fix direction:** Return `BrdSaveStats` from `session_serialize_write` to `session_handle_write` and the elevated path; after the write succeeds and before/with `session_saved_commit`, emit the documented non-modal notice for `unrepr_count > 0` and a prominent warning (and recovery/dirty policy decision) for `odd_tail_shifted`. The elevated path already serializes in `tty_session_elevate_answer` and must check the same stats before marking saved.

### TTY-2 — [P2][E2] Cut deletes on an unverified/absent external clipboard publication

- **Invariant:** I8 (Cut must not delete until the text reached the clipboard; OSC 52 success only by a verifiable signal) and I6 (OSC 52 payload/publish success without unverified "success").
- **Platform:** Linux and macOS.
- **Location:** `src/platform/tty/tty_app.c:66-80` (`clip_publish`), `:82-89` (`env_clip_set`), `src/platform/tty/tty_clip.c:204-208` (`tty_clip_osc52_publish_ok`), `src/platform/tty/tty_clip_exec.c:279-328` (`probe_ready`/`exec_write`), `src/core/brd_edit_clip.c:81-103` (`brd_edit_cut`), `src/platform/tty/tty_keys.c:96,397-401`.
- **Summary:** `clip_publish` decides `osc` solely from payload size (`<=256 KiB` default), writes the OSC 52 sequence while ignoring `write_out()`'s return value, then calls `tty_clip_exec_write()`. The only notice is `if (!osc && !exec)` and even then it is emitted after `tty_clip_set` has succeeded. `env_clip_set` returns `true` whenever the in-session store allocated, so core `brd_edit_cut` sees `packed == true` and deletes the selection (`brd_edit_clip.c:97-102`). No terminal acknowledgement, `?` refusal check, or helper exit status gates the delete.
- **Scenario:** A terminal that ignores OSC 52 (Linux console, xterm with clipboard ops disabled, tmux without `set-clipboard`, some terminals) on a host with no clipboard helper installed (`pbpaste`/`xclip`/`xsel`). Select text and press Ctrl+X. `osc == true` by size; `write_out` succeeds locally even though the terminal discards the sequence; `exec` probe finds no tool and returns false; because `osc` is true, no notice is shown. `env_clip_set` returns true, the selection is deleted from the document, and the text exists only in br4's in-process store. A paste in another application yields nothing; on exit or next copy the store is gone. If the selection is >256 KiB, a notice ("selection too large for the terminal") is produced, but the cut still deletes because `env_clip_set` already returned true. This is exactly the destructive-step case the severity table says to raise from P3.
- **Why tests don't catch it:** `TtyApp ClipboardRoundTrip`, `CopyEmitsOsc52AndPasteUsesResponse` (`tests/test_tty_app.c:655,2215`) use fake ops/exec backend seams and assert the in-session store/OSC write, not cut retention on publication failure; no test asserts no delete when both publication paths fail.
- **Fix direction:** Make `clip_publish` return a verifiable result: OSC 52 is not a confirmable success channel (at minimum, treat it as attempted, not succeeded), and `tty_clip_exec_write`'s exit status is authoritative when available; return `false` from `env_clip_set` (so core cut keeps the text) unless either a helper exited 0 or an explicit terminal-accepted signal is available. Unify the OSC/exec size limit and surface the real reason (size vs unavailable helper vs no terminal support).

### TTY-3 — [P2][E2] Unterminated/oversized OSC (and DCS/APC/PM/SOS) swallows keyboard input indefinitely

- **Invariant:** I5 (incomplete/unknown sequences recover; unclosed OSC and OSC overflow must not swallow input forever) and I3 (partial CSI/SS3/OSC/Alt-UTF-8 are not resolved as text, but must not disable the input path).
- **Platform:** Linux and macOS.
- **Location:** `src/platform/tty/tty_decode.c:625-635` (ESC `]`/`P`/`X`/`^`/`_` start), `:645-671` (OSC collection), `:553-565` (`osc_skip`), `:567-577` (`str_skip`), `:797-803` (`tty_decode_flush`), `src/platform/tty/tty_app.c:439-462` (`app_idle_ms`).
- **Summary:** Two related paths in the decoder never time out and have an overflow-terminator bug:
  1. `seq_osc`/`str_skip` has no deadline in the decoder and `app_idle_ms` has no fast/idle entry for them; `tty_decode_flush` only resolves a lone ESC. Once `ESC ]` (e.g., Alt+`]`, which terminals send as `ESC ]`) or `ESC P` (Alt+P) is seen, every subsequent typed byte is appended to the OSC/DCS buffer (or skipped by `str_skip`) with no events emitted. Only BEL (`Ctrl+G`), raw `0x9C`, or `ESC \` (Alt+`\`) ends it; before that the editor ignores all keyboard input.
  2. When an OSC payload exceeds `BRD_TTY_OSC_MAX` (8 MiB), the byte that triggers `!osc_byte()` sets `osc_skip = true` unless it is BEL (`tty_decode.c:654-661`). If that trigger byte is the raw C1 ST `0x9C`, the terminator is consumed by the branch and `osc_skip` remains armed, so all following input is swallowed until a later BEL/ST. (`0x9C` is explicitly recognized as a normal OSC terminator at `:646-649`, so the path is reachable.) A plain unclosed OSC (`ESC ] 52;c;AAAA` followed by typing) is the simpler trigger.
- **Scenario:** Press Alt+`]` in the editor (or receive a truncated terminal response / a program writing `ESC ] ...` to the tty), then type `hello` and Ctrl+S. No `TEXT`/`KEY` events are produced; the status/caret do not move and the document is not edited until a BEL or ST byte appears (the user has to discover Ctrl+G or Alt+`\`). With an oversized OSC terminated by raw `0x9C`, typing after the terminator is silently discarded until the next BEL/ST. The same applies to `ESC P` DCS via Alt+P.
- **Why tests don't catch it:** `TtyDecode OversizedOscSkipsToTerminator` (`tests/test_tty_decode.c:553-586`) terminates the oversized run with BEL only and asserts the byte after BEL appears; no test covers an unclosed OSC, an OSC/DCS timeout, Alt+`]`/Alt+`P`, or a raw `0x9C` terminator. `FlushKeepsPartialSequence` (`:761`) only checks that flush leaves partial sequences alone for the lone-ESC case.
- **Fix direction:** Add a bounded lifetime/reset for partial `seq_osc`/`str_skip` states (idle deadline or explicit cancellation on the next non-payload input; at minimum never let a partial OSC/DCS disable input forever), and handle terminator bytes before arming skip in the overflow branch (`if (c == 0x07 || c == 0x9C || (c == '\\' && previous ESC))` should drop the run without entering `osc_skip`). Add decoder tests for unclosed OSC/DCS, Alt+`]`, and raw `0x9C` termination.

### TTY-4 — [P2][E2] Unsolicited OSC 52 response is accepted and overwrites the in-session clipboard

- **Invariant:** I5/I3 (late/unsolicted terminal replies must not act as commands or surprise input; "Непрошеный ответ OSC 52 принят — P2, P1 if inserted/executed without user intent").
- **Platform:** Linux and macOS.
- **Location:** `src/platform/tty/tty_decode.c:409-424` (`osc_emit` forwards any `ESC]52;`), `src/platform/tty/tty_keys.c:1256-1282` (`BRD_TTY_EV_OSC52`), especially `:1264-1268`.
- **Summary:** On any decoded OSC 52 event, `tty_keys_event` calls `tty_clip_set(&a->clip, text, text_len, false)` unconditionally, before checking `answer_pending`/`target_ok`. `target_ok` gates only whether the text is pasted immediately. An unsolicited response (no pending paste, or a response arriving after the 300 ms timeout/target switch) still replaces the clipboard store, clears `paste_pending` and `osc52_blocked`, and leaves arbitrary terminal-supplied bytes as the source for the next Ctrl+V.
- **Scenario:** While editing in br4, a terminal emulator or another process with write access to the tty input emits `ESC ] 52 ; c ; <base64> ST` (e.g., a delayed answer to a query made by an earlier program, or tmux/terminal output). With no paste pending, the decoder emits `EV_OSC52`; `tty_keys_event` stores the decoded bytes into `a->clip`. No immediate paste occurs (good), but the user's next Ctrl+V pastes the attacker-supplied text rather than the text they copied; if the text was a command-like payload and the user pastes it into another context, the user may trust it as their own clipboard. If a paste is pending but the target mode/pane changed, the response is still stored and `osc52_blocked` cleared.
- **Why tests don't catch it:** `CopyEmitsOsc52AndPasteUsesResponse`/`PasteFallsBackToExecOnSilence` (`tests/test_tty_app.c:2215,2257`) assert the pending-paste path only; there is no test feeding an OSC 52 response with `paste_pending == false` or after a target switch.
- **Fix direction:** Only accept an OSC 52 payload when a query is actually outstanding (`paste_pending && paste_target_alive`) AND the response was expected (consider matching a request id/timestamp or a short one-shot window). An unsolicited response should be discarded (do not call `tty_clip_set`, do not clear `osc52_blocked`). Keep the response's selection byte check (`c`/`p`/`s`/`0`) if supported.

### TTY-5 — [P3][E2] Clipboard and print helpers are resolved through inherited `PATH` (`execvp`)

- **Invariant:** I7 (children without shell and with explicit `PATH`/argv; clipboard helper without PATH substitution; print contract).
- **Platform:** Linux and macOS.
- **Location:** `src/platform/tty/tty_clip_exec.c:14-18,63-88` (`spawn`, line 83 `execvp`), `:279-328` (`probe_ready`, `exec_read`, `exec_write`); `src/platform/tty/tty_print_exec.c:15-37` (`run_fork`, line 35 `execvp`), `:99-107`; `src/platform/tty/tty_print.c:463-476,496-500` (`argv[0]` `"lp"`, `"lpstat"`).
- **Summary:** Both child launchers use fixed argv but `execvp()`, which searches the process's inherited `PATH`; the child environment is not sanitized (`envp` is inherited) and helper paths are not resolved/validated (unlike sudo, which uses `elev_find_sudo` + `execve` with an explicit `PATH` at `tty_elevate.c:888,945`). The comments acknowledge "resolved through PATH by execvp".
- **Scenario:** Run br4 with a `PATH` containing a writable/attacker-controlled directory before the system bins (e.g., `.` in `PATH` while working in an untrusted directory, a shared build directory, or a misconfigured `PATH`). On the first copy/cut/paste/probe, `xclip`/`xsel`/`pbpaste` is executed from that directory with the user's privileges and receives the clipboard payload on stdin/stdout; on print, `lp`/`lpstat` is executed. No shell is involved, but a planted helper gets code execution and clipboard access.
- **Why tests don't catch it:** Clipboard and print tests install fake backends via `tty_clip_exec_set_backend`/`tty_print_exec_set_backend`; the production `fork`/`execvp` path is never exercised, and no test checks PATH handling.
- **Fix direction:** Resolve helper paths from a fixed list of absolute system locations (validated regular/owner/mode like `elev_find_sudo`), or execute with an explicit sanitized `PATH`/`envp` and `execve`; at minimum reject relative/writable-PATH resolution and document the assumption. Add a test seam for argv[0] resolution.

### TTY-6 — [P3][E2] Tiny geometry computes `CUP`/caret outside the screen and mismatches wrap width

- **Invariant:** I11 (tiny geometry: `rows=1`, `cols` less than gutter + text must not yield negative/zero window or off-screen CUP; UI coordinates stay on screen).
- **Platform:** Linux and macOS (shared layout/render code).
- **Location:** `src/platform/tty/tty_app.c:266-296` (`app_layout`, lines 281-285 `vp.cells` clamp to 4 even when visible text width `cols - gutter` is less), `:311-319` (`tty_app_on_resize` clamps `cols` min 4/`rows` min 1), `src/platform/tty/tty_render.c:450-455` (caret clamped to `vp.cells - 1`, then `+ gutter`), `:987-999` (`CUP` emitted from `caret_row/col`).
- **Summary:** For `cols` in 4..6 with gutter width 3..4, `vp[pane].cells` is forced to 4 after subtraction (or never subtracted when `cols == 4`), while the rendered text area is only `cols - gutter` (0..3) columns; `caret_screen` clamps to `vp.cells - 1 = 3` and adds the gutter, producing `out_col = 6` (CUP column 7) on a 4–6 column terminal. For `rows == 1`, `text_rows` is forced to 1 and text/caret row is `top = 1`, so `render_paint` emits `CUP` row 2 on a 1-row screen (status occupies row 0); split geometry similarly places the second pane/separator beyond tiny heights.
- **Scenario:** Resize an 80×24 terminal to 5×10 or 4×10 while gutter is on (default), create/move the caret: `caret_screen` computes column 6 and `render_paint` writes `ESC[<row>;7H` (outside width 5/4); the terminal clamps or places the cursor on the gutter/invalid position, and wrap layout used `vp.cells = 4` while `fill_row` draws only `cols - gutter` cells, so visual rows/caret disagree. Resize to 1 row: paint emits `ESC[2;<col>H` on a 1-row screen.
- **Why tests don't catch it:** `NarrowTerminalWithGutterSkipsTextMap` (`tests/test_tty_app.c:6133-6182`) actually uses `cols=4` and `gutter` width 5, but asserts only that the long row's cluster map is skipped; it never inspects emitted CUP coordinates or `vp.cells`/caret bounds. Other layout tests use normal widths/heights.
- **Fix direction:** Clamp `vp.cells` to the actual visible width (`max(1, cols - gutter)`), keep a single geometry source shared by `app_layout`, `fill_row`, `caret_screen`, and mouse mapping; suppress/relocate the caret below `rows - 1` when there is no room (or clamp `CUP` to `rows/cols`), and handle the `rows <= 1`/split cases explicitly.

### TTY-7 — [P3][E2] Atomic save silently drops ownership/ACL/xattrs on partial failure

- **Invariant:** I8 (atomic replacement preserves rights/owner/xattr/symlink; failures must not silently change metadata).
- **Platform:** Linux and macOS (POSIX atomic writer).
- **Location:** `src/platform/tty/tty_file_io.c:374-457` (`tty_file_write_atomic_ex`), especially `:432-437` (`fchown` result ignored and `copy_xattrs_best_effort`), `:270-372` (`copy_xattrs_best_effort` ignores every failure).
- **Summary:** The new inode is created with `mkstemp` (owned by the saving user, group per umask/setgid dir), then `fchown(fd, st.st_uid, st.st_gid)` is called with the result discarded (`(void)chown_rc`) and `copy_xattrs_best_effort` swallows open/list/get/set failures. If the saver is not the file owner (e.g., a group-writable file owned by another user), `fchown` fails with `EPERM`; the replacement keeps the saver as owner and the temp's group, so ownership/group change silently. Extended ACLs or user/security xattrs that cannot be set by the non-owner also disappear without an error, and the file is reported saved.
- **Scenario:** `/srv/shared/report.txt` is owned `alice:staff` mode `0660` (plus a POSIX ACL); bob is a member of `staff` and edits/saves it. `mkstemp` creates `bob:<bob-primary-group>`, `fchown` to `alice:staff` fails `EPERM` (ignored), ACL `fsetxattr` fails (ignored), rename succeeds, TTY reports saved and marks clean. The shared file is now owned by bob with a different group and without its ACL; alice's access may be lost and ACL-based restrictions removed.
- **Why tests don't catch it:** `tests/test_tty_file_io.c:155` (`WriteAtomicKeepsMode`) checks only mode as the owner; `:636` (`AtomicWritePreservesXattr`) runs as owner where xattr copy succeeds; no test runs as a non-owner or injects `fchown`/`fsetxattr` failure, and `copy_xattrs_best_effort` has no failure seam.
- **Fix direction:** Treat owner/group preservation and required xattr copying as part of the atomic write contract: if `fchown` is needed and fails, fail the save (or at least report a clear non-success and keep the old file), and make xattr copy report failure (with an explicit policy for unprivileged non-owner saves). Add a seam/test for fchown/fsetxattr failure.

## Needs live check

E3 items (no severity assigned; static review cannot decide):

1. **macOS `poll(2)` on a device descriptor** (`tty_term.c:153-163` waits on stdin via `poll`): verify on macOS 14+ that `poll` on the tty fd reports readable/hangup correctly and that the input loop is not stalled; the skill notes man-page caveat.
2. **SSH disconnect / SIGHUP** on Linux and macOS: verify recovery flush, terminal restore (`raw_leave`, alt-screen off, bracketed/mouse off), and clean exit when the pty disappears mid-session (also check read()/POLLHUP behavior at disconnect).
3. **Elevated save over a real sudo prompt**: verify terminal state around `/dev/tty` prompt and return to raw/alt screen, including `sudo` 1.9.14 `use_pty` default, Ctrl-C/EOF at the prompt, and cancellation while the child holds `/dev/tty`.
4. **OSC 52 through tmux/screen and real terminal emulators**: `set-clipboard` on/off, response terminator style (`BEL`, `ESC \`, raw `0x9C`), tmux blocking/answering, and the 300 ms paste timeout/exec fallback; confirms reachability/impact of TTY-2/TTY-3/TTY-4 in real environments.
5. **Clipboard helper availability/behavior on target hosts** (`xclip`/`xsel`/`pbpaste`, no X display over SSH): confirm whether probe/write fails cleanly and how TTY-2 manifests.

## Suspected

Candidates without a complete/assumed path or with low reachability; no priority assigned:

- **S1** `src/platform/tty/tty_term.c:135-151`: `term_write_out` loops forever if `write(1,...)` returns `0` for a non-empty buffer (`n == 0` is not handled; only `<0`). POSIX tty writes should not return 0 for len>0, so no concrete trigger is shown; add a guard returning `false` to avoid a hangs-on-zero loop.
- **S2** `src/platform/tty/tty_file_io.c:850-871`: `tty_file_make_dirs` creates intermediate components with `0755` and only verifies the final `0700` directory's owner/mode. If `HOME`/`XDG_STATE_HOME` resolves under an attacker-writable parent, that parent can replace the verified directory between the check and later recovery writes (recovery/Doors/DoS); default `~/.local/state` is normally user-owned. Consider verifying each newly created component and refusing group/other-writable ancestors.
- **S3** `src/platform/tty/tty_decode.c:676-680`: in the Alt-UTF-8 sub-state, a non-continuation byte resets the state and increments `i` without emitting that byte, so `ESC D0 a` drops the `a` (and the held lead). This is deterministic for malformed/truncated Alt-UTF-8 input, but requires a malformed sequence or a split/broken read; verify against the intended Alt-UTF-8 contract and emit/resync the unexpected byte rather than discard it.
- **S4** `src/platform/tty/tty_elevate.c:1440-1442`: the root child (`--elevated-save`) receives header/path/payload with blocking `elev_recv_all` and no timeout. Only a peer accepted by the socket-path owner check can connect (same-uid user), and default SIGINT can interrupt the child; if the invoking user stalls the protocol deliberately the root child can block until signaled. Consider a bounded receive timeout on the root side for I9 hardening.

## Referrals

- None proven from core/neighboring platforms in this pass. The core `BrdSaveStats` contract is documented (`src/core/brd_save.h:11-17`), so TTY-1 is a TTY-side violation, not a core defect. `BrdEditEnv.clip_set` (`src/core/brd_edit_state.h:33-42`) documents only the storage bool; the external-publication gap is fixed on the TTY side (TTY-2), not a core referral. No contract gaps found that need a separate referral.

## Coverage ledger

Registry from `CMakeLists.txt:359-424`; statuses are `checked` (scope named) / `n/a` (reason) / `not reviewed`.

| File | Invariants | Status | What was inspected / reason |
|---|---|---|---|
| `src/platform/tty/tty_vmem.c` | I3/I6 | not reviewed | not inspected |
| `src/platform/tty/tty_decode.c` | I1/I3/I5 | checked | whole file: `tty_decode_feed`, `csi_dispatch`, `paste_feed`, `tty_decode_flush`, OSC/UTF-8/ESC/C1 paths |
| `src/platform/tty/tty_paint.c` | I1/I6/I11 | checked | whole file: `tty_paint_diff`, `paint_run`, `paint_sgr`, `tty_paint_cp_safe` |
| `src/platform/tty/tty_clip.c` | I6/I8 | checked | whole file: OSC 52 codec, store, `tty_clip_osc52_publish_ok` |
| `src/platform/tty/tty_term.c` | I1/I2/I3/I4 | checked | whole file: raw enter/leave, read/write, size/winch, wait |
| `src/platform/tty/tty_file_io.c` | I8/I10 | checked | lines 1-2174: read/atomic write/xattrs/locks/elevated helpers/socket/self_exe/sudo; non-Linux stubs after 2176 not inspected |
| `src/platform/tty/tty_file_error.c` | I6 | not reviewed | not inspected |
| `src/platform/tty/tty_diag.c` | I6 | checked | whole file: `tty_diag_sanitize`, `diag_vemit` |
| `src/platform/tty/tty_signal.c` | I2 | checked | whole file: install/restore/suspend/reset child |
| `src/platform/tty/tty_sha256.c` | I10 | not reviewed | not inspected (used by elevated save/tests) |
| `src/platform/tty/tty_elevate.c` | I9/I10 | checked | whole file: wire codecs, `real_run`, `tty_elevate_child_main`, socket/peer/guard/write flow, non-Linux stubs |
| `src/platform/tty/tty_path_hist.c` | I6/I8 | not reviewed | not inspected |
| `src/platform/tty/tty_theme.c` | I6 | not reviewed | not inspected |
| `src/platform/tty/tty_clip_exec.c` | I7/I9 | checked | whole file: `spawn`, `run_read_until`, `run_write`, probe, backends |
| `src/platform/tty/tty_exec.c` | I7/I9 | checked | whole file: wait/reap/kill/timeout |
| `src/platform/tty/tty_scan.c` | I11 | not reviewed | function list only; not inspected |
| `src/platform/tty/tty_cli.c` | I6/I7/I8 | not reviewed | not inspected |
| `src/platform/tty/tty_print.c` | I7/I8/I9 | checked (partial) | `tty_print_to_file/to_printer/default_printer` (400-513); PDF layout/render (1-399) not reviewed |
| `src/platform/tty/tty_print_exec.c` | I7/I9 | checked | whole file: `run_fork`, backend |
| `src/platform/tty/tty_print_font.c` | — | not reviewed | not inspected |
| `src/platform/tty/tty_print_pdf.c` | — | not reviewed | not inspected |
| `src/platform/tty/tty_print_font_blob.c` | — | n/a | generated 2.1 MB font data array; no logic |
| `src/platform/tty/tty_app.c` | I1/I6/I7/I8/I11 | checked | whole file: init/close, install, layout/resize, enter/leave/suspend/resume, iterate, messages, clip_publish |
| `src/platform/tty/tty_menu.c` | I1/I6/I11 | checked (partial) | lines 300-629: run_item/key handling/render_row; item tables, click, dropdown/bar render not reviewed |
| `src/platform/tty/tty_prompt.c` | I1/I6/I8/I11 | checked (partial) | lines 820-1284: save opts/save-as/target confirm/goto; lines 1-819 and 1285-end not reviewed |
| `src/platform/tty/tty_recovery.c` | I6/I8/I9/I11 | checked (partial) | lines 1-1100 and 1238-1530: header/claim/write/scan/cleanup/restore/prompt+list render; lines 1101-1237 (prompt key/labels) not fully reviewed |
| `src/platform/tty/tty_settings.c` | I1/I11 | checked | whole file: settings values/toggle/click/apply/render/about |
| `src/platform/tty/tty_session.c` | I8/I11 | checked (partial) | lines 328-892 and 1155-1424: save/elevate/open/settings load/apply; lines 1-327, 893-1154, 1425-end not reviewed |
| `src/platform/tty/tty_render.c` | I6/I11 | checked | whole file: fill_entry/fill_row/status/gutter/overlays/path_brief/paint |
| `src/platform/tty/tty_keys.c` | I1/I3/I5/I8 | checked | whole file: bind table, actions, confirm/paste/mouse, event dispatch, OSC 52 handling |
| `src/platform/tty/tty_main.c` | I1/I10 | checked | whole file: argv dispatch, tty checks, startup/recovery/enter/leave/exit |

## Checked and clean

- **I10 elevated save (`tty_elevate.c` + `tty_file_io.c:1001-2174`)**: socket directory created `0700`/socket `0600` with owner checks; peer credentials checked on both sides (`SO_PEERCRED` uid 0 in parent, expected socket owner in child); header sizes static-asserted and path/requested/payload/hash bounds validated; canonical paths validated UTF-8/no NUL; trusted directory walk uses `openat` + `O_NOFOLLOW` and root-owned non-group/other-writable dirs; target regular/no-hardlink/no-special-bits/mode/immutable/xattr checks; baseline ident rechecked before rename; temp `O_EXCL|O_NOFOLLOW` 0600, fsync, hash verify, fchown/fchmod/xattr copy/verify, `renameat`, dir fsync, parent nonce/payload/final-shape checks and readback; failure paths clean temp/socket and preserve old file. No I10/I9 defect found beyond Suspected S4.
- **I6 output sanitization**: document cells in `fill_entry` (safe `cmp`/caret notation for C0/DEL/C1, escapes as `×`, cluster `seq` cannot carry controls due to `brd_cluster_next` boundaries); statusline/messages/path/search query through `tty_render_text_utf8` (`tty_render.c:705-792`); overlay labels via `tty_render_text_out`; recovery/menu paths through `path_brief` + `text_utf8`; diagnostics through `tty_diag_sanitize`; OSC 52 payload base64-only. No untrusted C0/DEL/C1 emission path found in the reviewed sources.
- **I1/I2 terminal lifecycle**: `term_raw_enter` saves original termios once, verifies via `tcgetattr` (any partial `tcsetattr` failure restores), installs SIGWINCH; `leave_screen` disables bracketed/mouse/alt before `raw_leave`; suspend/stop goes through `leave_screen`, resume through `enter_screen`; signal handlers only store `volatile sig_atomic_t`, SIGPIPE ignored in app and default in children; SIGHUP/TERM/INT path flushes recovery and leaves screen.
- **I5/I3 decoder basics (excluding TTY-3/TTY-4)**: split UTF-8 hold, ESC ESC as separate keys, CRLF→one Enter, NUL→Ctrl+Space (not Ctrl+backtick), CPR `CSI R` not F3, SGR/X10 mouse parsing, bracketed paste closer split, idle flush only lone ESC, oversize CSI recovery; `tty_decode_flush` behavior matches the "only lone ESC" contract.
- **I8 save/recovery (excluding TTY-1/TTY-2/TTY-7)**: recovery directory `0700` owner check, containers 0600 atomic rename, lock/scan/live detection, restore/delete claim; `NOT_DURABLE` keeps document dirty and reports recoverable failure; Save As existing-target confirmation; disk baseline check before Ctrl+S/Save As; quit-confirm save failure does not clear dirty; recovery drop after successful save; elevated result classification/commit only on OK/UNVERIFIED; `BrdSaveStats` gap is TTY-1.
- **I1 mode gate/I11**: modal key handling; paste allowed only NONE/PROMPT; mouse inert outside text rect and in CONFIRM/MENU/SETTINGS/PROMPT; gutter width formula `max(3,digits+1)` and growth relayout; settings apply and gutter mismatch relayout; Go To clears selection/block (`brd_edit_goto_line`); shrink reveals active caret; tiny-geometry exception is TTY-6.
- **I4/I7 primitives**: short/EINTR/EPIPE handling in render writes (failure stops loop and flushes recovery); children via fork/exec no shell, `_exit(127)` on exec failure, `setpgid`, reaped, bounded waits/kill; clipboard/print stdin/stderr isolation, fd closing; `tty_file_write_atomic_ex` symlink resolution/atomic temp+fsync+dir fsync and NOT_DURABLE reporting; exceptions are TTY-5/TTY-7.

## Not reviewed

- Files wholly not reviewed: `tty_vmem.c`, `tty_file_error.c`, `tty_sha256.c`, `tty_path_hist.c`, `tty_theme.c`, `tty_scan.c`, `tty_cli.c`, `tty_print_font.c`, `tty_print_pdf.c`.
- `tty_print_font_blob.c` is `n/a` (generated data).
- Partial gaps: `tty_file_io.c` non-Linux stubs (2176+); `tty_recovery.c` 1101-1237; `tty_session.c` 1-327, 893-1154, 1425-end; `tty_prompt.c` 1-819, 1285-end; `tty_menu.c` 1-299, 630-end; `tty_print.c` 1-399.
- Tests: inspected only targeted areas (`test_tty_decode.c`, `test_tty_app.c`, `test_tty_file_io.c`, test-name lists); other `tests/test_tty*` files were not audited.
- No GUI/VM/tty live runs were performed (read-only audit; build/test baseline supplied).

## Severity × evidence

| | E1 Executed | E2 Traced | E3 Live | Suspected (unscored) | Total |
|---|---:|---:|---:|---:|---:|
| **P1** | 0 | 1 | 0 | — | 1 |
| **P2** | 0 | 3 | 0 | — | 3 |
| **P3** | 0 | 3 | 0 | — | 3 |
| **Total** | 0 | 7 | 0 | 4 | 7 scored |

## Top 3

1. **TTY-1 (P1, I8)** — TTY saves ignore `BrdSaveStats`; silent `?` replacement and UTF-16 odd-tail corruption are marked clean and recovery is dropped (false "saved").
2. **TTY-2 (P2, I8/I6)** — Cut deletes the selection when external clipboard publication is unavailable/unverified; OSC 52 is treated as success by size only and helper failure is hidden whenever `osc` is true.
3. **TTY-3 (P2, I5)** — Unterminated/oversized OSC/DCS (including Alt+`]` / Alt+`P`) and the raw-`0x9C` overflow bug swallow keyboard input until a rare terminator byte, leaving the session apparently dead.

## Tests / tools

- **Baseline (supplied, not run):** Ubuntu 24.04 WSL, gcc 13.3.0, cmake 3.28.3, Debug build succeeds, `ctest -L tty` = 13/13 passed.
- **Hermetic reproducer for TTY-1:** TTY app test using existing `FakeOps`/temp dir: open/append non-ASCII text, `TTY_ACT_SAVE_AS` → cycle `save_opts.encoding` to a 1-byte encoding (`BRD_ENC_ASCII`/`BRD_ENC_LATIN1`) → save; assert a warning/notice is emitted and inspect `BrdSaveStats.unrepr_count` via a seam (or core fixture with a raw escape and odd tail for `odd_tail_shifted`). No new seam required for core serialization if testing with core fixture.
- **Hermetic reproducer for TTY-2:** `fake_ops` capture write buffer, `tty_clip_exec_set_backend(read_false, write_false)` and force `tty_clip_osc52_publish_ok` false/true; select text → `TTY_ACT_CUT`; assert document selection is retained when both paths fail and notice text distinguishes cause.
- **Hermetic reproducer for TTY-3/TTY-4:** feed decoder fixtures (`ESC ] 52;c;AAAA` without terminator, `ESC ]` + printable, 8 MiB + raw `0x9C`, `ESC P` DCS) via `tty_decode_feed/pop`; feed `EV_OSC52` into app with no pending paste and assert `clip` is not replaced; existing `tests/test_tty_decode.c` helpers (`rec_run`, split-invariance fixtures) are the right seams.
- **Hermetic reproducer for TTY-5/TTY-6/TTY-7:** unit-test helper path resolution with a temp PATH (or inspect argv[0] after a seam); fake geometry `cols=4/5/6, rows=1` and assert emitted `CUP` coordinates ≤ screen and `vp.cells` equals visible width; add debug failure hooks for `fchown`/`fsetxattr` (existing `tty_file_debug_*` pattern) and assert atomic save fails/preserves metadata.
- **Tools used:** read-only `Read`/`rg` over the snapshot only; no build, test, probe, or file creation outside the report path; no memo/log edits (per task restrictions).
