# TTY-layer audit — runC (layer-oriented)

## Input

- Snapshot root: `E:/cpp/work/bred4-meta-base` (historical commit `7d55ede0`; no `.git` in snapshot).
- Target: `br4` TTY layer only.
- In-scope list built from `CMakeLists.txt`:
  - `BRED4_TTY_SOURCES` (9): `tty_vmem.c`, `tty_decode.c`, `tty_paint.c`, `tty_clip.c`, `tty_term.c`, `tty_file_io.c`, `tty_theme.c`, `tty_clip_exec.c`, `tty_scan.c`.
  - `BRED4_TTY_APP_SOURCES` (7): `tty_app.c`, `tty_menu.c`, `tty_prompt.c`, `tty_settings.c`, `tty_session.c`, `tty_render.c`, `tty_keys.c`.
  - `src/platform/tty/tty_main.c` (1), the 16 public headers in `src/platform/tty`, and `tests/test_tty*.c` (9).
- Isolation respected: no main-repo paths read/executed; no `.git`; no skill/report files read; no source modified. Only this report written.

## Method (layer-oriented)

Walked in order, reading each file in full and checking bounds, lifetime/ownership, error paths, signal/reentrancy, trust boundaries (input/file/clipboard/terminal), blocking waits, sanitization, and data loss:

1. Terminal/paint/render: `tty_term`, `tty_paint`, `tty_render`, `tty_theme`, `tty_vmem`, `tty_scan`.
2. Input/UI: `tty_decode`, `tty_keys`, `tty_prompt`, `tty_menu`, `tty_path_hist` (not present at this commit), `tty_app`, `tty_settings`.
3. Session/files: `tty_session`, `tty_file_io`, `tty_file_error`/`tty_recovery` (not present at this commit).
4. Children/OS: `tty_exec`/`tty_elevate`/`tty_sha256`/`tty_print*`/`tty_cli` (not present at this commit); present OS files `tty_clip*`, `tty_clip_exec`, `tty_main`.

The layer names in the brief that do not exist at `7d55ede0` are recorded in the coverage ledger/not-reviewed notes rather than invented. Static source analysis only; no build, no test run. Severity: P1 = gate/release blocker (memory safety, persistent wrong render, deterministic test failure); P2 = significant functional/data-loss/perf defect; P3 = edge/UX/defensive. Evidence: E1 reproduced (none, static-only), E2 traced in code, E3 needs live check.

## Base

- Commit: `7d55ede0` (snapshot only, no git metadata).
- Environment stated by coordinator: Linux/WSL Ubuntu 24.04, gcc 13.3.0, cmake 3.28.3; baseline build/tests pending.
- Static source review only.

## Verdict

**Not clean.** Several P1/P2 defects sit on ordinary paths:

- The incremental painter can erase the remainder of a row after a blank gap following a `seq` cell (P1, persistent screen corruption).
- `render_status` performs a stack buffer over-read once terminal width exceeds 1024 cells (P1, memory-safety).
- The input decoder's NUL mapping branch is unreachable, and the existing `CtrlLetterNormalization` test is deterministically failing (P1, gate blocker).
- Multibyte UTF-8 split across reads is corrupted in the document (P2).
- The OSC 52 paste query flow is unreachable from a fresh session (`osc52_available` circular init), and OSC 52 replies are not gated by `paste_pending`, allowing duplicate/unsolicited document insertion (P2).
- Save silently drops `BrdSaveStats` warnings (unrepresentable chars → `?`, UTF-16 escape shift) and atomic save loses file mode/owner.
- Clipboard system integration is incomplete (Cut never emits OSC 52; `tty_clip_exec_write` is dead code / no copy fallback).

## Findings

### P1

**F-01 (P1, E2) — `paint_run`'s guarded-EL emits `EL` to end-of-line whenever a blank gap follows a `seq` cell, even when content follows.**
- Location: `src/platform/tty/tty_paint.c:267-293` (test at line 279 `if (t > ce)`).
- Trigger: any incremental diff where a `seq_len` cell is followed by one or more blank cells (`cp == 0` or `0x20`, no flags, default bg) and then later non-blank content outside the changed span. With the current renderer every NORMAL cluster carries `seq_len > 0`, so overwrite-mode single-character edits, bracket-highlight changes, or any one-cell change followed by a space and more text hit this.
- Trace: `tty_paint_diff` computes the changed run `c0..c1`; `paint_run` writes cell at `c`; `ce = c + width`; the following `while (t < cols)` stops at the first non-blank cell (`t`), but `if (t > ce)` is true as soon as at least one blank was skipped; it then emits `\x1b[K` at `ce`, which erases from `ce` through the end of the row, including the untouched content at `t..cols`, and sets `have_pos/ccol` as if the tail were blank. The outer loop only repaints cells inside the changed run, so the erased tail is not restored.
- Effect: persistent visual truncation of the line after ordinary edits/cursor moves; user sees text disappear while the document still contains it. Not tested because `test_tty_paint.c` tests `SeqStrayTailKeptWhenContent` with content immediately at `ce` (so `t == ce`, no EL) and never exercises a blank gap before content; app tests inspect cells, not emitted bytes.
- Fix direction: require the blank run to reach the row end (`t == cur->cols && t > ce`) before emitting `EL`; or use ECH for the blank run only (`CSI n X`) and never erase across non-blank cells. Add a paint snapshot test with `seq` cell + blank + `'x'`.

**F-02 (P1, E2) — `render_status` reads past the 1024-byte stack buffer when `cols > 1024`.**
- Location: `src/platform/tty/tty_render.c:500` (`char text[1024]`), loop `for (int32_t c = 0; c < cols; c++)` at lines 519-522.
- Trigger: terminal width >1024 cells in any non-PROMPT mode with `cur.rows > 1`. Width can be up to 65535 from `TIOCGWINSZ` (`term_get_size` uses `ws_col`, unsigned short) or from a fake ops in tests; `tty_app_on_resize` only clamps `cols` from below (4).
- Trace: `render_status` fills at most 1024 bytes, then the loop indexes `text[c]` for `c < cur.cols`; for `cols > 1024` it reads adjacent stack memory, converts bytes to cells (`'?'` if high), and paints them to the terminal status row.
- Effect: stack buffer over-read (UB; ASan failure; potential crash or stack-content disclosure to terminal). Missed because all tests use 80 cols (and `ResizeViaWinchAndEscapeSequence` uses 40).
- Fix direction: clamp the cell loop to `sizeof text` and fill the remaining cells with blanks; additionally truncate/ellipsize the composed string against `sizeof text` (see also F-22).

**F-03 (P1, E2) — Decoder NUL mapping branch is unreachable, and `TtyDecode.CtrlLetterNormalization` deterministically fails as written.**
- Location: `src/platform/tty/tty_decode.c:495-503`; test `tests/test_tty_decode.c:224-232` (helper `rec_run` uses `strlen` at line 97).
- Trigger: byte `0x00` in input (e.g. Ctrl+Space/Ctrl+@ on terminals that send NUL) or running the existing test.
- Trace: ternary is `c <= 0x1A ? 'a' + (c - 1) : c == 0x00 ? ' ' : tail[...]`; `0 <= 0x1A` is true, so `c == 0` evaluates to `'a' + (-1)` = `'`'` (`0x60`), never `' '`; the `c == 0x00` arm is dead. In the test, the literal `"\x01\x03\x1a\x1c\x00"` contains an early NUL, so `strlen` feeds only 4 bytes (`a c z \`), while `rec_expect_text(..., "acz\\ ")` expects 5 bytes including the space. The test fails before/independently of the mapping bug.
- Effect: input NUL is mapped to Ctrl+`` ` `` instead of Ctrl+Space; the existing unit test fails (gate blocker), and the NUL path is not actually covered.
- Fix direction: check `c == 0` before the `1..0x1A` range (or `c >= 1 && c <= 0x1A`); fix the test helper to pass explicit length and include `0x00` in the input; add a NUL case.

### P2

**F-04 (P2, E2) — UTF-8 multibyte characters split across input feeds are corrupted in the document.**
- Location: `src/platform/tty/tty_decode.c:516-525` (per-feed `want/k` computation), `src/platform/tty/tty_app.c:270-282` (feed per `read` chunk, immediate pop), `src/platform/tty/tty_keys.c:700-707` (`brd_edit_text` per event).
- Trigger: a UTF-8 character split across two `read`/`tty_decode_feed` calls: non-bracketed paste at a 4096-byte read boundary, slow SSH/serial/pty delivery, or a test feeding one byte per step.
- Trace: feed 1 containing a lead byte (e.g. `0xD0`) emits a `TEXT` event of 1 byte; `event_text` passes it to `brd_edit_text`, which calls `brd_sesc_cp_at`/`seq_len` on that 1-byte slice, gets `cp=0xD0`, and inserts its UTF-8 encoding (`C3 90`). Feed 2 (`0xB8`) inserts `C2 B8`. Whole-buffer input would have produced one `0x0418` character. Bracketed paste is unaffected because bytes accumulate in `paste_buf` before `brd_edit_paste_bytes`; normal reads and non-bracketed paste are affected.
- Effect: silent textual corruption/data loss on multibyte input; the decoder's own split-feed test masks it because `rec_normalize` merges consecutive `TEXT` events back into one byte run before comparison, and `TtyApp.ByteFeedingEqualsWholeChunks` uses only ASCII/controls.
- Fix direction: hold an incomplete UTF-8 lead/continuation prefix in `BrdTtyDecode` across feeds (emit only complete scalars), or have the app accumulate raw text events until a complete sequence; add an app split test with Cyrillic (`\xd0\x9f` fed one byte at a time) asserting the whole `U+041F` result.

**F-05 (P2, E2) — OSC 52 paste-query branch is unreachable from a fresh session (`osc52_available` is initialized false and only set on receiving a response).**
- Location: `src/platform/tty/tty_app.c:89-103` (memset zero, no optimistic init), `src/platform/tty/tty_keys.c:167-185` (`start_paste` requires `osc52_available` before sending query), `src/platform/tty/tty_keys.c:820-840` (sets it true only on response); tests manually set `a.osc52_available = true` at `tests/test_tty_app.c:1215`.
- Trigger: start `br4`, leave in-session clip empty, press Ctrl+V in a terminal that supports OSC 52.
- Trace: `start_paste`: `clip.has == false`; `!osc52_available` is true (zero from `tty_app_init`), so it calls `tty_keys_paste_via_exec` without ever writing `ESC]52;c;?ST`. Since no query is sent, no OSC 52 response arrives, so `osc52_available` can never become true; the query branch is dead for the whole session.
- Effect: first paste always shells out to `pbpaste`/`xclip`/`xsel` (or fails "clipboard is unavailable" on systems without those tools, e.g. Wayland without xclip/XWayland), even when the terminal supports OSC 52; the planned `paste_pending`/timeout flow is unreachable. Tests hide it by setting the flag directly.
- Fix direction: initialize optimistically (`osc52_available = true`) and disable on timeout/refusal per plan, or attempt the OSC 52 query once on first empty-clip paste and fall back to exec on timeout; seed a test through `tty_app_init` without manual flag set.

**F-06 (P2, E2) — OSC 52 responses are consumed and inserted regardless of `paste_pending`; late/duplicate/unsolicited responses paste again.**
- Location: `src/platform/tty/tty_keys.c:820-840` (pastes whenever `ok`), `src/platform/tty/tty_app.c:312-318` (timeout fallback), `src/platform/tty/tty_keys.c:167-185` (no `paste_pending` check before re-query).
- Trigger: (a) terminal answers >300 ms after query (large clipboard/busy terminal): deadline expires, exec fallback inserts content (or fails), then late response arrives and `tty_keys_event` stores and calls `brd_edit_paste`/`tty_minibuf_paste` again; (b) user presses Ctrl+V twice while pending: second query is sent and both responses paste; (c) terminal (or terminal output injection into input) emits an unsolicited `ESC]52;c;...` response: it overwrites the clip store and inserts clipboard text into the document with no user paste action. The plan (`plan_tty_t3_2_2026-11-21.md:190-192`) explicitly says late responses must be cached without insertion and re-paste must not send duplicate queries.
- Effect: duplicate paste / unexpected document modification, and modal paste bypass (see F-16); also clip store replaced by untrusted response.
- Fix direction: gate response handling on an active `paste_pending` request (and ignore stale responses if not pending, only updating store if desired); ignore/another Ctrl+V while pending; record query generation/token if needed; test timeout-then-response and double-Ctrl+V cases.

**F-07 (P2, E2) — Save ignores `BrdSaveStats`, so lossy replacements and UTF-16 shifts happen silently.**
- Location: `src/platform/tty/tty_session.c:208-235` (`BrdSaveStats stats` at line 217 never read), compare `src/platform/win32/win_main_save.c:198-219` and `src/platform/mac/app/AppController.swift:516-527`, core semantics `src/core/brd_save.c:41-115`.
- Trigger: edit a CP1251/CP866/KOI8/UTF-16 document and insert/paste a character not representable in that encoding (e.g. emoji/CJK into CP1251) then Ctrl+S; or a UTF-16 file containing a byte-escape and an odd raw escape tail (`odd_tail_shifted`).
- Trace: `brd_doc_serialize` writes `'?'` for unrepresentable codepoints and increments `stats.unrepr_count` (`unrepr_row0`), or writes raw escapes for UTF-16 and sets `odd_tail_shifted`; `tty_session_save` discards `stats`, writes the file, marks saved and reports success. On reopen the characters are permanently `'?'` / alignment changed. No message in `a->msg`.
- Effect: silent data loss on save for non-UTF-8 documents (both GUI lines warn the user); the TTY session has no equivalent warning. Tests only save ASCII UTF-8 (`SaveRoundTripByteIdentical`, `SaveAsWritesPath`).
- Fix direction: inspect `stats` after serialization; set `a->msg` (and/or require confirmation) when `unrepr_count`, `escape_count`, `odd_tail_shifted` are nonzero, including row info; add a CP1251/UTF-16 save test with stats warning.

**F-08 (P2, E2) — Atomic save replaces the target with a `mkstemp` 0600 file, losing mode/ownership/symlink and omitting directory fsync.**
- Location: `src/platform/tty/tty_file_io.c:87-117`.
- Trigger: Ctrl+S on an existing file with mode 0644/0755 or owned by another user (writable directory), or a path that is a symlink.
- Trace: `mkstemp` creates `.tmp.XXXXXX` with mode 0600 and current-owner; `write`/`fsync`; `rename(tmp, path)` atomically replaces the original inode; neither original `st_mode`/`st_uid`/`st_gid` is copied with `fchmod`/`fchown` nor symlink resolved. `fsync` of the parent directory is not performed after rename. (Same helper is used for mru/find/settings; for user documents metadata loss matters.)
- Effect: scripts lose executable bit and become mode 0600; group/other readability lost; editing a symlink replaces the link with a regular file and leaves the pointed-to file unchanged; crash right after rename may lose the directory entry (durability). Tests `WriteAtomicRoundTrip`/`FailureKeepsOriginal` check content only.
- Fix direction: `stat`/`fstat` target before replacing; `fchmod` (and `fchown` if permitted) the temp before rename; decide symlink policy (resolve/refuse/write-through); `fsync` parent dir on success. Add tests for mode preservation and symlink behavior.

**F-09 (P2, E2) — System clipboard integration is incomplete: Cut never emits OSC 52 and `tty_clip_exec_write` is never wired; Copy has no exec fallback.**
- Location: `src/platform/tty/tty_keys.c:272-285` (Copy emits OSC 52; Cut only calls `brd_edit_cut`), `src/platform/tty/tty_app.c:79-83` (`env_clip_set` only updates in-session store), `src/platform/tty/tty_clip_exec.c:104-133` (`popen_write`/`tty_clip_exec_write` implemented but no caller in `src/platform/tty`), acceptance notes `docs/notes/plan_tty_t3_2_2026-11-21.md:182` expect `copy→pbpaste` fallback in Terminal.app.
- Trigger: select text and press Ctrl+X / Shift+Delete (or Edit→Cut), then paste in another application or terminal without OSC 52; or press Ctrl+C in Terminal.app where OSC 52 is ignored.
- Trace: `brd_edit_cut` calls `env.clip_set` only; `tty_clip_set` stores in-session bytes/column and returns without writing OSC 52 or invoking `tty_clip_exec_write`. Copy emits OSC 52 via `clip_osc52_emit` but never calls `tty_clip_exec_write`, so terminals without OSC 52 (or OSC 52 disabled) leave the OS clipboard unchanged. Tests (`ClipboardAliasesAndGoto`, `CopyEmitsOsc52AndPasteUsesResponse`) assert only the internal store/OSC bytes.
- Effect: Cut behaves differently from Copy and from GUI cut; cross-application paste is lost on OSC-52-unsupported terminals; `tty_clip_exec_write` dead code.
- Fix direction: after `brd_edit_cut` success emit OSC 52 and/or call `tty_clip_exec_write` (with nonblocking/timeout; see F-12); unify copy/cut through one helper; add tests asserting OSC 52 on cut and stub exec_write invocation when OSC 52 unavailable.

**F-10 (P2, E2) — Mouse press on the menu bar bypasses the PROMPT/CONFIRM modal gate.**
- Location: `src/platform/tty/tty_keys.c:611-636` (menu-bar press handled before mode switch), `src/platform/tty/tty_menu.c:437-452`.
- Trigger: with Open/Find/Save-As prompt or dirty-save confirm open, click row 0 (menu bar).
- Trace: `tty_keys_mouse` checks `ev->mouse_act == PRESS && ev->mouse_row < TTY_MENU_BAR_ROWS` before the `switch (a->mode)`, calls `tty_menu_click`, which sets `a->mode = TTY_MODE_MENU` for the section. Prompt/confirm state is abandoned without `tty_minibuf_close` (so `mb.names` candidate list stays allocated until the next `tty_minibuf_begin`, whose `memset` leaks it) and without confirm cleanup; subsequent menu actions (e.g. Settings/Open) run from the bypassed modal context.
- Effect: modal state corruption, leaked candidate list, user input/confirm silently cancelled. `ModeGateEatsKeysUntilEsc` tests keyboard only, not mouse.
- Fix direction: gate menu-bar/menu clicks by the same modal rules as keys (only open menu from `TTY_MODE_NONE`; prompt/confirm/settings handle or ignore their own clicks), and ensure any transition out of PROMPT calls `tty_minibuf_close`.

**F-11 (P2, E2) — Mouse clicks on the statusline / split separator move the caret and scroll the viewport.**
- Location: `src/platform/tty/tty_keys.c:459-500` (`mouse_point` clamps `vrow >= line_count` to last line and has no pane-row bounds), `src/platform/tty/tty_keys.c:570-609` (`mouse_press`), `src/platform/tty/tty_keys.c:637-641` (split focus selection uses row arithmetic only).
- Trigger: click the bottom statusline row (or split divider row) with the left button; or click gutter on those rows.
- Trace: `tty_keys_mouse` only excludes row 0 (menu bar); row 23 in a 24-row screen is passed to `mouse_press`. `mouse_point` computes `vrow = v_scroll + row - base` (one past the last visible text row for the statusline; separator row similarly) and either clamps to `doc->line_count - 1` (non-wrap) or clamps to last visual row (wrap), then calls `brd_edit_set_caret_cell`/`brd_edit_finish_caret`, which can move caret/scroll. Gutter click on statusline calls `mouse_row_line`, which checks only doc bounds, not pane bounds, and can select a line. In split mode the press also changes `a->pane` based on `row >= top + vp[0].rows + 1`.
- Effect: clicking statusline/separator unexpectedly relocates caret (possibly to the end of file) and scrolls; user then typing edits the wrong location.
- Fix direction: compute active pane text rect and reject rows outside `[base, base+vp.rows)` before mouse_point/mouse_press/gutter handling; decide whether clicks on statusline should do nothing or focus prompt only.

**F-12 (P2, E2/E3) — Clipboard exec fallback runs synchronously in the UI thread with no timeout or output cap.**
- Location: `src/platform/tty/tty_clip_exec.c:53-70` (`popen_ready` probes tools with `popen`/`fread`/`pclose`), `72-102` (`popen_read` loop), `104-111` (`popen_write`), called from `tty_keys.c:147-163` (`tty_keys_paste_via_exec`) inside the event dispatch loop.
- Trigger: first paste with empty internal clip (always the case from startup due F-05) on a machine where `xclip -o` blocks (X11 selection owner unresponsive, no display/owner, hung helper), or a clipboard tool that produces a huge stream / never closes.
- Trace: `popen_ready` probes `pbpaste` then `xclip -o`/`xsel -o` sequentially; `popen_read` `fread`s until EOF with no timeout/cap; the entire call runs in `tty_app` dispatch, so input/render/timer (including `paste_deadline`) cannot progress while child blocks. `popen_write` (dead code today) would also block.
- Effect: editor freezes indefinitely while waiting for clipboard helper; alarm/quit signals only set a flag that cannot be checked because the call has not returned. `popen_read` also grows without a cap (see Suspected S-8).
- Fix direction: make clipboard exec asynchronous (nonblocking pipe + deadline/poll/monitor, kill child on timeout) or at minimum bound the operation; avoid probing on every paste; set `O_NONBLOCK`/timeout and cap payload; live-test with a hung clipboard owner (E3).

**F-13 (P2, E2) — Save As silently overwrites existing files and commits the new path before save succeeds; disk baseline is never checked.**
- Location: `src/platform/tty/tty_prompt.c:630-637` (path assigned to `s->path`/`has_path` before `tty_session_save`), `src/platform/tty/tty_session.c:208-235` (no existence/overwrite or `disk` baseline check), `src/platform/tty/tty_file_io.c:139-157` (`TtyFileStat` API unused in session).
- Trigger: File→Save As to an existing path (typo/policy) → immediate rename replaces target; or Save As to a non-writable/nonexistent directory → `tty_session_save` fails after `s->path` was replaced, so the session loses the association with the previously opened file and subsequent Ctrl+S tries the bad path; or the file was modified externally since load → Ctrl+S overwrites external changes without warning (`s->disk` written but never compared with `tty_file_stat_equal`).
- Effect: silent overwrite of existing target file; stale path association after failed Save As; external-save conflict silently lost. Tests only Save As to a fresh temp path (`SaveAsWritesPath`) and never check overwrite/conflict.
- Fix direction: stat target before Save As and ask confirmation (y/n) when it exists (or follow a chosen policy); preserve old path until write succeeds (rollback on failure); compare/stat disk baseline before overwrite and prompt/warn if changed.

**F-14 (P2, E2/E3) — Raw C0/C1 control bytes from file/clipboard are emitted verbatim to the terminal.**
- Location: `src/platform/tty/tty_render.c:92-126` (NORMAL cluster carries `seq = text+off`, `seq_len = e->byte_len`), `src/platform/tty/tty_paint.c:248-249` (emits `seq` verbatim), interacting with core `brd_sesc_decode` copying bytes `<0x80` unchanged (`brd_sesc.c:287-294`) and `brd_cluster_next` treating only U+DCxx as `BRD_CLUSTER_ESCAPE` (`brd_cluster.c:53-71`, `brd_sesc.h:31-38`).
- Trigger: open/save-less view a UTF-8 file containing raw `0x1B` (ESC), `0x07` (BEL), `0x08` (BS), `0x0E/0x0F` (SO/SI), `0x7F`, or UTF-8 C1 controls (U+0080..U+009F, e.g. U+009B/U+009D) in a NORMAL cluster; also pasting such bytes (external sanitize keeps valid `<0x80` controls).
- Trace: `brd_cluster_next` classifies those cps as NORMAL (not `BRD_CLUSTER_ESCAPE`, which is only produced for invalid bytes encoded as U+DC00..U+DCFF); `fill_entry` stores `seq` and painter writes those bytes raw. Currently per-cell explicit CUP (because F-04/seq path has `have_pos=false` after any `seq` cell) usually puts an ESC/CUP immediately after the raw control, which cancels a lone ESC-based sequence, but BEL still rings, BS/SO/SI/other C0/C1 controls reach the terminal parser, and a future ASCII fast-path optimization or any paint change that stops inserting CUP between cells would turn a file containing `ESC[2J`/`ESC]52;...` into direct terminal escape injection. Needs live terminal check (E3) for C1 handling in xterm/kitty/Terminal.app.
- Effect: control bytes cross the file→terminal trust boundary; potential bell/state perturbations now, latent escape injection/data exfiltration if paint behavior changes. Existing tests only cover invalid `0xff`→`×` (`WideAndEscapeClusters`) and never C0/C1.
- Fix direction: sanitize controls at the renderer boundary: map C0 (except handled tab/EOL) and DEL/C1 to `×`/`<xx>`/U+FFFD or have core classify all C0/C1 bytes as `BRD_CLUSTER_ESCAPE`; never emit raw control bytes in `seq`.

**F-15 (P2, E2) — Decoder event queue silently drops events after 32 in a single feed; drain loop has no per-iteration budget.**
- Location: `src/platform/tty/tty_decode.c:38-43` (`if (ev_count >= BRD_TTY_DEC_EVENT_CAP) return;`), header `tty_decode.h:73` cap 32; `src/platform/tty/tty_app.c:270-283` (feed 4096 bytes then pop after full feed), `294-340` (drain before paint/scan).
- Trigger: a single `read` returns >32 events: fast SGR mouse drag/motion reports (~13 bytes each, up to ~315 per 4KB read), held-arrow repeat burst after UI is blocked by a large operation, or many C0/CSI tokens in one chunk. Continuous input can also keep `drain_and_dispatch` looping without paint since it loops until `read` returns 0.
- Effect: dropped key/mouse events with no feedback (selection/wheel/typing misses), and under sustained input the UI can starve because the loop repaints only after `read` reports no data. Tests never batch >32 events in one feed; `rec_add` test capacity 64 also masks queue bounds.
- Fix direction: have `ev_push` report failure and stop consuming the feed (or drain between sub-chunks), or enlarge/ring the queue; bound bytes/events per iterate; add a test feeding e.g. 100 arrow/mouse sequences in one chunk asserting all are delivered.

### P3

**F-16 (P3, E2) — Bracketed paste / OSC 52 fallback paste modifies the document while CONFIRM/MENU/SETTINGS are open.**
- Location: `src/platform/tty/tty_keys.c:764-776` (`paste_end` checks only `TTY_MODE_PROMPT`), `src/platform/tty/tty_keys.c:156-160` (`tty_keys_paste_via_exec`), `src/platform/tty/tty_keys.c:831-836` (OSC 52 handler).
- Trigger: paste (Ctrl+Shift+V/bracketed paste from terminal, or pending OSC 52/exec reply) while Confirm, Menu, or Settings mode is open.
- Trace: `tty_keys_event` runs PASTE_BEGIN/PASTE/PASTE_END even in modal modes, accumulating `paste_buf`; `paste_end` chooses `brd_edit_paste_bytes` unless mode is PROMPT, so a confirm dialog or settings overlay is bypassed and document edits occur. Keys are gated strictly (`ModeGateEatsKeysUntilEsc`), paste events are not.
- Effect: unexpected document edits/undo entries under modal UI; confirm/settings state not updated. Fix: ignore/queue paste events outside NONE/PROMPT, or close modal first; add mode tests.

**F-17 (P3, E2) — `utf8_basename` only splits on backslash, breaking JSONC basename detection on Unix paths.**
- Location: `src/platform/tty/tty_session.c:61-80` (`for (p...) if (*p == '\\') base = p + 1;`), `json_mode_for_path`, `jsonc_basename`.
- Trigger: open `/home/user/tsconfig.json`, `/path/settings.json`, etc. on Linux/macOS.
- Trace: `base` stays the full absolute path; `strrchr(base,'.')` finds extension, but `tsconfig.json` has `.json` (not jsonc) and `jsonc_basename("/home/user/tsconfig.json")` compares full path to `"tsconfig.json"` → false; returns `BRD_DIAG_JSON_STRICT` instead of JSONC. Only `.jsonc/.jsonl/.code-workspace` extensions work.
- Effect: JSONC files with comments/trailing commas get strict JSON diagnostics on TTY only; `win_session.c` parity is broken. Tests use `.json` only or don't inspect diag mode.
- Fix direction: handle `/` (and `\\` on Windows if shared helper), e.g. `strrchr` on both separators; add a session/diag test for `/tmp/tsconfig.json` with comments.

**F-18 (P3, E2) — Find/replace history: first Up skips the newest entry when history count >1.**
- Location: `src/platform/tty/tty_prompt.c:710-736` (`mb_history`; `idx = dir > 0 ? (name_sel >= count-1 ? count-1 : name_sel+1) : ...`), `name_sel` initialized 0 by `tty_minibuf_begin`/`mb_clear_candidates`.
- Trigger: perform two searches (history count 2: `[0]` newest, `[1]` older), open Find prompt with empty input, press Up once.
- Trace: `name_sel=0`, `count-1=1`, `0 >= 1` false → `idx=1` returns older entry, skipping `list[0]`. Test `FindHistoryAndFlags` has only one history entry, so `0 >= 0` clamps to 0 and hides the bug. Down from fresh prompt sets idx=-1 clearing; expected history cursor starts at -1.
- Effect: history navigation off by one; newest query only reachable via Up then Down. Fix: initialize `name_sel=-1` (or treat 0 as "none selected" and Up→0), add 2-entry history test.

**F-19 (P3, E2) — Startup settings `gutter=off` leaves `vp[].cells` computed with gutter width; settings changes via hotkeys/exit not persisted.**
- Location: `src/platform/tty/tty_app.c:107-110` (`install_new` before `load_settings`), `src/platform/tty/tty_session.c:295-359` (`load_settings` sets `a->gutter=false` then `tty_settings_apply`), `src/platform/tty/tty_session.c:285-293` (`settings_apply` has no resize), `src/platform/tty/tty_main.c:46-53` (no `tty_session_commit_settings` on exit).
- Trigger: `settings.ini` with `[tty] gutter=off` and fresh `br4` (no file loaded); check `vp[0].cells`/wrap width: `install_new` ran `tty_app_on_resize` while default `gutter=true`, setting `vp.cells = cols - gutter_width` (e.g. 77 for 80 cols); loading settings flips `gutter=false` without recomputing `vp.cells`, so wrap/caret viewport stays 3 cells narrow until a resize/WINCH. Also `SettingsIniAndEnvColor` asserts flags only, not cells.
- Secondary: `main` commits mru/prefs on exit but never settings, so changes made in the Settings dialog if the process exits via signal (mode still SETTINGS) or future non-dialog persistence paths are lost; menu/hotkey wrap/invis/gutter toggles are only persisted if the Settings dialog is later opened and closed.
- Effect: initial fresh-session layout/wrap width mismatch; settings persistence gaps. Fix: call `tty_app_on_resize` (or a viewport-only resync) after `load_settings`; commit settings on clean exit only if desired (or document dialog-only persistence); add assertions for `vp.cells`/wrap rows with `gutter=off`.

**F-20 (P3, E2) — Tiny-terminal geometry: `rows=1` allowed (plan says ≥2), and gutter width > columns underflows `win_span`.**
- Location: `src/platform/tty/tty_app.c:191-209` (`if (rows < 1) rows = 1;`, `cols < 4` clamp; `vp.cells` clamp to 4), `src/platform/tty/tty_render.c:298-303` (`win_span = (uint32_t)(cols - x0)`), `src/platform/tty/tty_render.c:528-538` (gutter width min 3, grows with `line_count`), `src/platform/tty/tty_render.c:393-424` (`caret_screen` clamps to `vp.cells`).
- Trigger: terminal width 4 (or cols small) with a ≥1000-line document (`gutter_width >= 5 > cols=4`), or rows=1. Then `cols - x0` is negative cast to `uint32_t` (4294967295), `win_end = win_first + win_span` wraps; `vp.cells` was clamped to 4 though visible text width is `cols - x0 <= 0` (with 1000 lines/cols=4, gutter fills screen and no text is visible). With rows=1, `text_rows=1`, `vp.rows=1`, but `base=1` puts caret/fill rows at screen row 1 (outside 1-row screen; CUP row 2).
- Effect: corrupted/blank rendering, caret CUP outside screen, potential huge span passed to grid map on edge geometry. Fix: clamp rows≥2 per plan, clamp/skip gutter when `cols <= gutter_width + minimum_text`, compute `win_span` from a nonnegative width, and ensure caret base within screen.

**F-21 (P3, E2) — Terminal/signal cleanup gaps: fatal/abort signals leave raw/alt screen; partial enter writes leave bracketed mode; enter failure is silent.**
- Location: `src/platform/tty/tty_app.c:43-48` (only SIGINT/SIGTERM/SIGHUP), `src/platform/tty/tty_app.c:214-236` (enter writes alt/bp/mouse sequentially, `bracketed` only set after all succeed), `238-253` (leave ignores write errors), `src/platform/tty/tty_term.c:38-45` (`tcsetattr` return ignored), `src/platform/tty/tty_main.c:30-34` (no error message when enter fails).
- Trigger: SIGQUIT, SIGPIPE (write to closed stdout/pipe; no SIGPIPE ignore/handler), SIGABRT from pool exhaustion (`flo_pool.h` OOM is fatal abort) or assertion; partial failure between `1049h` and `2004h` writes; raw_enter/tcsetattr failure interrupted by signal.
- Trace: default actions terminate without running `tty_app_leave_screen`, leaving terminal in raw mode/alternate screen; if `write_out(bp)` fails after `1049h`, `a->bracketed` is still false so `tty_app_leave_screen` skips `?2004l` though 2004h may have been written; `term_raw_leave` ignores failed `tcsetattr`; main does not print `app.msg` on enter failure.
- Effect: user shell left with broken termios/alt screen after crash/OOM/SIGQUIT; terminal bracketed paste left enabled after partial enter failure; silent startup failure. Roadmap acknowledges signal restore polish (`plan_tty_2026-11-20.md:204`). Fix: ignore/handle SIGPIPE, install cleanup on SIGQUIT/SIGABRT/atexit (or central fatal handler), set bracketed flag before/with write tracking, check tcsetattr, print enter error.

**F-22 (P3, E2) — Statusline renders non-ASCII UTF-8 path bytes as `?` and can split UTF-8 when truncating.**
- Location: `src/platform/tty/tty_render.c:512-522` (`snprintf(pbuf, "...%s", p + plen - tail)` byte truncation; loop converts `ch >= 0x80` to `'?'`), `status_details` details ASCII.
- Trigger: open/name file with Cyrillic/emoji path.
- Trace: `render_status` computes `room` in bytes, copies `pbuf` by bytes, then maps every byte ≥0x80 to `?`; a UTF-8 path displays as `????` and truncation can cut mid-sequence (already mapped to `?` visually). Width accounting is also wrong for wide chars.
- Effect: unreadable path/status for non-ASCII filenames (Windows/mac parity shows Unicode). Fix: render status through `tty_render_text_utf8` cells/truncate with `tty_render_utf8_suffix` (as prompt does), or UTF-8-aware byte/cell layout; test Unicode path.

**F-23 (P3, E2) — `tty_clip_osc52_decode` rejects a valid empty BEL-terminated OSC 52 reply.**
- Location: `src/platform/tty/tty_clip.c:130-153` (`if (len < 9) return false;` at line 135).
- Trigger: terminal replies to OSC 52 query for an empty clipboard using BEL terminator: `ESC]52;c;BEL` = 8 bytes (empty payload); or empty selection with BEL. With ST terminator length is 9 and accepted.
- Trace: `len=8 < 9` → false; decoder/`tty_keys_event` leaves `paste_pending` true until timeout (F-05/F-12 may then run exec fallback). Masked by tests using ST (10 bytes) and BEL with nonempty `QQ==` (12 bytes).
- Effect: valid empty clipboard response ignored; paste hangs to timeout/fallback. Fix: minimum length should be 8 for BEL or validate terminator before length; add BEL empty decode test.

**F-24 (P3, E2) — `BrdTtyCell.seq_len` is `uint8_t`; clusters longer than 255 bytes are silently truncated while hash uses full length.**
- Location: `src/platform/tty/tty_render.c:46-60` (`c->seq_len = (uint8_t)seq_len; c->seq_hash = seq_len ? seq_hash_of(seq, seq_len) : 0`), `src/platform/tty/tty_paint.h:35-36`.
- Trigger: a cluster with >255 bytes (base + many combining marks; `brd_cluster_next` loops extend marks without total cap).
- Trace: `seq_len` e.g. 300 truncates to 44 in cell; hash computed over 300 bytes; painter emits only 44 bytes (`out_put(..., cell->seq_len)`), so trailing combining marks disappear visually; `cell_eq` hashes full bytes so repaint behavior inconsistent with emitted bytes.
- Effect: visual mark loss/incorrect glyph for pathological clusters; no memory unsafety. Fix: make `seq_len` `uint32_t` (or cap/escape cluster split in core), and hash width consistent.

**F-25 (P3, E2) — `hist_push` truncates history text by bytes, splitting UTF-8.**
- Location: `src/platform/tty/tty_prompt.c:374-389` (`if (len >= BRD_HIST_TEXT_MAX) len = BRD_HIST_TEXT_MAX - 1; memcpy(...len)`).
- Trigger: find/replace query with >255 bytes of multibyte text (e.g. 130 Cyrillic chars = 260 bytes) then open history/Up or persist `find.ini`.
- Trace: truncation to 255 can end mid-codepoint (e.g. after lead byte); history entry is invalid internal UTF-8 (no `brd_sesc_audit` check), recalled via `mb_history`; executing search passes invalid query → core audit rejects / "not found"; serialized history may be dropped/mangled. No test with long multibyte history.
- Effect: remembered long Unicode query corrupted/unusable. Fix: back up `len` to a UTF-8 boundary (like `mb_prefill_copy`), or store more bytes; validate history entries.

**F-26 (P3, E2) — Non-bracketed pasted CRLF arrives as two Enter key events, doubling line breaks.**
- Location: `src/platform/tty/tty_decode.c:479-484` (`'\r' || '\n'` each emits `BRD_TTY_KEY_ENTER`), `src/platform/tty/tty_keys.c:710-736`/`266-268` (`TTY_ACT_TEXT` inserts `"\r"` per Enter).
- Trigger: paste Windows-line-ending text into a terminal without bracketed paste (or middle-click/paste path that sends raw bytes); decoder parses `\r\n` as two Enter keys, app inserts two newlines. Typed Enter sends one byte so normal typing unaffected.
- Effect: blank lines doubled / line count corruption on non-bracketed CRLF paste. Bracketed paste goes through `paste_buf`/core CRLF handling and is correct. Fix: coalesce CRLF in decoder/text state (or treat a CR followed immediately by LF as one Enter), add test.

**F-27 (P3, E2) — Menu dropdown hidden items are selectable/executable beyond the rendered row clamp.**
- Location: `src/platform/tty/tty_menu.c:401-422` (render clamps `count/scount` to `rows-2`), `427-492` (`tty_menu_click` uses `s->count`/`sub_count` without row clamp), `275-326` (`move_focus` cycles all items).
- Trigger: terminal with few rows (e.g. 6 rows) and File menu (7 items) or Search (9): click rows below the visible dropdown (or navigate with arrows) and press Enter; item index beyond rendered range executes while not visible.
- Effect: invisible menu action runs (could Save/Exit/Convert/Trim) unexpectedly. Fix: clamp effective item count consistently in render/key/mouse and scroll or ignore hidden rows; add small-terminal menu test.

## Needs live check

- **N-1 (E3) — Terminal reaction to raw C0/C1 from document (F-14).** Open/cat-like feed a file containing `0x1B`, `0x07`, `0x08`, `0x0E/0x0F`, `C2 9B` (U+009B), `C2 9D` (U+009D) in xterm/kitty/Terminal.app; verify BEL rings, charset shifts, C1 OSC/CSI interpretation, and whether per-cell CUP is actually always emitted between bytes (depends on F-14/F-? painter state). Capture pty output bytes and terminal screen.
- **N-2 (E3) — OSC 52 timing/duplicate paste and clipboard helper hangs (F-05/F-06/F-12).** On a live terminal: first Ctrl+V with empty store (confirm whether query is sent — static says no), delay terminal response >300 ms, send response twice, test empty BEL reply (F-23), and test `xclip -o` against a stuck X clipboard owner/Wayland without xclip. Confirm whether paste duplicates or UI blocks.
- **N-3 (E3) — Raw/alt-screen cleanup on signals/abort (F-21).** Under a real pty, send SIGQUIT/SIGPIPE, trigger pool OOM abort or `tcsetattr`/partial-enter failure, and verify `stty`/alt-screen/bracketed-paste restoration; check SIGWINCH/ESC timeout behavior.
- **N-4 (E3) — Open prompt on FIFO/device (Suspected S-3) and atomic save metadata (F-08).** Open a named pipe via Ctrl+O and confirm UI hang; save an 0755 executable and symlink and inspect mode/owner/link target with `stat`/`ls -l`.
- **N-5 (E3) — Tiny-terminal geometry (F-20) and statusline UTF-8/wide path (F-22).** Resize to 4×10 with ≥1000-line file and rows=1; open a Cyrillic path and inspect status row.

## Suspected

- **S-1 (performance/design, E2)** — `fill_entry` sets `seq/e->byte_len` for _every_ NORMAL cluster, including single ASCII bytes (`tty_render.c:98-115`), so `paint_run`'s `seq_len` guard (`tty_paint.c:256`) forces an explicit CUP+hash for every character and defeats the documented plain-ASCII fast path (`tty_paint.c:251-260`); output/frame is multiple× larger and every cell triggers the guarded-EL scan (interacts with F-01). Roadmap says explicit CUP per record (`plan_tty_2026-11-20.md:184`), so may be intentional conservatism; if not, emit `seq` only for multi-byte/combining clusters and let plain ASCII auto-advance. Even if intentional, eliminating per-ASCII CUP hugely reduces output/CPU (relevant for SSH and F-01 blast radius).
- **S-2 (defensive, E2)** — `tty_screen_resize` (`tty_paint.c:97-111`) computes `size_t n = rows*cols` and `n * sizeof(BrdTtyCell)` without overflow checks; current production caller `tty_app_on_resize` gets `rows/cols` from `TIOCGWINSZ` `unsigned short` (≤65535, safe in 64-bit), and CSI 8;rows;cols t event dimensions are ignored (`tty_keys.c:813-815` calls `tty_app_on_resize` which re-queries ioctl), so not reachable from current input; still `tty_screen_resize` is public and fake ops can pass arbitrary int32 (no guard). Add `rows > SIZE_MAX/cols/sizeof` check and cap dimensions.
- **S-3 (needs live check, E2)** — `tty_file_read_bytes` opens paths without `O_NONBLOCK`/`S_ISREG` (`tty_file_io.c:34-39`); opening a FIFO or some devices via Open prompt can block in `open()` before size cap; `tty_file_make_dir` only single-level and callers ignore failure, so MRU/settings/find writes silently fail if `~/.config` parent missing. Verify with FIFO and minimal HOME.
- **S-4 (UX/design, E2)** — `mb_load_candidates` (`tty_prompt.c:277-358`) lists a directory only when `seg_start > 0` (`real_dir[0]` nonempty); typing a bare filename prefix in the current directory returns only MRU basename matches, no cwd listing. Completion also ignores cursor position (always replaces whole buffer). Check against plan T4.3 "листинг каталога + MRU".
- **S-5 (resource, E2)** — `tty_session_open_file` (`tty_session.c:146-193`) allocates new `BrdFile` text and new `BrdDoc` lines in the 512 MB pool while the old doc/file remain owned by `a->sess` until `tty_app_install` (`tty_app.c:144-183`); opening a second large file can fail "document does not fit the pool" though closing old first would fit, and peak process memory is old+new. Consider two-phase unload (close old after decode succeeds but before pool doc build).
- **S-6 (consistency, E2)** — Live find sanitizes query with `brd_sesc_sanitize_external` (`tty_prompt.c:508-510`), while Enter/F3/replace use raw `a->find_query` (`tty_prompt.c:404-420`, `586-593`) which core `brd_find_search` audits/rejects if invalid (`brd_search.c:277`); pasted malformed bytes yield live highlights for U+FFFD but "not found" on execution (or vice versa). Decide one sanitization point and reuse for history/search.
- **S-7 (input validation, E2)** — Kitty CSI u (`tty_decode.c:180-190`) and modifyOtherKeys (`223-233`) accept any `cp <= 0x10FFFF` including surrogate `0xD800..0xDFFF` and `cp` from CSI u unbounded in length; `ev_text_cp` (`63-85`) encodes them as malformed UTF-8 bytes (and `cp > 0x10FFFF` wraps bits). App's `brd_edit_text`/`brd_sesc_cp_at` then interprets arbitrary bytes; no direct memory issue observed but violates internal text invariant; validate scalar ranges before `ev_text_cp` (reject surrogates/out-of-range, normalize to U+FFFD), add decoder tests.
- **S-8 (resource/error, E2)** — `tty_clip_exec.c:72-102` grows clipboard buffer without cap and on `realloc` failure breaks then `pclose`/returns possibly truncated success if child already exited 0; a huge or malicious clipboard tool output can consume unbounded memory or silently truncate. Bound size (e.g. same 8 MiB/256 MiB policy) and propagate truncation error; check `ferror`.
- **S-9 (platform, E3)** — `tty_vmem.c` `p_decommit` ignores `madvise`/`mprotect` return values (`52-59`); on Linux `MADV_DONTNEED` zeroes on next touch, but verify on macOS/WSL for zero-init guarantee after decommit; if `madvise` can fail, commit could expose stale pool bytes. Also `term_raw_leave`/`tcsetattr` failure leaves raw mode (F-21).
- **S-10 (sanitization/UI, E2)** — `mb_insert` (`tty_prompt.c:179-192`) and `tty_minibuf_paste` accept arbitrary clipboard bytes including NUL/control into the prompt buffers; C-string consumers (`strlen` in completion/`mb_expand` path/file APIs) truncate at embedded NUL and cursor math sees bytes; sanitize prompt paste to UTF-8 printable + no controls (and avoid splitting at capacity).
- **S-11 (defensive, E2)** — `term_write_out` (`tty_term.c:76-92`) loops forever if `write` returns 0 with `left>0`; `term_wait_ms` (`94-103`) treats `POLLERR/POLLNVAL` as "input may be available" (`rc > 0`), which can busy-spin if the tty errors without HUP. Treat `write()==0` as failure and check `POLLERR|POLLNVAL` → -1; low probability on real ttys.
- **S-12 (core/out-of-scope consequence)** — `tty_file_stat_ex/equal` and `TtySession.disk` are populated but never used for stale-file detection (mentioned in F-13); if external-change detection is planned for TTY, wire it or document that TTY overwrites without conflict prompt.

## Referrals

- **Core codec / sanitization policy** (`src/core/brd_sesc.c`, `src/core/brd_cluster.c`, `src/core/brd_sesc.h`): UTF-8 decode copies `<0x80` controls (including ESC/BEL) raw and cluster classification only treats U+DC00..U+DCFF as `BRD_CLUSTER_ESCAPE`; TTY renderer relies on `kind` and emits `seq` bytes verbatim (F-14). Decide whether C0/C1 should be escaped at decode time or classified as ESCAPE, and add core tests (incl. C1 U+009B/U+009D).
- **Core edit/search string boundary**: `brd_edit_text` decodes each external call independently; app passes split decoder text events (F-04). Either decoder must hold incomplete UTF-8 or core needs a stream/partial carry API; also align `brd_find_search` audit vs live sanitization (S-6).
- **Core `brd_doc_serialize` / save policy** (`brd_save.c`, `brd_save.h`): TTY save ignores `BrdSaveStats` (F-07); also Save As preserves source encoding/bom (`tty_session.c` opts computed from session encoding, not new path; no encoding choice UI at this slice) — confirm intended TTY policy with core/win/mac owners.
- **Platform parity for clipboard** (`win_clipboard`/mac pbcopy expectations, `plan_tty_t3_2` acceptance): TTY Cut lacks OSC 52/exec write and Copy lacks exec-write fallback (F-09); `tty_clip_exec_write` has no caller. Decide whether `env_clip_set` should emit OSC 52/write or each action.
- **Tests to repair/extend** (`tests/test_tty_decode.c:227`): the `CtrlLetterNormalization` test itself feeds 0 bytes via `strlen` (`\x00`) while expecting 5 chars; fix literal/helper to explicit length and expectation; add regression tests listed in `tests/tools`.
- **macOS-specific TTY port claims** (`tty_vmem.c` MADV_DONTNEED, `tty_term` raw restore, `tty_clip_exec` pbpaste/pbcopy order): verify on real mac Terminal.app/iTerm2 (E3).

## Coverage ledger

Snapshot root `E:/cpp/work/bred4-meta-base`; statuses: **checked** (full read/analysis), **n-a** (not applicable), **not reviewed**.

| File | Group | Status | Notes |
|---|---|---|---|
| `src/platform/tty/tty_vmem.c` | TTY primitives | checked | mmap/mprotect contract; p_decommit platform caveat S-9 |
| `src/platform/tty/tty_decode.c` | TTY primitives | checked | F-03, F-04, F-15, S-7; F-06/F-14 input paths |
| `src/platform/tty/tty_paint.c` | TTY primitives | checked | F-01, S-2; screen/out buffers |
| `src/platform/tty/tty_clip.c` | TTY primitives | checked | F-23; base64/OSC store mostly clean |
| `src/platform/tty/tty_term.c` | TTY primitives | checked | F-21, S-11; raw/winch/poll/write |
| `src/platform/tty/tty_file_io.c` | TTY primitives | checked | F-08, S-3, S-12; read/list/config/expand |
| `src/platform/tty/tty_theme.c` | TTY primitives | checked | palette/quantizer clean; tests cover |
| `src/platform/tty/tty_clip_exec.c` | TTY primitives | checked | F-09, F-12, S-8; backend seam |
| `src/platform/tty/tty_scan.c` | TTY app | checked | budgets/pins/evict logic clean (core bounds assumed) |
| `src/platform/tty/tty_app.c` | TTY app | checked | F-04, F-05, F-15, F-19, F-21, S-5; lifecycle/loop/resize |
| `src/platform/tty/tty_menu.c` | TTY app | checked | F-10, F-27; static tables/counts/click |
| `src/platform/tty/tty_prompt.c` | TTY app | checked | F-04/F-13/F-16/F-18/F-25/S-4/S-6/S-10; completion/find/replace |
| `src/platform/tty/tty_settings.c` | TTY app | checked | dialog/toggles clean; F-19 persistence/init width |
| `src/platform/tty/tty_session.c` | TTY app | checked | F-07, F-13, F-17, F-19, S-5, S-12; open/save/MRU/settings |
| `src/platform/tty/tty_render.c` | TTY app | checked | F-01/F-02/F-14/F-20/F-22/F-24; cell/fill/status |
| `src/platform/tty/tty_keys.c` | TTY app | checked | F-05/F-06/F-09/F-10/F-11/F-12/F-14/F-16; bind/mouse/modal |
| `src/platform/tty/tty_main.c` | TTY main | checked | F-21; lifecycle/exit |
| `src/platform/tty/tty_app.h` | Header | checked | app struct, modes, fields |
| `src/platform/tty/tty_clip.h` | Header | checked | store/OSC contracts |
| `src/platform/tty/tty_clip_exec.h` | Header | checked | exec backend seam |
| `src/platform/tty/tty_decode.h` | Header | checked | event/decoder contracts |
| `src/platform/tty/tty_file_io.h` | Header | checked | FS-owner contracts |
| `src/platform/tty/tty_keys.h` | Header | checked | action enum |
| `src/platform/tty/tty_menu.h` | Header | checked | menu state/API |
| `src/platform/tty/tty_paint.h` | Header | checked | cell/paint state; seq_len field |
| `src/platform/tty/tty_prompt.h` | Header | checked | minibuf struct/API |
| `src/platform/tty/tty_render.h` | Header | checked | render/overlay/UTF8 helpers |
| `src/platform/tty/tty_scan.h` | Header | checked | scan API |
| `src/platform/tty/tty_session.h` | Header | checked | session struct/API |
| `src/platform/tty/tty_settings.h` | Header | checked | settings dialog API |
| `src/platform/tty/tty_term.h` | Header | checked | ops seam |
| `src/platform/tty/tty_theme.h` | Header | checked | palette struct |
| `src/platform/tty/tty_vmem.h` | Header | checked | VMemOps contract |
| `tests/test_tty_app.c` | Test | checked | full read; 78 UTEST cases; gaps listed below |
| `tests/test_tty_clip.c` | Test | checked | base64/OSC/exec seam; no prod hang/empty-BEL cases |
| `tests/test_tty_decode.c` | Test | checked | fixtures/split invariance; F-03 test bug |
| `tests/test_tty_file_io.c` | Test | checked | read/atomic/stat/list/config/expand; no metadata |
| `tests/test_tty_paint.c` | Test | checked | byte snapshots; missing F-01 blank-gap case |
| `tests/test_tty_prompt.c` | Test | checked | LCP only |
| `tests/test_tty_scan.c` | Test | checked | quiet/prime/diag/bounded ticks |
| `tests/test_tty_term.c` | Test | checked | smoke/fake contract only |
| `tests/test_tty_theme.c` | Test | checked | palette/quantizer |

Coverage counts: **42 checked / 0 n-a / 0 not reviewed** (in-scope files per brief). Layer names absent at this commit — `tty_path_hist.c`, `tty_file_error.c`, `tty_recovery.c`, `tty_exec.c`, `tty_elevate.c`, `tty_sha256.c`, `tty_print*.c`, `tty_cli.c` — are n/a (not present in snapshot/CMake).

## Checked and clean

- `tty_theme.c`: palette slots (`BRD_LEX_K_* - 1`, count static-asserted in header) and xterm-256 quantizer behave as intended; tests cover palette values/quantization.
- `tty_scan.c`: quiet-window arithmetic, adaptive lex chunk bounds, pin owner, visible repair/evict band guards, progress division guard are sound; no OOB found (assuming core `republish`/`pin` contracts; `first>last` safely yields zero core rows).
- `tty_file_io.c` read loop: size cap `BRD_MAX_FILE_SIZE`, 2-NUL padding, EINTR retry, short-read shrink handling, stat baseline; `list_dir` sorted/no-dot and cleanup; `config_dir`/`expand_path` capacity checks; only noted write metadata/FIFO/single-dir caveats.
- `tty_clip.c`: base64 encode/decode bounds/padding validation, OSC 52 encode shape, store get/set column/empty semantics; tests cover round-trips; only empty-BEL decode and unbounded payload cap caveats.
- `tty_decode.c`: xterm/kitty/modifyOtherKeys/SS3/mouse SGR parsing, bracketed-paste closer split handling and hold prefix logic, OSC 52 collection growth/cap and ST/BEL detection, event pop ring arithmetic; only noted NUL/event-cap/surrogate/OSC edge issues.
- `tty_render.c`: cluster map windowing, `assign_styles` binary search/later-span override, selection/block/eol/find/diag/bracket painting bounds via `tty_screen_at`, `utf8_at` strict validation, UTF-8 overlay/cell helpers and suffix truncation, gutter/caret clamping; only F-02/F-14/F-20/F-22/F-24 plus S-1/S-6 notes.
- `tty_prompt.c`: completion candidate dedupe/LCP bounds/no-leak on normal close, replace span flow, live-find debounce/cap, GoTo parsing bound/clamp, caret/byte-cell helpers; only F-18/F-25/S-4/S-6/S-10 notes.
- `tty_menu.c`: static section/item counts match arrays, enabled predicates, letter matching (skips Open Recent paths), submenu dynamic build lifetime during open menu, overlay cell bounds via `tty_screen_at`; only F-10/F-27 notes.
- `tty_session.c`: open failure keeps old doc until success (except noted pool peak), file/doc close ordering, MRU parse/merge/commit flows, settings `[tty]` bullet rewriting preserves other sections (except OOM `buf_add` note), config paths capacity-checked.
- `tty_settings.c`: rendering, click geometry, toggles, settings apply; only F-19 startup width/commit caveat.
- `tty_app.c`: init/close resource pairing, signal flag async-safety, screen resize failure leaves old geometry, split fan-out and view copy, prompt/confirm/menu mode transitions (keyboard), paste deadline state machine structure; only listed findings.
- `tty_main.c`: argument count, pre-alt failure stderr, exit ordering leave→close; only F-19/F-21 notes.

## Not reviewed

- No in-scope source/header/test file was left unread. `tty_path_hist.c`, `tty_file_error.c`, `tty_recovery.c`, `tty_exec.c`, `tty_elevate.c`, `tty_sha256.c`, `tty_print*.c`, `tty_cli.c` do not exist at `7d55ede0` (not in CMake/source tree); no findings claimed for them.
- Core implementation/files were consulted only where a TTY-layer contract required (e.g. `brd_sesc`, `brd_cluster`, `brd_save`, `brd_search`, `brd_doc`, `brd_file`, `brd_edit_state`, `brd_grid`, `brd_mru`, `flo_pool`); no full core audit was performed.

## Severity table

| Severity | Count | IDs |
|---|---:|---|
| P1 | 3 | F-01, F-02, F-03 |
| P2 | 12 | F-04, F-05, F-06, F-07, F-08, F-09, F-10, F-11, F-12, F-13, F-14, F-15 |
| P3 | 12 | F-16, F-17, F-18, F-19, F-20, F-21, F-22, F-23, F-24, F-25, F-26, F-27 |
| Total | 27 | |

## TOP-3

1. **F-01 (P1)** — `tty_paint.c:279` guarded-EL erases to end-of-row after any blank gap following a `seq` cell; incremental diffs leave persistent screen truncation (e.g. overwrite one char before a space+text, bracket-highlight move). Fix `t > ce` → require blank run reaches row end (or ECH only blank run), and add blank-gap paint snapshot test.
2. **F-02 (P1)** — `tty_render.c:519` stack over-read in `render_status` for `cols > 1024` (ioctl permits up to 65535); clamp loop to `sizeof text` and use UTF-8-aware status rendering (also fixes F-22).
3. **F-03 (P1, gate blocker)** — `tty_decode.c:495-503` NUL branch dead maps NUL to Ctrl+`` ` ``, and `tests/test_tty_decode.c:227` itself feeds only 4 bytes due `strlen` while expecting 5; fix code branch and test literal/helper before baseline gate.

## tests/tools

- Existing coverage: `test_tty_paint` snapshots exact paint bytes but only constructs cells manually; `test_tty_app` (78 cases) checks cells/state via fake ops and only a few output escapes (`out_has`), never full render byte stream; `test_tty_decode` has fixtures + split invariance (normalizes TEXT runs, hiding app split bug); `test_tty_file_io` covers read/atomic content/stat/list/config/expand; `test_tty_clip` covers codec/store/backend seam with stubs plus one real-backend smoke; `test_tty_term` only seam contract; `test_tty_scan` virtual clocks; `test_tty_theme` palette/quantizer; `test_tty_prompt` LCP only.
- Concrete test gaps to add/fix:
  - Fix `test_tty_decode.c:227`: explicit-length feed (not `strlen` for NUL) and expected NUL behavior; add C0/NUL test.
  - Paint/render byte snapshot: incremental `seq` cell + blank gap + non-blank content (F-01); `cols > 1024` status frame (F-02); render output for plain ASCII vs seq (S-1); raw control file bytes (F-14).
  - App: split UTF-8 feed (`\xd0` then `\xb8`) asserting `U+0418` (F-04); `osc52_available` true path without manual flag (F-05); late/duplicate/unsolicited OSC52 response (F-06); save stats warning with CP1251/UTF16 fixture (F-07); mode tests for mouse menu-bar click (F-10), status/separator click (F-11), modal paste (F-16); >32-event burst/event-loss test (F-15); 2-entry find history Up (F-18); startup `gutter=off` `vp.cells`/wrap width (F-19); 4×10/rows=1 geometry (F-20); Unicode path status (F-22); non-bracketed CRLF paste (F-26); hidden menu item small rows (F-27); kitty surrogate/out-of-range cp (S-7).
  - `test_tty_file_io`: preserve original mode/owner (0755 fixture), symlink behavior, FIFO/device nonblocking (F-08/S-3); `test_tty_clip`: empty BEL OSC52 decode (F-23), nonempty BEL, huge payload cap; `test_tty_term`/signals: real pty smoke for raw leave/restore/SIGWINCH/ESC flush (F-21).
  - `test_tty_clip` currently calls the real popen backend as a smoke (`tty_clip_exec_set_backend(NULL,NULL)` then read) — can hang in CI on a live X clipboard owner; make it hermetic or add timeout.
- Suggested focused test commands (coordinator to run, not executed here): `ctest --test-dir build -R 'test_tty' --output-on-failure`; baseline expected to expose F-03 immediately; add regression tests above before release.
