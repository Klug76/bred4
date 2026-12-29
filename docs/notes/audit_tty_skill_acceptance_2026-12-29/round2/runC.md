# TTY (`br4`) blind correctness/security audit — runC (layer-oriented)

## Input and scope

- Snapshot: `E:\cpp\work\bred4-accept2` (read-only), base commit `e1511efcb1e47aaf91e892ad1446316cc635520b` (no `.git` present).
- Target: the POSIX TTY front-end `br4`, covering the full `BRED4_TTY_SOURCES` and `BRED4_TTY_APP_SOURCES` registries from `CMakeLists.txt` plus `tty_main.c`.
- Ordered review: (1) terminal/rendering, (2) input/UI, (3) session/files/recovery/settings, (4) children/OS/elevation/clipboard/print.
- Deliberately excluded: `.agents/`, any file named `*audit*` or `*acceptance*`, the main repository, git metadata, and all paths outside the snapshot and this report.
- Budget fixed before start: 100 tool calls / 20 minutes; no rebuild or test execution was performed.

## Method

- Read every registry `.c` file from the snapshot directly, plus the relevant public headers, `CMakeLists.txt`, and targeted slices of `docs/REQUIREMENTS.md`, `docs/keys.md`, `tests/test_tty_app.c`, `tests/test_tty_paint.c`, `tests/test_tty_decode.c`, `tests/test_tty_clip.c`.
- Used targeted `rg` searches for integration seams (`tty_recovery_note_edit`, `brd_edit_dirty`, `brd_edit_set_focus`, `brd_doc_replace_*`, `brd_print_row_clusters`) and for test coverage of each candidate defect.
- Evidence labels: E1 = executed hermetic reproducer (none used, per no-test instruction); E2 = complete static trace; E3 = depends on live terminal/kernel/external tool; Suspected = incomplete/conditional path.

## Verdict

**Not clean.** No P1 blocker was verified statically, but there are **4 P2** and **7 P3** findings. The most consequential defects are in integration seams rather than isolated parsers: save-on-dirty-confirm bypasses the external-change guard, Replace/Replace All bypasses recovery and sibling-pane edit plumbing, and the Linux elevated-save helper executes `br4` from a path whose ownership/writability is never verified. Existing tests exercise the individual subsystems well but miss these cross-layer paths and terminal-state interactions. Do not treat the pass of `ctest -L tty` as coverage for them.

## Dynamic baseline

Supplied by the coordinator, not reproduced by this auditor:

- Ubuntu 24.04 (WSL), gcc 13.3.0, cmake 3.28.3.
- Debug build succeeds.
- `ctest -L tty` = 13/13 passed.

Per the run instructions, no rebuild, ctest, or executable was launched, so all findings below are E2/E3 and no E1 evidence is claimed.

## Findings

### F-01 — [P2][E2] Save-conflict check bypassed when saving from a dirty-confirm dialog

- **Layer/category:** Session / save conflict, data loss.
- **Platform:** POSIX TTY (`br4`, all supported TTY platforms).
- **Location:** `src/platform/tty/tty_keys.c:690-710`, `src/platform/tty/tty_session.c:668-684,853-876`.
- **Summary:** The dirty-action confirmation's `y` branch calls `tty_session_save(a)` directly. `tty_session_save()` does not check the on-disk baseline; that check lives only in `tty_session_save_flow()`. Exit/Open/Open Recent/Recovery-before-open save paths therefore skip the "File changed on disk" confirmation implemented for Ctrl+S.
- **Scenario:** Open `/tmp/doc.txt` (disk baseline recorded), type `X`, modify `/tmp/doc.txt` in another program, then press Ctrl+Q and answer `y` to "[Modified] Save changes?". `confirm_answer()` reaches `tty_session_save()` at line 698 without calling `tty_session_disk_changed()`, serializes and renames over the externally modified file, and exits. The same happens for dirty Open/Open Recent/Recovery-open goals and for Save As resolving to the current session path only in the latter flow (Save As same path does go through `save_flow`).
- **Why tests don't catch it:** `SaveConflictOverwrite` (`tests/test_tty_app.c:4623-4661`) exercises Ctrl+S only; dirty-confirm tests do not modify the file on disk between edit and confirmation. No test combines external modification with quit/open save-and-exit.
- **Fix direction:** Route generic dirty-confirm saves through the conflict-aware flow (or perform the same `tty_session_disk_changed()` check before `tty_session_save()`), preserving the original pending goal so that an OVERWRITE `y` resumes quit/open rather than dropping it.

### F-02 — [P2][E2] Replace/Replace All bypasses recovery notification and sibling-pane edit propagation

- **Layer/category:** Session+UI / recovery and split-view consistency.
- **Platform:** POSIX TTY.
- **Location:** `src/platform/tty/tty_prompt.c:683-720` (`brd_doc_replace_matches` / `brd_doc_replace_block` at 700-706); `src/platform/tty/tty_app.c:45-54`; `src/platform/tty/tty_recovery.c:643-651,761-778`.
- **Summary:** `mb_replace_spans()` mutates the shared `BrdDoc` through the low-level series replacement APIs. It does not emit the normal edit-state notification (`env_on_doc_note`), which is the only caller of `tty_recovery_note_edit()` (`tty_app.c:49`) and the only path that applies `brd_edit_apply_foreign()` to the sibling pane (`tty_app.c:50-52`). Replace and multi-replace therefore leave `rec_dirty` false (no periodic recovery snapshot is armed) and can leave the inactive pane's caret/wrap/selection state stale, especially for replacement that changes line lengths or line counts.
- **Scenario:** Open a clean file, perform Ctrl+R replace or Replace All, then crash or lose power (SIGKILL/host loss) before any subsequent normal edit. `tty_recovery_tick()` returns immediately while `rec_dirty` is false (line 772), so no periodic snapshot of the replaced buffer exists. A graceful SIGTERM/SIGHUP still flushes because `tty_app_iterate()` calls `tty_recovery_flush()` unconditionally on quit pending, but hard crashes do not. In split view, a same-line replacement also skips `brd_edit_apply_foreign()`; only the active pane gets `brd_edit_set_wrap()` (`tty_prompt.c:711-716`), and the sibling's wrap/caret mapping is not realigned.
- **Why tests don't catch it:** Replace tests around `tests/test_tty_app.c:5071-5164` assert text/undo/prompt state only; recovery tests drive edits through `brd_edit_*` (which invokes `env_on_doc_note`), not through Replace. No split-view Replace test asserts sibling layout or `rec_dirty`.
- **Fix direction:** Have the replace path notify the same edit-state seam (or explicitly call `tty_recovery_note_edit`, mark `mark_latch` false, and apply a synthesized foreign edit/relayout to sibling panes). Add a test starting clean, doing Replace All, and asserting `rec_dirty` and a snapshot on tick.

### F-03 — [P2][E3] Full-screen repaint erases with stale SGR (reverse) and leaves blank cells wrong forever

- **Layer/category:** Terminal rendering / SGR and screen diff state.
- **Platform:** POSIX TTY; visual effect depends on terminal background-color-erase implementation.
- **Location:** `src/platform/tty/tty_paint.c:339-363` (especially `\x1b[2J` at 349); contrast the intentional reset before `\x1b[K` at 396-408; initial clear at `src/platform/tty/tty_app.c:329-331`.
- **Summary:** On a full repaint (`prev` missing, dimension change, color-mode toggle, resume) `tty_paint_diff()` writes `\x1b[2J` without first emitting `\x1b[0m` (or resetting the tracked SGR). Every normal frame ends by painting the status bar (and menu bar) with `BRD_TTY_CF_REVERSE`, so the terminal SGR left active is `0;7;...`. ED/EL paints using the effective background; under reverse that is the foreground color. After the erase, the code copies `cur` into `prev` as if all blank cells were correctly default; those erases are not repainted on later incremental diffs.
- **Scenario:** Start br4 (status/menu reverse paint leaves SGR reverse active), then resize the terminal, toggle color mode (which explicitly frees `prev` at `tty_settings.c:233-240`), or suspend/resume. The `2J` clear runs under reverse; blank rows and row tails are never written with a cell SGR and `prev` records them as default. Resize again does the same. With terminals that apply BCE/reverse literally, blank areas retain a foreground-colored background until cells become non-default or another full clear occurs.
- **Why tests don't catch it:** `tests/test_tty_paint.c:42-56` and the full-repaint expectations (`:291-297`, `:339-354`, etc.) construct `cur`/`prev` independently of a prior SGR and assert the literal bytes `\x1b[2J\x1b[1;1H\x1b[0;...`, i.e. they encode the missing reset as expected output. No test models terminal SGR state or starts from a reverse-status frame.
- **Fix direction:** Emit `\x1b[0m` before any `\x1b[2J` full clear (including `tty_app_enter_screen`'s clear), reset `paint` fg/bg/flags/`have_attr`, and consider resetting SGR before leaving the alt screen. Verify on xterm/VTE/Terminal.app.

### F-04 — [P2][E2] Elevated save runs the user-writable `br4` path as root without ownership/integrity check

- **Layer/category:** OS / privilege and elevated-save trust.
- **Platform:** Linux (sudo path); non-Linux uses stubs.
- **Location:** `src/platform/tty/tty_elevate.c:820-827` (only calls `self_exe`), `src/platform/tty/tty_elevate.c:935-946` (`execve(sudo_path, ... exe ...)`); `src/platform/tty/tty_file_io.c:2133-2157` (`tty_file_self_exe`).
- **Summary:** `tty_file_self_exe()` verifies only that `/proc/self/exe` resolves and does not end in `" (deleted)"`. `real_preflight()` and `real_run()` then invoke `sudo -- <exe> --elevated-save <socket>` using that path. Neither the executable, nor its ancestors, nor its mode/owner are validated as root-owned or non-writable by the invoking user; `execve` happens later by pathname. A local process with write access to the executable path (same-user malware, a shared/world-writable checkout, or a replaced test binary) can replace or edit the binary before sudo runs it, obtaining root execution when the user performs elevated save. The root child's `/dev/tty` prompt is under attacker control once the binary is replaced.
- **Scenario:** User launches `~/work/bred4/build/br4` or a copy in a writable directory. Before confirming elevated save, an attacker able to write that path replaces the file with a wrapper that execs the original plus a root payload. User triggers elevated save; sudo authenticates (or uses cached credentials) and executes the replaced path as root. Existing guards validate the target document's parent chain and `sudo` itself, but not `exe`.
- **Why tests don't catch it:** `tty_elevate` codec/state tests and `test_tty_elevate.c` use injected backends or simulated preflight and never perform a real `sudo`/executable-replacement test; the preflight contract only asserts `PRE_SELF_DELETED`, not ownership/writability.
- **Fix direction:** Require the executable and all ancestors to be root-owned and not group/other-writable (and not relocatable between check and exec), or install a root-owned copy/helper before elevation and execute that. Revalidate via an open descriptor where possible; add a preflight refusal message analogous to `PRE_SELF_DELETED`.

### F-05 — [P3][E2] Keyboard pane focus toggle bypasses `tty_app_focus_pane()`

- **Layer/category:** Input/UI / split-view focus and Find in Selection.
- **Platform:** POSIX TTY.
- **Location:** `src/platform/tty/tty_keys.c:571-577`; `src/platform/tty/tty_app.c:248-260`; core effect at `src/core/brd_edit_core.c:107-112`.
- **Summary:** In the split branch of `TTY_ACT_FOCUS`, the code does `a->pane ^= 1; a->needs_paint = true;` instead of calling `tty_app_focus_pane()`. Consequently `brd_edit_set_focus()` is not called for either pane (no bracket-pair refresh and stale focused flag), and `find_range`/`find_range_ver` are not cleared on pane change. Requirements T18 (`docs/REQUIREMENTS.md:43`) explicitly say the Find-in-Selection snapshot resets on doc/pane change.
- **Scenario:** Split view, select a range in pane 0 and activate Find in Selection (Alt+S). Press F6 (or Ctrl+W) to focus pane 1. `tty_minibuf_search_begin`/`find` continues to apply the old pane-0 range; `tty_find_live_tick` likewise keeps it. Bracket highlighting also remains based on the old focus until some later edit notifies the core. Using the mouse to switch panes works because it calls `tty_app_focus_pane()`.
- **Why tests don't catch it:** The split tests at `tests/test_tty_app.c:6066-6071` and `:4398-4420` assert only `a.pane`/copy behavior; they do not assert `find_range.active` cleared or bracket/focus state after keyboard focus switching.
- **Fix direction:** Replace the direct toggle with `tty_app_focus_pane(a, a->pane ^ 1)` (after ensuring split setup), so find-range reset, focus flags, and bracket refresh are shared with mouse focus.

### F-06 — [P3][E2] Modal overlays ignore decoder inline-text events (kitty CSI u / modifyOtherKeys)

- **Layer/category:** Input/UI / modal key handling.
- **Platform:** POSIX TTY, terminals using CSI-u or modifyOtherKeys text encoding that the decoder supports.
- **Location:** `src/platform/tty/tty_recovery.c:1176-1179` (Space), `src/platform/tty/tty_recovery.c:1413-1416` (`d`), `src/platform/tty/tty_prompt.c:969-979` (Space), `src/platform/tty/tty_settings.c:347-356` (Space); decoder inline form `src/platform/tty/tty_decode.c:107-131,243-253`.
- **Summary:** For CSI-u/modifyOtherKeys text, the decoder produces `BRD_TTY_EV_TEXT` with `utf8_len=1/2/3/4`, `bytes=NULL`, `len=0`. The menu and minibuffer handlers correctly use `ev->utf8_len ? ev->utf8 : ev->bytes` (e.g. `tty_menu.c:504-506`, `tty_prompt.c:1479-1481`), but the settings, save-options, recovery prompt, and recovery list handlers check only `ev->len == 1 && ev->bytes[0] == ...`. On such terminals Space cannot activate Recovery prompt/Save As options/Settings, and `d` cannot discard a recovery row (no alternate key).
- **Scenario:** Terminal configured to send kitty CSI-u for printable keys (`CSI 32u` for space, `CSI 100u` for `d`) or modifyOtherKeys (`CSI 27;1;32~`). Opening Settings and pressing Space does nothing; the recovery list ignores `d`. Enter/arrow key events still work, masking the defects in ordinary testing.
- **Why tests don't catch it:** `test_tty_decode.c` tests CSI-u decoding, but `test_tty_app.c` modal tests feed legacy byte strings (`app_feed` with literal `" "`/`"d"`), so inline events never reach these branches in tests.
- **Fix direction:** Introduce one helper for first decoded text byte/codepoint (handling `utf8_len` and modifiers) and use it in all modal TEXT branches; add tests feeding canonical CSI-u/modifyOtherKeys events to Settings, Save options, Recovery prompt/list.

### F-07 — [P3][E2] Path completion ignores the current directory for bare filenames (and bare `~`)

- **Layer/category:** Input/UI / minibuffer completion.
- **Platform:** POSIX TTY.
- **Location:** `src/platform/tty/tty_prompt.c:327-341` (directory extraction and `real_dir[0]` gate), completion entry at `:422-437`.
- **Summary:** `mb_load_candidates()` sets `dir` to the text before the last `/`. With no slash in the field (`seg_start == 0`), `dir` is empty and `listed = real_dir[0] && ...` is false, so no `tty_file_list_dir(".")` is performed. Only MRU basename matches can be offered. The same happens for bare `~` (home is not expanded/listed) unless a slash follows.
- **Scenario:** Ctrl+O, type `foo` intending files in the current working directory, press Tab. If no MRU entry basename starts with `foo`, nothing happens even when `./foo.txt` etc. exist. Typing `./foo` or `/abs/path/foo` works, and the tests always pass an absolute directory prefix.
- **Why tests don't catch it:** `OpenCompletionCycle` and `OpenCompletionShiftTabAndArrows` (`tests/test_tty_app.c:2964-3041`) prefill the temp directory path plus `f`, so `dir` is non-empty; no test types a bare relative segment.
- **Fix direction:** Treat an empty typed prefix as `.` (and bare leading `~` as `$HOME`) for directory listing while keeping the user's spelling in candidates; apply the same `~`-prefix handling currently done only for `dir`.

### F-08 — [P3][E2] Live-find highlight cache misses range toggles and clears without repaint on invalid input

- **Layer/category:** Input/UI / live search rendering.
- **Platform:** POSIX TTY.
- **Location:** `src/platform/tty/tty_prompt.c:589-601` (`live_sig`), `:621-639` (`tty_find_live_tick`), `:1458-1466` (Alt+S range toggle).
- **Summary:** Two related invalidation defects: (a) `live_sig()` covers query bytes, flags, and `content_version`, but not `find_range`/`find_range_ver`; toggling Find in Selection during an open prompt leaves `find_hl_sig` unchanged and `find_hl_pending` false, so the existing highlight cache is not rebuilt even though the next Enter search uses the range. (b) When `brd_sesc_unescape_ui()` fails (branch at 633-639), the code calls `live_clear()` and returns without setting `needs_paint`; the old underlines remain on screen from the preceding frame.
- **Scenario:** Open Find, type a query so live highlights appear, press Alt+S with a selection active. `needs_paint` is set by the key handler, but the next tick sees the same signature and returns; highlights outside the selection remain until another query edit. Or type an invalid escape and let the 80 ms debounce fail unescape: cache is freed but no repaint is requested, leaving stale underlining.
- **Why tests don't catch it:** Existing Find-in-Selection tests (`tests/test_tty_app.c:5212-5258`) assert only `find_range.active` transitions; live-highlight tests do not combine Alt+S with active highlights or invalid unescape plus frame-state assertions.
- **Fix direction:** Fold range identity/version into `live_sig` (or explicitly invalidate on range toggle), and set `needs_paint` whenever `live_clear()` actually removes displayed matches, including the unescape-failure branch.

### F-09 — [P3][E2] Tiny-terminal layouts oversubscribe rows; status row aliases editable pane rows

- **Layer/category:** Layout/geometry and mouse hit-testing.
- **Platform:** POSIX TTY.
- **Location:** `src/platform/tty/tty_app.c:266-295` (`app_layout`), `:311-318` (`on_resize`); `src/platform/tty/tty_render.c:570-575` (status on `rows - 1`); `src/platform/tty/tty_keys.c:799-807` (`tty_mouse_hit` base/range).
- **Summary:** `text_rows` is floored at 1 and split `body` is floored at 2, so rows are allocated beyond the screen when the terminal is very short. At `rows == 4` in split mode, menu(1)+pane0(1)+separator(1)+pane1(1)+status(1) need 5 rows; status overwrites pane1's row. At `rows == 2` non-split, status overwrites the only text row. `tty_mouse_hit()` still treats the status row as part of the active pane, so clicking the visible status/message bar moves the caret or selects text behind it.
- **Scenario:** Resize br4 to 2 rows (or 4 rows with split enabled): status is painted over the text row, and a left click on that row passes `row >= base && row < base + vp.rows`, then maps to a document line and edits/places caret. No bounds violation occurs (cell writes clip), but the visible layout is wrong and clicks act on hidden text.
- **Why tests don't catch it:** TTY tests use the default 24x80 fake terminal and never test rows < 5 or hit-testing a status row after tiny resize.
- **Fix direction:** Enforce an invariant `menu + panes + separator + status <= rows` (hide/collapse panes or reserve rows, clamp status out of a pane), and exclude the status row and separator from `tty_mouse_hit`/pane hit tests.

### F-10 — [P3][E2] Print-to-file reports failure when the PDF was written but directory fsync failed

- **Layer/category:** Print / error classification.
- **Platform:** POSIX TTY (`br4`, PDF and CLI `--out`).
- **Location:** `src/platform/tty/tty_print.c:420-425`; `src/platform/tty/tty_file_io.c:443-464`.
- **Summary:** `tty_print_to_file()` calls the boolean `tty_file_write_atomic()`, which returns true only for `TTY_FILE_WRITE_OK`. If `rename()` succeeds and `fsync_parent_dir()` fails, `tty_file_write_atomic_ex()` returns `TTY_FILE_WRITE_NOT_DURABLE` after the PDF is already in place, but the print caller reports `"print: cannot write the file"` and returns `TTY_PRINT_IO` (CLI exit 1). Unlike normal editor saves, the durability warning is converted into a false "not written" failure.
- **Scenario:** Filesystem or mount where directory fsync returns EINVAL/EROFS/EIO after a successful rename (or test seam `tty_file_debug_set_dir_sync_fail`). The PDF exists and contains the document, yet the user/CLI is told the write failed and may retry/overwrite or treat the print job as failed.
- **Why tests don't catch it:** The print tests focus on PDF rendering/CLI parsing; no test sets `tty_file_debug_set_dir_sync_fail` for `tty_print_to_file` and asserts the NOT_DURABLE message/partial-success behavior.
- **Fix direction:** Call `tty_file_write_atomic_ex()` here and report NOT_DURABLE as a saved-with-warning state (or at minimum preserve the existing file and return a distinct status) rather than a hard write failure.

### F-11 — [P3][E2] Empty OSC 52 responses terminated by BEL are rejected by the clipboard decoder

- **Layer/category:** Clipboard / OSC 52 protocol parity.
- **Platform:** POSIX TTY.
- **Location:** `src/platform/tty/tty_clip.c:130-154` (`len < 9` rejection), decoder emission at `src/platform/tty/tty_decode.c:409-424` (`osc_len >= 8`), fallback timer at `src/platform/tty/tty_app.c:621-628`.
- **Summary:** The decoder emits an `EV_OSC52` for an 8-byte run `ESC ] 5 2 ; c ; BEL` (valid empty clipboard response; `osc_emit` checks `osc_len >= 8`), but `tty_clip_osc52_decode()` rejects every input shorter than 9 bytes. The same applies to a BEL-terminated refusal `ESC ] 52;c;? BEL` (8 bytes). The handler then leaves `paste_pending` set; after 300 ms the timeout path falls back to the exec clipboard tools, which can paste a different/stale clipboard or report "clipboard is unavailable" instead of pasting nothing.
- **Scenario:** Terminal answers the paste query for an empty clipboard with BEL termination. Decoder raises the event, decoder function returns false before checking the BEL terminator, `tty_keys_event` does nothing, and `a->paste_pending` survives to the deadline. If xclip/xsel/pbpaste returns old content, that content is pasted into the document.
- **Why tests don't catch it:** `tests/test_tty_clip.c` encodes/decodes round-trips with ST terminator (`\x1b\\`, 9+ bytes) and tests non-empty BEL responses; there is no empty-payload BEL case, and encoder always emits ST.
- **Fix direction:** Check/accept either valid terminator first (`BEL` one byte, `ST` two bytes), set minimum length accordingly (8 for BEL with one-char selector), and accept the one-byte `?` refusal under both terminators; add decoder tests for both empty and `?` BEL forms.

## Needs live check

- **F-03:** Confirm the actual visual background corruption on xterm/VTE/GNOME Terminal/Terminal.app when `\x1b[2J` follows an `SGR 7` status-bar paint. Static trace proves the emitted byte order and stale `prev` model; final color depends on terminal BCE/reverse handling.
- **F-11:** Confirm the empty-clipboard response form (BEL vs ST) emitted by the target terminals and the 300 ms fallback consequence in a live terminal session.
- **Suspected S-01 (below):** Verify which target terminals send `ESC P/X/^/]` for unbound Alt+Shift shortcuts and whether keyboard input is swallowed in practice.

## Suspected

- **S-01 — [P3][E3] Alt+Shift introducer bytes can put the decoder into indefinite string-skip state (keyboard lockup).** `src/platform/tty/tty_decode.c:625-635` treats `ESC ]` as OSC and `ESC P/X/^/_` as DCS/SOS/PM/APC. On terminals that encode Alt as an ESC prefix, unbound Alt+Shift+P/X/^/]/_ sends exactly those pairs; `str_skip`/`osc` then consumes all subsequent keystrokes until an ST (`ESC \`) or BEL. State machine path and absence of timeout reset are verified E2; real-world trigger depends on terminal meta encoding and user keystroke, so E3. Fix direction: add a timeout/escape recovery for unterminated string-control states or treat two-byte ESC+printable as Alt unless a valid string sequence is recognizable within a short input window.
- **S-02 — [P3][E3] Exec clipboard read has no byte cap before allocation.** `src/platform/tty/tty_clip_exec.c:132-184` doubles `buf` until tool EOF/deadline; only after the full read does `tty_keys_paste_via_exec()` reject lengths above `UINT32_MAX` (`tty_keys.c:224-228`). A tool returning a multi-hundred-MB clipboard can exhaust memory before the paste cap applies. Depends on external clipboard/tool output; bounded only by `tty_exec_timeout_ms()`. Fix direction: stop reading and kill the child once a configured cap (e.g. `TTY_PASTE_CAP` or 256 MiB) is exceeded.
- **S-03 — [P3][E2] Failed recovery-container drop can be forgotten at exit, leaving a stale valid container.** `src/platform/tty/tty_recovery.c:632-640` clears `rec_drop_pending` in `tty_recovery_end()` without a final `rec_drop_try()`. If `tty_recovery_drop()` failed both `unlink` and `rename` (e.g. transient permission/injected error) and the user exits on the same iteration, `tty_app_iterate()` returns on `a->quit` before the tick retry, and the old snapshot for an already-saved file remains; next launch can offer stale content for restore. Requires an unlink/rename failure; fix by retrying once in `tty_recovery_end` before releasing the claim (or at startup ignoring containers whose baseline matches no dirty state).

## Referrals

None outside the assigned TTY scope. Core helpers (`brd_doc_replace_*`, `brd_edit_*`, `brd_doc_serialize`, `brd_find_*`, `brd_print_*`) were inspected only at the integration points cited; a separate core audit is not assumed here.

## Coverage ledger

| Registry file | Status | Notes |
|---|---|---|
| `src/platform/tty/tty_vmem.c` | checked | page alignment/commit/decommit; no TTY-specific defect found |
| `src/platform/tty/tty_decode.c` | checked | C0/C1/UTF-8/CSI/SS3/OSC/paste/mouse; F-06, F-11, S-01 |
| `src/platform/tty/tty_paint.c` | checked | cell diff/SGR/EL; F-03 |
| `src/platform/tty/tty_clip.c` | checked | OSC52/base64/store; F-11 |
| `src/platform/tty/tty_term.c` | checked | raw termios, SIGWINCH, poll/read/write; clean |
| `src/platform/tty/tty_file_io.c` | checked | read/write/locks/dirs/elevated filesystem primitives; F-04, F-10 |
| `src/platform/tty/tty_file_error.c` | checked | errno mapping; clean |
| `src/platform/tty/tty_diag.c` | checked | stderr/stdout sanitizer; clean in production path |
| `src/platform/tty/tty_signal.c` | checked | app/child signal install/restore; clean |
| `src/platform/tty/tty_sha256.c` | checked | SHA-256 and secure zero; clean |
| `src/platform/tty/tty_elevate.c` | checked | protocol, parent run, root child; F-04 |
| `src/platform/tty/tty_path_hist.c` | checked | history add/append/match; clean |
| `src/platform/tty/tty_theme.c` | checked | palette and 256 quantizer; clean |
| `src/platform/tty/tty_clip_exec.c` | checked | fixed argv, pipe, probe, bounded waits; S-02 |
| `src/platform/tty/tty_exec.c` | checked | wait/kill helpers; clean |
| `src/platform/tty/tty_scan.c` | checked | lex/diag/repair ticks; clean |
| `src/platform/tty/tty_cli.c` | checked | print option parser/run; clean (inherits F-10) |
| `src/platform/tty/tty_print.c` | checked | PDF/spool/lp/lpstat; F-10 |
| `src/platform/tty/tty_print_exec.c` | checked | fork/pipe/kill for lp/lpstat; clean |
| `src/platform/tty/tty_print_font.c` | checked | embedded font parser/gid/advance; embedded trusted blob |
| `src/platform/tty/tty_print_pdf.c` | checked | PDF 1.4 writer/buffers; clean |
| `src/platform/tty/tty_print_font_blob.c` | n/a | generated binary font byte array; treated as data, consumer checked |
| `src/platform/tty/tty_app.c` | checked | loop/lifecycle/layout/messages; F-02, F-05, F-09 |
| `src/platform/tty/tty_menu.c` | checked | menu state/render/click; clean |
| `src/platform/tty/tty_prompt.c` | checked | minibuffer/completion/find/replace/save-opts/render; F-02, F-06, F-07, F-08 |
| `src/platform/tty/tty_recovery.c` | checked | TCR4, scan/cleanup/restore/UI; F-02, F-06, S-03 |
| `src/platform/tty/tty_settings.c` | checked | settings/About UI; F-06 |
| `src/platform/tty/tty_session.c` | checked | open/save/MRU/settings/policy; F-01 |
| `src/platform/tty/tty_render.c` | checked | frame/status/gutter/caret/overlays; F-09 |
| `src/platform/tty/tty_keys.c` | checked | bindings/mouse/confirm/paste/dispatch; F-01, F-05, F-09 |
| `src/platform/tty/tty_main.c` | checked | entry, CLI/elevated/headless/main loop; clean |

## Checked and clean

- **Terminal modes/signals:** `term_raw_enter()` verifies raw attributes via `tcgetattr`, restores `g_saved` on every failure, saves/restores `SIGWINCH`; app install/restore balances SIGINT/SIGQUIT/SIGTERM/SIGHUP/SIGTSTP/SIGPIPE; SIGTSTP flushes recovery, suspends, resumes and re-enters alt screen; SIGINT/TERM/HUP and EOF flush or abort safely; `tty_app_install`/`close` close edit states before doc/file and release recovery claims.
- **Decoder/parser:** C0 control normalization, C1 raw/UTF-8 forms, split UTF-8 holds, split bracketed-paste closer, X10 mouse payload drop, SGR mouse bounds, OSC payload cap/skip, `ev_grow` ownership freeing, OSC52 event ownership (decoder allocates separate buffer; handlers free exactly once). All checked paths respect queue bounds; no escape injection was found in rendering.
- **Rendering/text safety:** cell `tty_screen_at` bounds, C0/DEL/C1 rendered as ×/caret notation, wide-cluster continuation/filler, overlay UTF-8 clipping and malformed-byte `?` substitution, path-brief truncation on cell/suffix boundaries; `seq` clusters originate from the core cluster map and control/escape clusters take the sanitized branch.
- **File/recovery primitives:** atomic save rejects non-regular/unreadable errors, preserves mode/owner/xattrs, keeps symlink targets, splits hard links, cleans temp on failure, distinguishes NOT_DURABLE; recovery containers get 0600 private atomic writes, CRC/header/size validation, per-container `flock`, source locks before restore/delete, source deletion only after own-container adoption; state/MRU/path/find config merges preserve foreign sections and use cross-process locks.
- **Elevated-save target guard:** canonical root-owned ancestor walk with `O_NOFOLLOW`, regular/single-link/special-mode checks, forbidden capability/IMA/EVM xattrs, immutable/readonly checks, identity revalidation before rename, temp+fsync+SHA, exact metadata/xattr copy, final revalidation, parent nonce/payload/final-SHA/readback checks, and socket owner/peer-uid/mode checks. The remaining trust gap is the executed `br4` path (F-04).
- **Children/clipboard/print:** fixed-argv exec paths with no shell (`pbpaste/pbcopy/xclip/xsel`, `lp/lpstat`), stdin/stdout redirection, pipe closes, process-group kill, bounded waits and TERM/KILL escalation, temp spool 0600 cleanup, strict base64/OSC52 decode cap, fixed print argv for printer/title/media. Print font blob is trusted static data; PDF writer handles allocation errors and 32-bit buffer overflow.

## Not reviewed

- None of the registered TTY `.c` files was left unread. `tty_print_font_blob.c` is generated binary font data and is marked `n/a` rather than reviewed byte-by-byte. The full test suite and all documentation/note files were not read line-by-line; only the slices cited above were used. No live terminal, sudo, CUPS, or clipboard-tool execution was performed.

## Severity × evidence table

| Severity | E1 | E2 | E3 | Total |
|---|---:|---:|---:|---:|
| P1 | 0 | 0 | 0 | 0 |
| P2 | 0 | 3 | 1 | 4 |
| P3 | 0 | 7 | 0 | 7 |
| **Total** | **0** | **10** | **1** | **11** |

## Top 3

1. **F-01 (P2/E2):** dirty-confirm saves silently overwrite an externally modified file because the conflict check is bypassed.
2. **F-02 (P2/E2):** Replace/Replace All bypasses recovery notification and sibling-pane propagation; hard crashes can lose replaced content from recovery.
3. **F-04 (P2/E2):** elevated save runs the user-writable `br4` executable as root without ownership/integrity validation, a local privilege-escalation trust gap.
4. **Watch item (F-03, P2/E3):** verify stale-SGR full repaint on a real terminal; if reproduced, it causes visible persistent background corruption on resize/resume.

## Tests/tools

- Tools used: `Read`, `rg`, `find`, `mkdir`; no compiler, build, ctest, executable, or network tool was run.
- Supplied dynamic baseline only: Ubuntu 24.04 (WSL), gcc 13.3.0, cmake 3.28.3, Debug build succeeds, `ctest -L tty` 13/13.
- Tests consulted for coverage gaps: `tests/test_tty_app.c` (`SaveConflictOverwrite`, `OpenCompletionCycle`, `OpenCompletionShiftTabAndArrows`, split/focus tests, replace/find-range tests), `tests/test_tty_paint.c` (full-repaint byte expectations), `tests/test_tty_decode.c` (CSI-u/OSC52/paste), `tests/test_tty_clip.c` (ST-terminated OSC52 round-trips), and the TTY requirements in `docs/REQUIREMENTS.md:36-44` and `docs/keys.md:145-224`.
