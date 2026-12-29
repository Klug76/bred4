# TTY-layer audit of bred4 — run B

## Input

Independent blind audit of the TTY layer of bred4 at historical commit `7d55ede0`, performed only inside `E:/cpp/work/bred4-meta-base`. Scope: `src/platform/tty/**`, `tests/test_tty*`, and core contracts only as needed per the skill boundary rules. No prior audit report was read; no file under `E:/cpp/work/bred4` was accessed. Static source analysis only (no build, no tests, no git).

## Method

- Followed `.agents/skills/tty-audit/SKILL.md`: invariant passes I10, I8, I1, I6, I5, I3/I4, I2, I7, I9, then residual pass, then refutation of each candidate for guards/reachability/`assert`-only reliance.
- File ledger built from `CMakeLists.txt` at this commit: `BRED4_TTY_SOURCES` (9 files), `BRED4_TTY_APP_SOURCES` (7 files), and `src/platform/tty/tty_main.c` (1 file), total 17 translation units; headers were read with their implementations.
- Evidence labels: `E1` executed reproducer, `E2` complete static trace, `E3` live/external check, `Suspected` incomplete path. No tests were run, so no E1 findings; every finding below is E2. E3-origin items are in **Needs live check**.
- Severity axis: P1/P2/P3 per the skill's consequence/reachability table.
- Output restricted by the task to this file. Nothing else in `.meta-out` was listed or read.

## Base

- Commit: `7d55ede0`
- Platform/toolchain: Linux/WSL Ubuntu 24.04, gcc 13.3.0, cmake 3.28.3
- Build baseline: pending in coordinator; this report is static-only.
- Snapshot root: `E:/cpp/work/bred4-meta-base`
- Skill-named modules `tty_recovery`, `tty_elevate`, `tty_exec`, `tty_print*`, `tty_cli`, `tty_path_hist`, `tty_sha256` are absent from this commit's CMake/code; therefore I8 recovery-file/private-mode checks and I10 sudo-UDS checks are not applicable at `7d55ede0` (noted, not counted in the 17-file ledger).

## Verdict

Not ready for a security/reliability release: 2 P1 and 11 P2 findings. The most serious are terminal escape injection through the status line (filename or pasted search query rendered raw) and an unsolicited/late OSC 52 response that pastes clipboard contents without a pending request. Also material: atomic save destroys file mode/owner/symlink semantics and does not fsync the directory; the decoder silently drops input past 32 queued events and misparses `ESC ESC <sequence>` as text; clipboard exec uses `popen` (shell, inherited tty stderr, unbounded wait); SIGPIPE is unhandled and can leave the terminal raw/alt-screen. No control-byte sanitizer exists in paint; rendering relies on per-source cell construction, and several sources do not sanitize.

---

## Findings

### TTY-01 — `[P1][E2]` — I6 — POSIX
- **Location:** `src/platform/tty/tty_render.c:502-523` (`render_status`), `src/platform/tty/tty_paint.c:248-250,256-261` (`paint_run`)
- **Essence:** The status line maps filename/message bytes to cells with `ch == 0 ? ' ' : ch < 0x80 ? ch : '?'`, passing every C0 byte (`0x01–0x1F`, including ESC `0x1B`) into `cell->cp`. `paint_run` emits `cell->cp < 0x80` via `utf8_put` as a raw byte, and because such cells have `seq_len == 0`, `width == 1`, `cp <= 0x7F`, it advances `ccol` and keeps `have_pos = true`; consecutive control/printable bytes are emitted contiguously without a CUP between them. No sanitizer runs on the status path.
- **Scenario:** Open a file whose path contains an escape sequence, e.g. `br4 $'\e]52;c;<b64>\e\\note.txt'` or `br4 $'\e[2J...'`; after `tty_session_open_file` stores the raw path (`tty_session.c:172`, `tty_app_install`), the first status paint writes the whole sequence verbatim to the terminal: OSC 52 clipboard overwrite, clear screen, title change, `?1049l`, cursor moves, etc., all execute. Second trigger: paste `ESC[2J` into the Find prompt (bracketed paste stores raw bytes in `mb.buf`), Enter on a miss sets `a->msg = "not found: <raw query>"` (`tty_prompt.c:428-429`), and `render_status` emits it raw. No user confirmation is involved; opening an untrusted filename is normal usage.
- **Why tests don't catch:** `ttys` tests use ASCII paths and do not assert absence of C0 bytes in the captured output; `Out` assertions search for intentional sequences only.
- **Fix direction:** Make status rendering use a single sanitizing path: map `cp < 0x20`, `0x7F`, `0x80–0x9F` to printable replacements (or reuse `tty_render_text_utf8`) and never put raw C0/C1 bytes into cells; add a test with a path containing `\x1b]52;...`.

### TTY-02 — `[P1][E2]` — I5/I6 (clipboard) — POSIX
- **Location:** `src/platform/tty/tty_keys.c:820-842` (`tty_keys_event` `EV_OSC52`), `src/platform/tty/tty_app.c:312-318` (timeout fallback), `src/platform/tty/tty_clip.c:130-153,184-198`
- **Essence:** The OSC 52 handler never checks `a->paste_pending`. Any decoded OSC 52 response sets `osc52_available = true`, clears `paste_pending`, overwrites the in-session clipboard store, and if `text_len > 0` immediately pastes the payload into the active document (`brd_edit_paste`) or minibuffer (`tty_minibuf_paste`). It also ignores `out_sel` (any selection `p`/`s`/`c` accepted) and treats a refusal `?` as a successful empty clip.
- **Scenario:** (a) Late response: a paste query is sent (`paste_pending = true`), the 300 ms timeout fires in `tty_app.c:312-318`, the exec fallback pastes once and sets `paste_pending = false`; the terminal's answer arrives at 400 ms, is accepted as unsolicited, and pastes the same clipboard text a second time. (b) No user action at all: a stray OSC 52 response from the terminal/multiplexer (or another writer to the tty master) injects clipboard contents into the document or into the Open/Save As prompt, and replaces the internal clipboard (`tty_clip_set(..., false)`). This inserts text without user intent.
- **Why tests don't catch:** `CopyEmitsOsc52AndPasteUsesResponse` always sets `paste_pending` through Ctrl+V before the response; there is no test for an unsolicited or post-timeout response, nor for non-`c` selection or `?` refusal.
- **Fix direction:** Only accept an OSC 52 response while `a->paste_pending` is true; validate `sel == 'c'`; on `?` refusal do not mark the store `has`, clear `paste_pending`, and fall back to exec. Ignore (or drop) responses when no paste is pending.

### TTY-03 — `[P2][E2]` — I6 — POSIX
- **Location:** `src/platform/tty/tty_render.c:98-116` (`fill_entry`), `src/platform/tty/tty_paint.c:248-250` (`paint_run`), core `src/core/brd_cluster.c:53-74`, `src/core/brd_sesc.c:285-295`
- **Essence:** File decoding keeps any byte `< 0x80` as a valid scalar, so C0 controls (other than TAB and line breaks) are literal codepoints in document text. `brd_cluster_next` classifies them as `BRD_CLUSTER_NORMAL`; only `U+DC00..U+DCFF` byte escapes become `BRD_CLUSTER_ESCAPE` (rendered as `×`). `fill_entry` assigns `seq = text + byte_off` for every normal cluster and `paint_run` emits `cell->seq` verbatim. `show_invisibles` only replaces space and `brd_invis_base` codepoints, so it does not help. C1 codepoints (`U+0080–U+009F`) encoded as valid UTF-8 take the same path.
- **Scenario:** Open a text file containing a literal `0x07` (BEL), `0x08` (BS), `0x0B` (VT), `0x0C` (FF), `0x0E`/`0x0F` (SO/SI), `0x1B` (ESC), `0x7F` (DEL), or UTF-8 `C2 9B` (U+009B CSI) / `C2 9D` (OSC). Raw C0/C1 bytes reach the terminal (BEL beeps, SO/SI can shift charset persistently, C1 DCS/OSC can swallow display output on terminals that recognize C1 controls). Note what is mitigated: `paint_run` sets `have_pos=false` after a `seq_len` cell and the next cell (or the frame's final caret CUP) emits `ESC[row;colH`, so a raw ESC is followed by ESC and cannot form a contiguous multi-byte command from file content; `]` text after ESC is separated by CUP. The raw control bytes themselves still reach the terminal (violating "content cannot emit C0/DEL/C1").
- **Why tests don't catch:** `WideAndEscapeClusters` tests `U+DCxx` byte escapes (rendered `×`), not literal C0/C1 codepoints; no test feeds BEL/SO/SI/UTF-8 C1 through paint.
- **Fix direction:** In `fill_entry` (or a paint-level guard), map any `cp < 0x20`, `cp == 0x7F`, and `0x80 <= cp <= 0x9F` to a visible glyph (e.g., `×` or `?`) and clear `seq/seq_len`; do not rely on `show_invisibles`. Add sanitizer tests per source type.

### TTY-04 — `[P2][E2]` — I5 — POSIX
- **Location:** `src/platform/tty/tty_decode.c:38-43,73`, `src/platform/tty/tty_decode.h:73`, `src/platform/tty/tty_app.c:270-283` (`drain_and_dispatch`)
- **Essence:** The decoder event queue is fixed at `BRD_TTY_DEC_EVENT_CAP 32`; `ev_push` silently returns when full. `tty_app.c` calls `tty_decode_feed` on up to 4096 bytes and drains events only after the whole feed returns, so one feed can generate far more than 32 events and all beyond 32 are dropped. The comment "caller drains" is not implementable with the current API.
- **Scenario:** A 4096-byte read containing 33+ newlines (bracketed-paste unsupported by terminal, non-bracketed paste of a >32-line block, or automated input), 33 arrow/mouse sequences, or many C0 keys drops all events past the 32nd; newlines vanish and lines merge, arrow keys are ignored, mouse-drag paths truncate. Split-invariance is violated: feeding the same bytes one per read produces all events, while one read loses the tail.
- **Why tests don't catch:** `SplitFeedInvariant` fixtures contain far fewer than 32 events; app tests feed tiny chunks. No capacity test exists.
- **Fix direction:** Process events incrementally (drain inside the feed loop, or have feed return when the queue is full and resume), or size the queue to at least the worst case of a feed (4096 C0 bytes → 4096 events); never silently discard. Add a test feeding >32 newlines/keys in one chunk.

### TTY-05 — `[P2][E2]` — I5 — POSIX
- **Location:** `src/platform/tty/tty_decode.c:414-435` (`seq_esc` branch), `src/platform/tty/tty_decode.c:529-534` (`tty_decode_flush`)
- **Essence:** When a held ESC is followed by another ESC (`0x1B 0x1B`), the branch treats the second ESC as an Alt-modified character (`ev_text_cp(..., 0x1B, ALT)`) and calls `seq_reset`, consuming two ESC bytes without emitting a key or starting a new sequence. The continuation bytes of the second sequence are then parsed in ground state as printable text.
- **Scenario:** Press Esc then an arrow key so both arrive in one read or within the 16 ms flush window: bytes `1B 1B 5B 41` (Esc, Up). Decoder emits `TEXT ALT ESC` (ignored) and `TEXT "[A"`; `event_text` inserts `[A` into the document (or minibuffer). With Right/Left/Delete/F1/Home the inserted text is `[C`, `[D`, `[3~`, `OP`, `OH`/`[H` respectively. Esc normally cancels selection/quit; instead the document receives garbage. Same with any two ESC-prefixed sequences back to back.
- **Why tests don't catch:** `AltPrefixAndBareEscape` covers `ESC c` and bare ESC; `SplitFeedInvariant` has `ESC c` and bare ESC but no `ESC ESC [ ...` combination.
- **Fix direction:** On ESC inside the `seq_esc` state, resolve the first ESC as an ESC key and restart assembly at the second ESC (`seq_len=1; seq_esc=true`), or explicitly define/handle `ESC ESC` without letting the tail become ground text. Add a hermetic test for `\x1b\x1b[A`.

### TTY-06 — `[P2][E2]` — I5/I3 — POSIX
- **Location:** `src/platform/tty/tty_decode.c:529-534` (`tty_decode_flush`), `src/platform/tty/tty_decode.c:437-450` (`seq_osc` branch), `src/platform/tty/tty_app.c:326-339`
- **Essence:** `tty_app_iterate` calls `tty_decode_flush` on every 16 ms wait timeout, not only for a bare ESC. `tty_decode_flush` emits ESC only when `seq_len == 1 && seq_esc`; otherwise `seq_reset` clears the CSI/SS3/OSC flags and discards any partial CSI/SS3/OSC. For a partial OSC 52, `osc_len`/`osc_buf` are left populated but `seq_osc` is cleared, so the remaining response bytes arrive in ground state and are decoded as normal text.
- **Scenario:** A terminal/multiplexer delivers a large OSC 52 response split across two reads with >16 ms between chunks (ssh/tmux; common for large clipboards). The first chunk seeds `osc_buf`; an idle 16 ms wait flushes and resets `seq_osc`; the rest of the base64 (`...w==` etc.) is emitted as `EV_TEXT` and inserted into the document or prompt, then the terminating `ESC \` is parsed as Alt-`\`. Similarly, an arrow sequence split with >16 ms idle drops its prefix and types the final byte (`A`/`C`/`~`) as text. Heretically reproducible with fake ops: feed partial, step with `wait_rc=0`, feed tail.
- **Why tests don't catch:** `rec_run` feeds split bytes without an intervening flush-timeout, and calls `tty_decode_flush` only once at the end; app tests never interleave a 16 ms timeout inside a sequence.
- **Fix direction:** Keep partial sequences across idle exit (only a lone unfinished ESC is the timeout case per the skill), or store a sequence type and a bounded max age; never let bytes belonging to a dropped OSC/CSI be reinterpreted as ground text. Bound the age of a pending OSC and discard its payload silently.

### TTY-07 — `[P2][E2]` — I8 — POSIX
- **Location:** `src/platform/tty/tty_file_io.c:87-116` (`tty_file_write_atomic`); callers `tty_session.c:223,269,429,450`
- **Essence:** Atomic save creates the replacement with `mkstemp` (mode `0600`), writes/fsyncs, closes (return value ignored), and `rename`s over the target. It never stats the target to copy its mode/owner, replaces a symlink with a regular file (rename replaces the directory entry rather than the target), breaks hard links, and does not fsync the parent directory after rename. Existing file permission/ownership/executable bits are silently changed to `0600`/current euid. New document files are created `0600` rather than usual `0644`.
- **Scenario:** Edit a `0755` shell script with `br4 script.sh; Ctrl+S`: the script becomes `0600`, losing execute bits (and group readability). Edit a symlinked dotfile `~/link -> ~/real`: after save `~/link` is a regular file and `~/real` is stale. `close()` can report delayed write errors (NFS/quota) that are ignored, so `tty_session_save` calls `brd_doc_mark_saved` (`tty_session.c:229-231`) after a potentially failed flush. A crash after rename before directory fsync can lose the rename.
- **Why tests don't catch:** `WriteAtomicRoundTrip` checks only content and temp residue; `WriteAtomicFailureKeepsOriginal` covers rename failure. No mode, symlink, owner, close-error, or dir-fsync test.
- **Fix direction:** Before replace, `lstat`/`stat` target; preserve mode via `fchmod` on the temp fd (and owner via `fchown` when allowed); resolve/preserve symlink or document/refuse symlink replacement; check `close`; fsync the parent directory after rename. Tests with `chmod 0755` and a symlink target.

### TTY-08 — `[P2][E2]` — I2/I4 — POSIX
- **Location:** `src/platform/tty/tty_app.c:43-48` (`app_install_signals`), `src/platform/tty/tty_term.c:76-92` (`term_write_out`)
- **Essence:** The editor installs handlers only for SIGINT/SIGTERM/SIGHUP. SIGPIPE is left at default. `term_write_out` writes to fd 1; when stdout is a closed pipe/socket, `write(2)` raises SIGPIPE and the process is terminated immediately, bypassing the cleanup in `main` (`tty_app_leave_screen`, raw_leave) and losing unsaved edits. There is no EPIPE path either because the process dies before `write` returns; if SIGPIPE were ignored, `term_write_out` would return false and `tty_render_paint` sets `failed/quit`, exiting without a save prompt.
- **Scenario:** `br4 file | head -c 1` with stdin a terminal: `raw_enter` succeeds on stdin, alt-screen/bracketed/mouse are enabled on stdout pipe, after `head` exits the next paint write gets SIGPIPE; br4 dies with default action, terminal remains raw/alt-screen with mouse/bracketed modes enabled, and dirty edits are lost. (The skill requires SIGPIPE ignored in the editor and reset to default in children; if ignored via a handler, `popen` children would inherit SIG_IGN across exec unless reset.)
- **Why tests don't catch:** `WriteFailureStopsTheLoop` uses a fake `write_out` returning false (models EPIPE after return, not a fatal SIGPIPE); no signal/pipe test exists.
- **Fix direction:** Ignore SIGPIPE in the editor (`sigaction(SIGPIPE, SIG_IGN)`), make write failure trigger the normal cleanup and, if possible, save/recovery path; ensure children reset SIGPIPE to SIG_DFL via explicit spawn (not plain `popen` with inherited ignore).

### TTY-09 — `[P2][E2]` — I9 — POSIX (Linux/macOS clipboard tools)
- **Location:** `src/platform/tty/tty_clip_exec.c:53-70,72-111` (`popen_ready`, `popen_read`, `popen_write`), call path `tty_keys.c:147-163`, `tty_app.c:312-318`
- **Essence:** Every clipboard exec operation blocks in `popen`/`fread`/`pclose`/`fwrite` with no timeout, poll, or cancellation path. `popen_ready` drains the probe tool's stdout until EOF and then `pclose` waits for the shell; `popen_read` reads to EOF then `pclose`; `popen_write` can block in `fwrite` if the helper does not consume the pipe. In raw mode the terminal's ISIG is disabled, so Ctrl+C is delivered as byte `0x03` (bound to COPY), not SIGINT; the user cannot cancel a hung helper from the keyboard, and `g_sig_quit` is not checked while blocked.
- **Scenario (assumption fixed):** xclip/xsel/pbpaste blocks on an unresponsive X selection owner, a stalled display, or a helper that daemonizes while holding/not reading the pipe. Pressing Ctrl+V invokes `tty_clip_exec_read` synchronously inside event dispatch; br4 hangs with the terminal in raw/alt-screen until killed from another terminal (`SIGKILL` then leaves raw/alt state). The probe also reads the entire clipboard into a 256-byte discard loop before the real read, so a large clipboard is transferred twice and can stall at probe time as well.
- **Why tests don't catch:** `tty_clip_exec_set_backend` replaces the backend with an immediate stub in `TtyClipExec.BackendSeam` and app paste tests; no timeout/cancel test and no child runner fake.
- **Fix direction:** Replace `popen` with fork/exec (direct argv) plus a self-pipe/poll loop with timeout and kill/wait on deadline; optionally break out on `g_sig_quit`/SIGWINCH; cap probe read amount and timeout.

### TTY-10 — `[P2][E2]` — I6/I7 — POSIX (Linux/macOS clipboard tools)
- **Location:** `src/platform/tty/tty_clip_exec.c:53-111`; header comment `tty_clip_exec.h:8-11`
- **Essence:** `popen(cmd, "r"/"w")` runs `/bin/sh -c <command>` (shell, PATH lookup) despite the header/comment claiming "fixed argv only"; the child inherits the parent's stdin (the raw tty) in `"r"` mode and the parent's stderr (the terminal) in both modes. Shell/tool diagnostics are written directly to the tty, bypassing the single sanitizing cell/paint path and desynchronizing the alt-screen model (the app's `prev` buffer is unchanged while the terminal scrolled/printed).
- **Scenario:** On a Linux box without `pbpaste`/`xclip`/`xsel` (or with no DISPLAY), the first Ctrl+V runs `popen_ready`: `/bin/sh: 1: pbpaste: not found` (and then `xclip`/`xsel` errors) is printed to stderr, i.e. over the raw/alt-screen frame. The terminal scrolls/moves text; `prev` still represents the old frame, so the next diff does not repaint the shifted rows and the display stays corrupted until a full repaint (resize/color toggle). The inherited stdin also lets a helper read keyboard bytes.
- **Why tests don't catch:** Tests inject stubs via `tty_clip_exec_set_backend`; no production popen path is executed, no fd/stdout/stderr assertions.
- **Fix direction:** Spawn helpers with fork/exec/posix_spawn and explicit `argv` (no shell, explicit path lookup or configured PATH); redirect stdin to `/dev/null`, capture or redirect stderr to `/dev/null` or a pipe sanitized through the app; close inherited fds; reset SIGPIPE.

### TTY-11 — `[P2][E2]` — I6 (clipboard) — POSIX
- **Location:** `src/platform/tty/tty_app.c:87-112` (`tty_app_init` zeroes `BrdTtyApp`), `src/platform/tty/tty_keys.c:167-185` (`start_paste`), `src/platform/tty/tty_keys.c:827-830`, `src/platform/tty/tty_clip.c:148-150,184-198`
- **Essence:** `osc52_available` starts `false` (struct is `memset` to zero in `tty_app_init`, no field is set true before the loop). `start_paste` uses the OSC 52 query only when `osc52_available` is true; with the default false, Ctrl+V with an empty store always goes straight to `tty_keys_paste_via_exec` (or fails "clipboard is unavailable" if no helper exists). The only assignment to `true` is inside the response handler, so the normal first query is never sent. Additionally, a terminal refusal (`ESC]52;c;?ST`) decodes to `ok=true, text_len=0` and the handler calls `tty_clip_set(&a->clip, NULL, 0, false)`, setting `has=true`; subsequent Ctrl+V sees `clip.has` and calls `brd_edit_paste` on an empty store, never querying or using exec again.
- **Scenario:** In an SSH/terminal session on Linux without xclip/xsel (or macOS-less terminal), press Ctrl+V with an empty internal store: br4 runs the exec probe, fails, and reports "clipboard is unavailable", although the terminal supports OSC 52; no query is ever sent. If a terminal supports OSC 52 and one response sets `osc52_available=true`, a later `?` refusal makes all future pastes no-ops.
- **Why tests don't catch:** `CopyEmitsOsc52AndPasteUsesResponse` manually sets `a.osc52_available = true` at `tests/test_tty_app.c:1215` before Ctrl+V, masking the uninitialized default; no refusal test.
- **Fix direction:** Initialize `osc52_available = true` (probe OSC 52 first, fall back on timeout), and on `?` refusal return `false`/fall back to exec without setting `clip.has`.

### TTY-12 — `[P2][E2]` — I6 (clipboard) — POSIX
- **Location:** `src/platform/tty/tty_keys.c:272-285` (`TTY_ACT_COPY` vs `TTY_ACT_CUT`), `src/core/brd_edit_state.c:4451-4470` (`brd_edit_cut`), `src/platform/tty/tty_clip_exec.c:130-133` (`tty_clip_exec_write` unused in production)
- **Essence:** Copy calls `tty_clip_set` and `clip_osc52_emit`; Cut calls only `brd_edit_cut`, which copies selection bytes into the in-session store via `env.clip_set` and deletes them, but the tty layer never emits OSC 52 for the cut bytes and never calls the exec write fallback. `tty_clip_exec_write` has no production caller at all. The system clipboard is not updated, while the document content is destructively removed.
- **Scenario:** Select text, Ctrl+X, switch to another app and paste: the old clipboard content is pasted. Save/close br4: the in-session store is gone, so the cut text is lost from the doc and never reached the system clipboard (recoverable only by undoing in the same session). The skill's severity table explicitly notes cut is a destructive step depending on clipboard behavior.
- **Why tests don't catch:** `ClipboardRoundTrip` tests Ctrl+C/Ctrl+V within the app; no test asserts an OSC 52 set on cut or invokes `tty_clip_exec_write` from an action.
- **Fix direction:** Obtain selection bytes before cut (e.g., copy selection, emit OSC 52 and/or exec write), then delete; or extend the core cut contract to return bytes; test both Ctrl+X and copy.

### TTY-13 — `[P2][E2]` — I6 (memory safety) — POSIX
- **Location:** `src/platform/tty/tty_render.c:492-524` (`render_status`, `char text[1024]` at line 500, loop at 519-522)
- **Essence:** The status loop iterates `for (c = 0; c < cols; c++) ch = text[c];` where `text` is a 1024-byte stack array and `cols` is `a->cur.cols`, which is only clamped to a minimum (`tty_app_on_resize` lines 191-192) and can come from `TIOCGWINSZ` (uint16 up to 65535) or a fake ops size. For `cols > 1024`, the loop reads out of bounds on the stack; each leaked byte `< 0x80` becomes a status cell (`ch == 0 ? ' ' : ch < 0x80 ? ch : '?'`) and, because these cells have `seq_len=0`/`width=1`, `paint_run` emits consecutive bytes raw without CUP. Bytes `>=0x80` become `?`.
- **Scenario:** Terminal resized to `cols = 1200` (wide 4K display/tiny font, terminal configured wide, or test fake size): every frame reads up to 176 bytes past `text[1023]` from the stack and prints them as status cells; can leak stack bytes (7-bit) and inject control bytes into the terminal. ASan would report stack-buffer-overflow. Note `snprintf(text, sizeof text, ...)` also truncates paths/messages at 1023 bytes on wide terminals.
- **Why tests don't catch:** App/paint tests use 80 columns; no bounds test with cols>1024.
- **Fix direction:** Clamp status rendering to `sizeof text` and fill remaining cells with spaces, or size the text buffer to `cols` with overflow checks; sanitize cell bytes in the same pass. Add a hermetic test with `cols=1200` under ASan.

### TTY-14 — `[P3][E2]` — I2 — POSIX
- **Location:** `src/platform/tty/tty_app.c:43-48` (`app_install_signals`), `src/platform/tty/tty_term.c:22-45` (raw mode)
- **Essence:** No SIGTSTP/SIGCONT handling exists. In raw mode `ISIG` is off, so Ctrl+Z is a byte (`0x1A` -> `TEXT CTRL z`, bound to Undo, `tty_keys.c:92`), not a job-control signal; only an external `SIGTSTP` stops the process with default disposition. Termios remains raw while the process is stopped (the shell prompt is unusable); `SIGCONT` resumes without re-entering raw/re-syncing/redrawing the screen. No `termios` snapshot/restore around suspend.
- **Scenario:** `kill -TSTP <pid>` (or a supervisor/job-control signal); shell returns while the tty is raw; on `fg` br4 continues with a stale display (no redraw) and normal exit still restores via `g_saved`.
- **Why tests don't catch:** No signal tests (signal safety is outside hermetic seams).
- **Fix direction:** Install SIGTSTP/SIGCONT handlers (self-pipe or flag checked in loop): on TSTP leave raw/alt-screen, restore modes, reset handlers/raise SIGTSTP; on CONT re-enter raw/alt-screen and repaint.

### TTY-15 — `[P3][E2]` — I6 — POSIX
- **Location:** `src/platform/tty/tty_render.c:645-650,652-675` (`utf8_width`, `tty_render_text_utf8`), header contract `tty_render.h:34-36`
- **Essence:** The overlay UTF-8 renderer claims "malformed bytes and control characters render as '?'" but filters only `cp < 0x20` and `cp == 0x7F` (line 665); C1 codepoints `U+0080–U+009F` pass through as UTF-8 (`C2 9B` for CSI, `C2 9D` for OSC, etc.). Sources: minibuffer input pasted via bracketed paste (raw bytes kept in `mb.buf`), and MRU path labels in the menu (`ttk_menu.c:381-385` uses this function). `paint_run` emits `utf8_put(cp)` and sets `have_pos=false` (`cp > 0x7F`), so the next cell is re-anchored with CUP; damage is limited to terminal-dependent C1 interpretation and the C1 byte sequence on the wire, but it violates the single-sanitizer contract.
- **Scenario:** Paste UTF-8 `C2 9B` / odd C1 into Prompt or have an MRU path with such bytes; prompt/menu output contains `ESC`-equivalent C1 bytes (xterm C1 handling may execute CSI/IND/NEL/OSC; CUP re-anchor limits multi-byte commands).
- **Why tests don't catch:** `MinibufferRendersUtf8` tests valid printable UTF-8/wide glyphs; no C1 test.
- **Fix direction:** Reject/map `0x80–0x9F` to `?` in `utf8_at`/`utf8_width`/`tty_render_text_utf8`; add tests.

### TTY-16 — `[P3][E2]` — I6/residual paint logic — POSIX
- **Location:** `src/platform/tty/tty_paint.c:343-365` (`blank_to_eol`), comment lines 8-13
- **Essence:** The erase-to-EOL guard resets SGR only when `ps->st->bg != BRD_TTY_COLOR_DEFAULT`. It ignores `ps->st->flags`, in particular `BRD_TTY_CF_REVERSE`. The paint state persists across frames; after a frame that painted a reverse cell last (the status row is always reverse, and `paint_diff` paints rows top-down ending at the status row; or selection cells), `ps->st->flags` can be `REVERSE` with default bg/fg. If the next frame's changed row is all-default from `c0` to EOL, the code emits CUP + `\x1b[K` without reset while SGR 7 is still active in the terminal; terminals that apply the current background/reverse to BCE erase the rest of the row with reversed video instead of default, while `prev` records default cells, so the artifact persists until those cells change or a full repaint.
- **Scenario:** Move caret (status row Ln/Col changes -> status repaint leaves `flags=REVERSE`), then clear a line (Ctrl+U/backspace until empty or delete selected line): incremental diff takes `blank_to_eol`, emits `ESC[K` under active reverse SGR, painting a block from `c0` to the right edge. `tests/test_tty_paint.c:EraseTailResetsColoredBg` tests colored `bg` but not reverse/flags.
- **Why tests don't catch:** Only colored-bg reset is tested; no test with `ps->st->flags` non-zero at the start of `blank_to_eol`.
- **Fix direction:** Reset SGR when any of `fg/bg/flags` differ from default (or always emit `\x1b[0m` before EL, as the file comment promises); add a paint test with a reverse cell painted in the previous frame followed by a blank-to-EOL row change.

### TTY-17 — `[P3][E2]` — I5 — POSIX
- **Location:** `src/platform/tty/tty_decode.c:495-503` (`c < 0x20` branch), test `tests/test_tty_decode.c:97,224-232`
- **Essence:** The ternary `c <= 0x1A ? ('a' + (c - 1)) : c == 0x00 ? ' ' : tail[c - 0x1C]` makes the `c == 0x00` arm unreachable: `0x00 <= 0x1A` is true, so NUL maps to `'a' - 1` = 0x60 (`` ` ``) with `MOD_CTRL`, not space. No binding matches Ctrl+`` ` `` or Ctrl+Space, so current user-visible effect is nil, but it is a dead branch/incorrect normalization and the fixture does not exercise it: `rec_run` computes `strlen(bytes)` and the fixture's C string contains an embedded `\x00`, so feeding stops at 4 bytes (`\x01\x03\x1a\x1c`), while the expected literal `"acz\\ "` is 5 bytes; static mismatch to verify against the coordinator's baseline.
- **Scenario:** Input byte `0x00` (terminal Ctrl+@/Ctrl+Space or malformed sender) → `TEXT CTRL "`"`; event dropped in editor/prompt.
- **Why tests don't catch:** `rec_run` uses `strlen`; `CtrlLetterNormalization` expects 5 chars from 4 fed bytes (likely failing baseline or false confidence).
- **Fix direction:** Put `c == 0x00` check before `c <= 0x1A` (or map `0x00` in the first arm); change tests to pass explicit lengths/arrays.

### TTY-18 — `[P3][E2]` — residual (prompt logic) — POSIX
- **Location:** `src/platform/tty/tty_prompt.c:74-87,710-736` (`tty_minibuf_begin`, `mb_history`)
- **Essence:** `mb_history` doubles `name_sel` as the history cursor; `tty_minibuf_begin` zeros `mb` so `name_sel` starts at 0. With `count >= 2`, the first Up computes `idx = name_sel >= count-1 ? count-1 : name_sel+1` → `idx = 1`, skipping the newest entry (`list[0]`). With `count == 1`, `0 >= 0` gives 0 so it appears correct. Down from 0 clears the field; from 1 -> 0 works.
- **Scenario:** Run a Find and Replace query so `prefs.find_count == 2`; open Ctrl+F, press Up: shows the older query, not the most recent; user cannot reach the newest with Up except by Down-then-Up awkwardly (Down from 0 clears, Up from -1 gives 0). 
- **Why tests don't catch:** `FindHistoryAndFlags` fills only one history entry (`tests/test_tty_app.c:1692-1705`), where the off-by-one formula yields 0.
- **Fix direction:** Initialize history cursor to -1 (or special-case empty/`name_sel == 0 && untouched`), or track history position separately from completion selection; test with 2+ entries.

### TTY-19 — `[P3][E2]` — I8/residual (save truth) — POSIX
- **Location:** `src/platform/tty/tty_prompt.c:630-637` (`TTY_MB_SAVE_AS`), `src/platform/tty/tty_render.c:436-443` (`status_details`), `src/platform/tty/tty_keys.c:403-411` (`confirm_answer`)
- **Essence:** Save As writes the expanded path into `s->path` and sets `has_path=true` *before* calling `tty_session_save`; on failure the session keeps the failing path even though no file exists there. If the document was clean before Save As, `brd_edit_dirty` remains false (saved marker matches current `content_version`), so after the transient error message clears the status shows the new path with no `M` although the save failed (false saved appearance). Separately, when confirming quit/save (`y`/Enter) and `tty_session_save` fails (e.g., new unsaved doc has no path), `confirm_answer` leaves mode `CONFIRM`; `status_details` checks `TTY_MODE_CONFIRM` before `a->msg` and displays only `[Modified] Save changes? (y/n/Esc)`, hiding `save: no file name`, so Enter/y appears dead with no hint to use Save As.
- **Scenario:** Start `br4` (no path), type text, Ctrl+Q, press Enter/y: nothing appears to happen (message hidden; save fails "no file name"); user must Esc, then menu Save As. Or Save As to a read-only directory on a clean document: path changes to the failed target and status shows it clean after the one-event-lived msg clears.
- **Why tests don't catch:** `SaveAsWritesPath` only checks success; `QuitPromptPaths`/`SaveWithoutPathErrors` may check `msg`/mode but not the confirm status redraw.
- **Fix direction:** Set `sess.path/has_path` only after a successful save (or restore old on failure); include `a->msg` in the CONFIRM status when set (e.g., "Save failed: ... (Esc to cancel)"), and/or route Enter with no path to a Save As prompt.

### TTY-20 — `[P3][E2]` — residual (menu) — POSIX
- **Location:** `src/platform/tty/tty_menu.c:461-470`, item definition `tty_menu.c:114`
- **Essence:** "Open Recent" is a submenu parent with `act = TTY_ACT_OPEN_RECENT, arg = 0, sub = true`. In `tty_menu_click`, clicking the parent when `sub_open` is already true fails the `it->sub && !sub_open` guard and falls through to `run_item(a, it)`, which executes `TTY_ACT_OPEN_RECENT` with `arg = 0`, opening the first MRU file (or prompting confirm if dirty) instead of keeping/toggling the submenu.
- **Scenario:** Click "Open Recent" (submenu opens), click "Open Recent" again: br4 opens `mru.items[0]` (possibly prompting to save dirty doc), surprising destructive-ish navigation.
- **Why tests don't catch:** `OpenRecentMenuOpensFile` opens the submenu and picks a child; no second click on the parent.
- **Fix direction:** Treat a click on a `sub` parent as toggle/keep submenu (never run its `act`), or give parents `TTY_ACT_NONE`.

### TTY-21 — `[P3][E2]` — residual (modal routing/leak) — POSIX
- **Location:** `src/platform/tty/tty_keys.c:618-622,632-633` (`tty_keys_mouse`), `src/platform/tty/tty_menu.c:437-452` (`tty_menu_click`), `src/platform/tty/tty_prompt.c:74-78`
- **Essence:** A left press on the menubar row is routed to `tty_menu_click` before checking `TTY_MODE_PROMPT` or `TTY_MODE_CONFIRM`. `tty_menu_click` on a bar section sets `mode = TTY_MODE_MENU` without closing the minibuffer or answering the confirm dialog. In PROMPT, `mb.names` (completion candidates) stay allocated while the prompt is abandoned; a later `tty_minibuf_begin` does `memset(mb,0,sizeof)` and loses the pointer (memory leak) and pending input. In CONFIRM, the dirty-save question silently disappears (doc stays dirty, so a later quit re-prompts).
- **Scenario:** Ctrl+O, press Tab (loads names), click a menubar section: prompt disappears without close; later prompt leaks `names`. Or dirty doc Esc -> confirm, click File menubar: confirm replaced by menu.
- **Why tests don't catch:** `MouseMenuClickAndBar` clicks the bar in NONE mode; no click-from-prompt/confirm test.
- **Fix direction:** Only allow menubar clicks in NONE/MENU modes (or close minibuffer/confirm deliberately before switching); `tty_menu_click` should not override PROMPT/CONFIRM/SETTINGS modes silently.

---

## Needs live check

- **Linux and macOS — ssh/pty disconnect (SIGHUP):** verify alt-screen/bracketed/mouse disable and termios restore on SIGHUP/EOF, that the old file is intact and no temp residue remains, and record that unsaved edits are dropped without recovery at this commit (recovery module absent). Also check `main` still writes MRU/prefs on SIGHUP.
- **macOS — `poll(2)` on tty stdin (`tty_term.c:98`):** per the skill's documented risk, device descriptors may be unsupported by `poll` on macOS; verify whether first `wait_ms` returns timeout, `POLLNVAL`/error (-1 => immediate quit), or spins (`term_wait_ms` returns 1 on any revents without POLLHUP).
- **OSC 52 via tmux/screen (Linux + macOS):** verify query/set behavior, whether large responses are split across >16 ms reads (TTY-06), refusal (`?`) vs silence, and whether terminal/multiplexer sends unsolicited responses (TTY-02).
- **Clipboard tools on Linux/macOS:** confirm `pbpaste`/`xclip`/`xsel` error text goes to the tty on missing tools/no DISPLAY (TTY-10), whether a helper can hang or daemonize holding pipes (TTY-09), and whether `xclip -o` during probe copies the full clipboard (performance).
- **stdout closed pipe (`br4 file | head -c 1`) on Linux/macOS:** confirm SIGPIPE termination and the resulting terminal state (TTY-08).
- **Wide terminal (>1024 columns) and file content controls:** run `TIOCSWINSZ`/resize to e.g. 1200 cols and open a file with BEL/SO/UTF-8 C1 to confirm TTY-13/TTY-03 symptoms on xterm/kitty/Terminal.app (C1 DCS/OSC handling is terminal-dependent).
- **External suspend (`kill -TSTP`, then `fg`) on Linux/macOS:** observe raw mode while stopped and redraw on CONT (TTY-14).
- **sudo prompt / `use_pty` live check:** not applicable at `7d55ede0` (no elevated-save/sudo module); defer to I10 scope once `tty_elevate` exists.

## Suspected

- `tty_term.c:22-45` — `term_raw_enter` does not verify termios with `tcgetattr` after `tcsetattr` (I1 literal check), and `term_raw_leave` ignores a failing `tcsetattr` and clears `g_raw`, leaving no retry path if restore partially fails.
- `tty_term.c:47-54,94-103` — `term_read_bytes` collapses `EINTR`/`EAGAIN`/`EIO`/EOF to `0`; EOF detection relies on `POLLHUP`. `term_wait_ms` returns `1` for any revents combination without `POLLHUP` (e.g., `POLLERR`/`POLLNVAL`) while read returns 0, which can busy-spin; pipe input with data + `POLLHUP` exits without draining queued data. Write returning 0 in `term_write_out` (line 83) would spin (`left` unchanged).
- `tty_app.c:214-253` — `enter_screen` sets `a->bracketed=true` only after all three writes succeed; if alt+bracketed writes succeed but the mouse write fails (injected write or terminal dying between writes), `leave_screen` skips `?2004l` because `bracketed` is false, leaving bracketed paste enabled on the terminal after raw is restored. Only reachable with partial write failure.
- `tty_session.c:223-231` — save failure builds its message from `errno` after `tty_file_write_atomic` (which can call `unlink`, `free`, `close` on failure and does not preserve errno), and `tty_file_stat_ex` return is ignored (a stat failure zeroes `s->disk` while the doc is marked saved). Currently `disk` is not read elsewhere at this commit.
- `tty_file_io.c:34` — `open(path, O_RDONLY)` on a FIFO blocks indefinitely (no `O_NONBLOCK`/regular-file guard), and on a 0-size special file (e.g., procfs) reads an empty document; saving over a device path replaces it via rename if directory perms allow. Boundary/user-requested path.
- `tty_render.c:99-116`, `tty_paint.c:35,249` — `cell_put` truncates `seq_len` to `uint8_t`; a single grapheme cluster longer than 255 bytes (base + >100 combining marks/ZWJ chain in an untrusted file) emits only `seq_len & 0xFF` bytes (possibly mid-UTF-8) and drops the remainder of the cluster; no crash but silent truncation/invalid UTF-8 fragment to terminal.
- `tty_clip_exec.c:53-69` — `popen_ready` drains the entire clipboard during the probe (throwing it away), and caches a negative result forever (`s_popen_ready = true; s_tool = -1`), so a tool appearing later or X becoming available requires a br4 restart.
- `tty_prompt.c:277-358` — `mb_load_candidates` ignores realloc failures mid-list (`break` with partial candidates), and `tty_session_commit_settings` `buf_add` silently drops settings lines on OOM; low-memory corruption.
- `tty_app.c:87-112` + `tty_main.c:20-24` — if `tty_app_init` fails after `load_mru/load_prefs` (pool creation or pool exhaustion), `main` returns 1 without `tty_app_close`, leaking MRU/prefs allocations and pool; init-failure path only.
- `tty_keys.c:654-656` — a mouse PRESS on the status line (in NONE mode) enters `mouse_point`/`mouse_press` with a row below the viewport; non-wrap clamps only to `doc->line_count-1`, so clicking the status row can move the caret below the view and scroll the view. Residual UX issue.

## Referrals

- `src/core/brd_cluster.c:53-74` — contract gap: C0/C1 scalars are `BRD_CLUSTER_NORMAL` with raw `byte_off/byte_len`; core exposes no control-cluster kind or sanitizer contract to the TTY renderer (TTY-03).
- `src/core/brd_sesc.h:84-89`, `src/core/brd_edit_state.c:4994-5011` — contract gap: `brd_sesc_sanitize_external` replaces malformed/escape-range sequences but passes valid C0/C1 scalars into pasted internal text; tty renderer must sanitize (TTY-03).
- `src/core/brd_edit_state.c:4451-4470` — contract gap: `brd_edit_cut` sets `env.clip_set` but returns only `bool`, not the copied bytes, so the TTY layer cannot emit OSC 52/exec write for a cut without re-reading the selection (TTY-12).
- `src/core/brd_edit_state.c:2878-2889` — `brd_edit_text` drops C0 and DEL but not C1 `U+0080–U+009F`; external UTF-8 typed via TTY events can insert C1 into the doc (TTY-15, minor).
- `src/core/brd_doc.c:708-760` / `src/core/brd_file.c:157-224` — core deliberately loads document text without stripping controls (only binary flag); TTY renderer contract must cover it (TTY-03).

## Coverage ledger

Source ledger from `CMakeLists.txt` at `7d55ede0`: `BRED4_TTY_SOURCES` (9), `BRED4_TTY_APP_SOURCES` (7), `tty_main.c` (1). Counts: **checked 17 / n/a 0 / not reviewed 0**.

| File | Applicable invariants | Status | Inspected (functions/path) |
|---|---|---|---|
| `src/platform/tty/tty_vmem.c` | I7/memory seam | checked | `tty_vmem_ops`, `align_range`, `p_reserve/release/commit/decommit`, `page_size` |
| `src/platform/tty/tty_decode.c` | I3, I5, I6 | checked | `ev_push`, `ev_text_slice`/`cp`, `csi_param/mods/dispatch`, `seq_*`, `osc_byte/emit`, `paste_feed/hold_step`, `tty_decode_feed/flush/pop/init/close` |
| `src/platform/tty/tty_paint.c` | I4, I6 | checked | `tty_out_*`, `tty_screen_*`, `utf8_put`, `paint_goto/sgr/run/diff`, `out_reserve/put/str/u32` |
| `src/platform/tty/tty_clip.c` | I6 | checked | `b64_value/encode/decode`, `tty_clip_osc52_encode/decode`, `tty_clip_store_*`, `tty_clip_get/set` |
| `src/platform/tty/tty_term.c` | I1, I2, I3, I4, I9 | checked | `term_raw_enter/leave`, `term_read_bytes`, `term_get_size`, `term_winch_pop`, `term_write_out`, `term_wait_ms`, `term_now_us`, `tty_term_ops` |
| `src/platform/tty/tty_file_io.c` | I8, I9 | checked | `tty_file_read_bytes`, `write_atomic`, `write_direct`, `stat_ex`, `stat_equal`, `list_dir`, `list_free`, `config_dir`, `make_dir`, `expand_path` |
| `src/platform/tty/tty_theme.c` | residual | checked | `tty_theme_dark`, `tty_color_quantize_256` |
| `src/platform/tty/tty_clip_exec.c` | I6, I7, I9 | checked | `popen_ready`, `popen_read`, `popen_write`, `exec_read/write`, `tty_clip_exec_set_backend/read/write` |
| `src/platform/tty/tty_scan.c` | residual, I9 | checked | `tick_now`, `quiet_touch/active`, `lex_target`, `scan_lex_budget`, `row_repairable`, `scan_repair_visible`, `scan_visible_missing`, `scan_lex_step`, `scan_diag_run`, `tty_scan_tick/prime/pending/progress` |
| `src/platform/tty/tty_app.c` | I1, I2, I4, I7, I9 | checked | `app_oom_report`, signal handlers/install, seams (`env_on_caret/on_doc_note/clip_get/clip_set`), `tty_app_init/close/load/install`, `tty_app_on_resize`, `enter/leave_screen`, `close_request`, `drain_and_dispatch`, `dispatch_popped`, `tty_app_iterate` |
| `src/platform/tty/tty_menu.c` | I6, residual | checked | `open_recent_items`, `sub_items_of`, `en_*/chk_*`, `cur_section/items/focus`, `run_item`, `move_focus/section`, `menu_letter`, `tty_menu_toggle/key/click/render`, `section_x`, `panel_width`, `render_row/dropdown/bar` |
| `src/platform/tty/tty_prompt.c` | I5, I6, I8, residual | checked | `kind_label`, `tty_prompt_lcp`, `mb_clear/begin/close/open_flow`, `mb_prefill_copy`, `find_prefill`, `tty_minibuf_search_begin`, `mb_active/insert/delete/move`, `tty_minibuf_paste`, `mb_segment/seg_match/splice/dup/load_candidates/completion`, `hist_push`, `find_push_history`, `tty_minibuf_find_again`, live tick/sig/clear, `mb_replace_spans/all`, `mb_expand`, `mb_execute`, `mb_history`, `mb_toggle_flag`, `tty_minibuf_key/click/caret_col`, `mb_render_panel`, `tty_minibuf_render` |
| `src/platform/tty/tty_settings.c` | I6, residual | checked | `item_on/value`, `settings_toggle`, `dialog_box`, `tty_settings_begin/key/click/render` |
| `src/platform/tty/tty_session.c` | I8, I6, residual | checked | `diag_lang_for/mode_for/attach`, `attach_language`, `tty_session_init/close`, `session_set_error`, `install_new`, `open_file`, `capture_view`, `save`, `load_mru`, `commit_mru`, `load_prefs`, `tty_settings_apply`, `load_settings`, `buf_add`, `commit_settings`, `commit_prefs` |
| `src/platform/tty/tty_render.c` | I6, I5, residual | checked | `seq_hash_of`, `cell_put`, `style_fg`, `fill_entry`, `map_entry_at`, `row_sel`, `entry_selected`, `assign_styles`, `highlight_cells`, `blank_row`, `fill_eol_marks`, `find_hl_lower`, `fill_row`, `caret_screen`, `eol_summary`, `status_details`, `render_status`, `tty_render_gutter_width`, `render_gutter`, overlay primitives, `utf8_at/width`, `tty_render_text_utf8/cells/byte_at_cell/suffix`, `tty_render_paint` |
| `src/platform/tty/tty_keys.c` | I5, I6, I7, I9, residual | checked | bind table/match, `clip_osc52_emit`, `tty_keys_paste_via_exec`, `start_paste`, `any_selection`, `pane_view_copy`, `split_toggle`, `tty_keys_exec_action` (all actions), `confirm_done/answer`, `handle_confirm`, `handle_mode`, mouse (`mouse_point/row_line/select_lines/select_word/press`, `tty_keys_mouse`), `event_text`, `event_key`, `paste_chunk`, `paste_end`, `tty_keys_event` (all event kinds) |
| `src/platform/tty/tty_main.c` | I1, I4 | checked | `main` (argv guard, init/load/enter failure, loop, view/MRU/prefs capture, leave, close, exit code) |

Supporting files inspected (not counted in source ledger): headers `tty_*.h`; tests `tests/test_tty_app.c`, `test_tty_clip.c`, `test_tty_decode.c`, `test_tty_file_io.c`, `test_tty_paint.c`, `test_tty_prompt.c`, `test_tty_scan.c`, `test_tty_term.c`, `test_tty_theme.c`; policy `tests/check_fs_policy_tty.cmake`, `tests/check_test_hermetic.cmake`; core contracts `brd_sesc.h/.c`, `brd_cluster.h/.c`, `brd_file.h/.c`, `brd_doc.c`, `brd_edit_state.h/.c` (relevant sections), `brd_width.c`, `brd_invis.c`, `brd_lex.c`/`brd_diag.c` NULL guards.

## Checked and clean

- `tty_vmem.c`: page rounding, `MAP_NORESERVE` reserve, commit/decommit `mprotect`/`madvise` pairing; contract matches `VMemOps`.
- `tty_theme.c`: dark palette slot mapping `kind-1`, xterm-256 cube/grayscale nearest-color math; no overflow.
- `tty_scan.c`: all scan loops are budget-checked after each core step or bounded by viewport rows; pin/repair/progress math uses valid line bounds; quiet window postpones heavy scan; no unbounded poll/wait.
- `tty_settings.c`: modal key/click/toggle routing, wrap/visibility/gutter/color actions, dialog row math clipped safely by `tty_screen_at`; settings commit errors silent (noted under TTY-19/residual, no state corruption).
- `tty_clip.c`: base64 encode size/cap, strict decode padding rejection, empty-store vs has contract, OSC 52 encode bounds (payload from doc ≤256 MB) and decode tail handling; no buffer overflow found.
- `tty_session.c`: open failure leaves existing doc/session intact; `brd_file_from_mem` ownership handled; view-capture/MRU merge/find prefs merge order; settings `[tty]` section rewrite preserves other sections and trailing CRLF; save marks saved only after `tty_file_write_atomic` returns true (the atomic internals are TTY-07).
- `tty_term.c`: raw enter/leave pairing on normal path, single saved termios (`g_raw`), `SIGWINCH` handler async-safe store, poll timeout bounded at 16 ms, write loop handles `EINTR`/short writes, `get_size` validates rows/cols, monotonic clock via `clock_gettime` (macOS `poll` risk in Needs live check).
- `tty_app.c`: normal/failed enter/leave sequence, EOF quits without save prompt by design, resize math clamps min rows/cols, mode gate keeps modal keys out of editor, `tty_app_close` frees screen/out/paste/find/clip/session/edit state; no double-free found.
- `tty_decode.c`: CSI/SS3/tilde/kitty/modifyOtherKeys/mouse decode bounds, unknown-sequence drop and progress, paste raw pass-through/closer split holding, OSC 52 single-allocation assembly capped at 8 MB, event pop queue ring; split-invariance holds for feeds within cap and without idle flush (findings TTY-04/05/06/17 are the gaps).
- `tty_paint.c`: full/incremental diff runs, wide/continuation widening, seq re-anchoring and erase-tail resets, prev-frame copy/resize full repaint, `cell_eq` hash identity; no out-of-bounds cell access found (reverse-EL issue TTY-16).
- `tty_render.c`: cluster map binary search/window walk, selection stream/block comparison, style assignment within `TTY_STYLE_CAP`, diagnostics/bracket highlighting, EOL marks, gutter width/number formatting, caret clamping, overlay text UTF-8 splitting/wide glyph layout; all `cell_put` writes bounds-checked by `tty_screen_at`; aside from TTY-01/03/13/15, no memory error found in normal widths.
- `tty_keys.c`: key table handles plain/ctrl/alt/shift-blind passes, text run vs control-letter normalization, confirm/menu/prompt/settings routing, mouse SGR geometry/click chain/gutter line drag, bracketed paste cap/accumulation, action dispatch for all `TTY_ACT_*`; clipboard flow structure otherwise sound (findings TTY-02/11/12 are the gaps).
- `tty_main.c`: argc guard, pre-screen error prints to stderr, leave path called on enter failure, normal exit commits view/MRU/prefs then leaves screen and closes, exit code reflects `failed`.
- `tty_prompt.c`: minibuffer editing/caret UTF-8 boundary deletion, LCP calculation and cap, completion candidate capacity/dedup, find/replace/replace-all/goto execution and state transitions, live-highlight debounce/cap, pointer ownership on close; aside TTY-18/19/21.
- `tty_menu.c`: section/item navigation skips disabled entries, hotkey unique/cycle behavior, render panel clipping, click hit testing within panel bounds; aside TTY-20.
- `tty_clip_exec.c`: backend seam get/set and read accumulation; otherwise TTY-09/10.
- Tests/policy: `check_fs_policy_tty.cmake` matches module ownership (FS calls only `tty_file_io.c`, popen only `tty_clip_exec.c`); `check_test_hermetic.cmake` forbids desktop focus/clipboard APIs; all `test_tty_*` use injected ops/termios/clock seams and no real tty/Sleep.

## Not reviewed

- Core internals outside the contracts used by tty (full core audit is a separate pass): lexer grammars/VM, wrap layout internals, grid/deriv internals, JSON/CSV/markup diag, file decode implementation beyond behavior needed for I6/I8, search internals, pool allocator internals.
- Win32 and macOS platform layers (out of scope except common core defects).
- Live terminal/OS behavior and external tool internals (`sudo`, CUPS, X clipboard owners); see **Needs live check**.
- Absent modules at this commit: `tty_recovery`, `tty_elevate`, `tty_exec`, `tty_print*`, `tty_cli`, `tty_path_hist`, `tty_sha256` (I10 and recovery-file parts of I8 deferred).
- Build/test execution: not performed by task instruction (coordinator baseline pending); all evidence is static.

## Severity x evidence table

| Severity | E1 | E2 | E3 | Total |
|---|---:|---:|---:|---:|
| P1 | 0 | 2 | 0 | 2 |
| P2 | 0 | 11 | 0 | 11 |
| P3 | 0 | 8 | 0 | 8 |
| **Total** | **0** | **21** | **0** | **21** |

Finding count check: P1 = TTY-01..02 (2); P2 = TTY-03..13 (11); P3 = TTY-14..21 (8); total 21. E3 items are listed in **Needs live check** (7 bullets) without priority; Suspected has 10 unpriced candidates.

## TOP-3

1. **TTY-01 (P1)** — Status-line byte rendering turns a filename or pasted search query containing ESC into live terminal commands (OSC 52 clipboard overwrite, screen clear, etc.).
2. **TTY-02 (P1)** — Unsolicited/late OSC 52 response is decoded and pasted into the document/prompt without `paste_pending`, inserting clipboard data without user intent and double-pasting after timeout.
3. **TTY-07 (P2)** — Atomic save replaces target with a `0600` `mkstemp` file, clobbering mode/exec bits/owner/symlink and skipping directory fsync/close error; editing scripts or symlinked configs silently changes filesystem semantics. (Runner-up: TTY-04 event drop / TTY-05 ESC ESC input corruption.)

## Tests / tools

1. **Hermetic decoder tests** (extend `tests/test_tty_decode.c`): feed `\x1b\x1b[A` whole and byte-split with a simulated 16 ms flush between bytes — expect ESC then UP, never `TEXT "[A"`; feed >32 events (e.g., 40 newlines, 40 arrow sequences) in one buffer — expect all 40; feed partial OSC 52/CSI, call timeout flush, feed tail — expect no TEXT payload; add explicit-length fixture for `\0`.
2. **Hermetic app/render test** (extend `tests/test_tty_app.c`): open a temp file with ESC in its name (or simulate argv path), assert captured output contains no raw `\x1b]52`/`[2J` from the status row; run with fake `cols=1200` under ASan to catch `render_status` OOB; send `ESC]52;c;...` with `paste_pending=false` and with a late response after timeout, assert doc unchanged/single paste; exercise Ctrl+X and assert OSC 52 set; test `tty_session_save` failure then status path.
3. **File-system test** (extend `tests/test_tty_file_io.c`): precreate `0755` file and symlink, call `tty_file_write_atomic`, assert mode preserved (and symlink behavior/owner expectations documented); test long basename `ENAMETOOLONG` and write/close failure simulation; use `strace` or dependency seam to confirm parent-dir fsync.
4. **Paint/render sanitizer test** (extend `tests/test_tty_paint.c`): put reverse SGR in state, then blank-to-EOL diff, assert a reset precedes `ESC[K`; render a doc containing `0x07`, `0x0E`, `C2 9B` and assert no control bytes appear in emitted stream; add NUL decode expectation.
5. **Child-process seam test** (new fake runner or link-time seam for `tty_clip_exec.c`): assert helper is spawned without shell (`argv[0]` direct, no `/bin/sh`), stdin `/dev/null`, stderr not the tty, timeout kills and reaps the child, SIGPIPE disposition is default in child, and probe result is not negatively cached forever. Property-fuzz decoder with a split-invariance oracle (excluding documented ESC timeout) as a lightweight tool.
