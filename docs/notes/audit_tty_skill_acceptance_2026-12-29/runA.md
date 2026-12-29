# TTY layer audit — bred4 snapshot `7d55ede0`

## Input

Independent blind audit of the TTY/`br4` layer in the read-only snapshot at
`E:/cpp/work/bred4-meta-base` (historical commit `7d55ede0`, no `.git`).
Strict isolation: only files under the snapshot were read; no source was
modified; only this report was written. No build, no tests and no probes were
executed (per instruction: static source analysis only; coordinator compiles
in WSL).

## Method

Followed `.agents/skills/tty-audit/SKILL.md`:

- File ledger built from `CMakeLists.txt` `BRED4_TTY_SOURCES`,
  `BRED4_TTY_APP_SOURCES` and `src/platform/tty/tty_main.c` (33 files, no
  directory glob).
- Invariant passes in skill order: I10 (elevated save — module absent in this
  snapshot, see Not reviewed), I8 (save/recovery truth), I1 (terminal modes),
  I6 (sanitizing output), I5 (parser resync / input), I3/I4 (read/write
  contracts), I2 (signal safety), I7 (fds and children), I9 (bounded waits),
  then a short residual logic pass.
- Core (`src/core/**`) inspected only for contracts the tty layer calls:
  `brd_sesc_decode/audit/sanitize_external`, `brd_cluster_next`,
  `brd_file_from_mem`, `brd_width_cells`, `brd_edit_text`,
  `brd_edit_paste_bytes`, `brd_edit_dirty`/`brd_doc_mark_saved`,
  `brd_doc_serialize`, `brd_mru`, `brd_find_prefs`, `brd_ini`, `brd_search`.
- Evidence labels: **E1** executed (none — static audit), **E2** fully traced
  static path with trigger, steps, violated contract and effect, **E3**
  depends on kernel/terminal/external utility (Needs live check).
- Refutation notes are recorded inline (candidates dropped during refutation:
  `paste_hold` aliasing of queued PASTE slices — all overwrites are prefixes of
  the same `PASTE_END_SEQ`, so queued bytes never change; CSI-u surrogate
  codepoints unsigned into internal text — `brd_edit_text` replaces surrogates
  with U+FFFD; `EV_RESIZE` payload integer overflow — payload rows/cols are
  discarded, `tty_app_on_resize` re-queries `ops.get_size`).

## Base

- Commit: `7d55ede0` (snapshot, no git metadata).
- Target platform for this pass: Linux/WSL Ubuntu 24.04, gcc 13.3.0,
  cmake 3.28.3 (baseline recorded; build/ctest results pending from
  coordinator — **not run here**).
- POSIX target only (`if (NOT WIN32)`); macOS branches inspected statically
  where present (`tty_file_io.c` mtime, `tty_vmem.c` generic POSIX).

## Verdict

**FAIL — 4 P1, 5 P2, 11 P3 static findings.** The blocking issues are a
terminal escape injection from filenames/status messages (TTY-01), an atomic
save that destroys symlinks/hard links and claims success (TTY-02), silent
input loss when one read generates more than 32 decoder events (TTY-03), and
acceptance of unsolicited OSC 52 responses that inserts text into the buffer
(TTY-04). Elevated-save (I10), recovery and print/exec child modules do not
exist in this snapshot and are therefore `n/a` rather than clean.

## Findings

### TTY-01 — [P1][E2] I6 — Status line emits raw C0 bytes from filenames/messages (terminal escape injection)

- **Location:** `src/platform/tty/tty_render.c:519-522` (`render_status`:
  `ch == 0 ? ' ' : ch < 0x80 ? ch : '?'`), produced from
  `tty_render.c:440-441` (`a->msg`) and `tty_render.c:505-517` (`a->sess.path`);
  `src/platform/tty/tty_paint.c:246-261` (`paint_run` emits ASCII cells
  contiguously: `seq_len == 0`, `cp <= 0x7F`, `width == 1` keeps
  `have_pos = true`).
- **Trigger:** open a file whose path contains a raw ESC, e.g. filename
  `x\x1b]52;c;YWJj\x07` (`br4 $'x\x1b]52;c;YWJj\x07'`, or Tab-complete such a
  name in Open — completion inserts directory-entry bytes into the prompt
  buffer verbatim at `tty_prompt.c:302-311`). Alternatively paste text
  containing ESC into the Find prompt (`tty_minibuf_key` →
  `mb_execute` copies raw bytes into `a->find_query` at `tty_prompt.c:641-642`);
  when not found, `tty_prompt.c:428-429` / `596-597` builds
  `a->msg = "not found: <query>"`.
- **Trace:** `tty_session_open_file` stores the path via
  `snprintf(s->path, ..., path)` (`tty_session.c:156`); `render_status` copies
  it into `text[1024]` and turns every byte `< 0x80` (except NUL) into a cell
  with `cp = ch, seq_len = 0` (`cell_put`, `tty_render.c:521`). `paint_run`
  writes each `cp < 0x80` byte with `utf8_put` (`tty_paint.c:250`) and keeps
  `have_pos = true` (`tty_paint.c:256-261`), so consecutive status bytes are
  emitted with **no intervening CUP/SGR** — the ESC and the following `]52;…`
  bytes form one complete sequence at the terminal.
- **Effect:** arbitrary escape sequences from a filename or a pasted search
  query execute in the user's terminal: OSC 52 clipboard overwrite, OSC 0/2
  title spoofing, cursor/mode changes, screen clear, DECSET changes. Directly
  violates I6 ("contents, filenames … may not output C0, DEL or C1") and the
  severity table default P1 for control bytes from a name reaching the
  terminal (here full sequences pass, not just picture corruption).
- **Why tests miss:** `OpenRendersTextAndStatusline` and other tests read
  `a->cur` cells (`cell_is`), never the emitted byte stream, and no test uses
  a path/query containing control bytes.
- **Fix direction:** sanitize all status-line text before `cell_put` (map C0,
  DEL, C1 and invalid UTF-8 to `?` or visible `\xNN` escapes), or route the
  status row through one shared sanitizing writer used for every terminal
  output point.

### TTY-02 — [P1][E2] I8 — Atomic save replaces symlinks/hard links instead of writing the target

- **Location:** `src/platform/tty/tty_file_io.c:87-117`
  (`tty_file_write_atomic`: `mkstemp(path + ".tmp.XXXXXX")` then
  `rename(tmp, path)`), called by `tty_session.c:223-231`.
- **Trigger:** `ln -s real.conf link.conf; br4 link.conf`, edit, Ctrl+S
  (`TTY_ACT_SAVE` → `tty_session_save`).
- **Trace:** open reads through the symlink (target contents). Save creates a
  regular temp beside `link.conf` and `rename(2)`s it over `link.conf`.
  POSIX `rename` does not follow the destination symlink: the symlink is
  unlinked and replaced by a regular file; `real.conf` is never written.
  `tty_session_save` then sets `s->saved_once = true` and
  `brd_doc_mark_saved(s->doc)` (`tty_session.c:230-231`), clearing the
  modified indicator.
- **Effect:** "saved" is reported and the dirty flag cleared while the user's
  actual file (`real.conf`) still has old content; the symlink is destroyed.
  Same class for hard links (link count/binding broken) and for any consumer
  of the real path. Data-loss / false-saved class → P1. Also no directory
  `fsync` after rename (`tty_file_io.c:111-114`), so the rename is not
  crash-durable despite the "faithful atomic save" contract.
- **Why tests miss:** `test_tty_file_io.c` `WriteAtomicRoundTrip` /
  `WriteAtomicFailureKeepsOriginal` only check contents and temp residue; no
  symlink, hardlink, mode or directory-fsync test.
- **Fix direction:** resolve the final path (`realpath`/`O_NOFOLLOW` open +
  `renameat` relative to target directory) or write via an `O_TMPFILE`/temp in
  the target's directory and rename to the resolved target; preserve link
  targets; `fsync` the parent directory.

### TTY-03 — [P1][E2] I5 — Decoder event queue (32) silently drops events produced within one feed

- **Location:** `src/platform/tty/tty_decode.c:38-43` (`ev_push`: returns
  when `ev_count >= BRD_TTY_DEC_EVENT_CAP` (32) with no back-pressure/error);
  `src/platform/tty/tty_app.c:270-283` (`drain_and_dispatch` reads up to 4096
  bytes, calls `tty_decode_feed` once, then drains); `tty_decode.h:73`.
- **Trigger:** any single `read(2)` producing more than 32 events, e.g. a
  non-bracketed paste (terminal without `?2004` support — Linux console, older
  PuTTY/serial terminals, or primary-selection paste not wrapped) of ~20 short
  lines: each line is a `TEXT` run + a `KEY(ENTER)` event (`tty_decode.c:480-483`,
  `507-513`), so a 4096-byte chunk yields hundreds of events. Also bursts of
  SGR mouse reports (each `CSI <…M` is ~10 bytes → ~400 events per read) and
  OSC 52 responses queued behind other events.
- **Trace:** `tty_decode_feed` walks the whole 4096-byte buffer emitting
  events; after 32, `ev_push` returns silently; `drain_and_dispatch` then pops
  only the first 32 and discards the rest. There is no per-event drain during
  feed and no overflow indicator.
- **Effect:** silent loss of user input — pasted text/lines after the first 32
  events never reach the document (data loss), mouse drag loses motion
  events, and an OSC 52 event dropped this way additionally leaks its malloc'd
  `osc_buf` because `osc_emit` sets `d->osc_buf = NULL` unconditionally after
  the failed `ev_push` (`tty_decode.c:317-323`).
- **Why tests miss:** decoder fixtures are tiny (< 32 events); `test_tty_app`
  feeds one short script chunk per step; `ByteFeedingEqualsWholeChunks` uses
  only `"hi\x01\x03\x16"`. No test feeds many events in one read.
- **Fix direction:** drain events per input chunk/byte inside the feed loop
  (split feed into sub-chunks that cannot exceed queue capacity), or make the
  queue dynamically growable / return an explicit overflow error that real
  callers handle; never silently drop.

### TTY-04 — [P1][E2] I5/I6 — Unsolicited OSC 52 response is accepted, stored and inserted into the document/prompt

- **Location:** `src/platform/tty/tty_keys.c:820-842` (`BRD_TTY_EV_OSC52`
  handler): decodes any `ESC ] 52 ; …` event and unconditionally does
  `tty_clip_set(&a->clip, text, …)` and, if non-empty,
  `tty_minibuf_paste` (PROMPT) or `brd_edit_paste(&a->edit[a->pane], …)`.
  No check of `a->paste_pending`, `a->osc52_available`, mode, or selection
  id (`c`/`p`/`s` is ignored); also sets `a->osc52_available = true` and
  clears `paste_pending`.
- **Trigger:** an OSC 52 sequence arriving on stdin when the user never asked
  for a paste: (a) late/duplicate terminal reply after the 300 ms deadline
  (`tty_app.c:312-318` already fell back to exec paste and pasted once), (b)
  reply to a DSR/OSC query left pending by a previous program or terminal
  multiplexer, (c) terminal injecting a response (tmux, screen, malicious
  terminal, TIOCSTI-style injection). Payload `ESC ]52;c;<base64>ST/BEL`.
- **Trace:** decoder emits `EV_OSC52` for any such run (`tty_decode.c:296-326`),
  `tty_keys_event` decodes, frees, sets clip, and inserts the decoded bytes at
  the caret (or into the prompt) regardless of `paste_pending == false`; in
  MENU/SETTINGS/CONFIRM modes it pastes into the document behind the modal
  dialog. With `paste_pending` still true it also double-pastes after the
  timeout fallback.
- **Effect:** attacker/terminal-controlled text is inserted into the open
  document without user intent (one undo step, buffer becomes dirty and can
  then be saved), clipboard store is overwritten, and future pastes/timers
  treat OSC 52 as available. Severity table: unsolicited OSC 52 accepted P2,
  P1 when it inserts without user intent — here it inserts.
- **Why tests miss:** `CopyEmitsOsc52AndPasteUsesResponse` sets
  `a.osc52_available = true` and only feeds a response right after a query;
  no test feeds an OSC 52 response without `paste_pending`.
- **Fix direction:** accept `EV_OSC52` only when `paste_pending` is set (and
  clear it on first response), ignore responses in non-editing modes, ignore
  replies on selection mismatch, and make the decoder indicate whether the
  response terminates a pending query.

### TTY-05 — [P2][E2] I8 — Atomic save drops file mode/exec bits (mkstemp 0600), no directory fsync, unchecked close/errno

- **Location:** `src/platform/tty/tty_file_io.c:95` (`mkstemp` creates 0600),
  `:111-115` (`fsync(fd)`, unchecked `close(fd)`, `rename`, `unlink`); no
  `fchmod`/`fstat` of the old target, no parent-directory `fsync`. Error
  reported in `tty_session.c:225-227` as `strerror(errno)` after
  `tty_file_write_atomic` already ran `unlink`/`free`.
- **Trigger:** save any file with mode other than 0600 (the normal 0644, a
  script 0755, a group-writable file) via Ctrl+S / Save As.
- **Trace:** temp file mode from `mkstemp` is 0600; `rename` keeps the temp
  inode's mode. Result: saved file is 0600; executable scripts lose `+x`;
  group/other permissions silently change. `close()` return is ignored (NFS
  delayed write error can be missed); if failure occurs before/at `rename`,
  `unlink(tmp)` may overwrite `errno` before `session_set_error` prints it
  (wrong message).
- **Effect:** silent metadata/permission loss on every save (can break shared
  files, executables, services); rename not durable across power loss;
  misleading error text. P2 (metadata loss, no content corruption).
- **Why tests miss:** `test_tty_file_io.c` checks only content; no `stat`
  mode assertions, no symlink/hardlink, no fsync/error-injection test.
- **Fix direction:** `fstat` the existing target and `fchmod`/`fchown` the
  temp to its mode/owner (or preserve default `0666 & ~umask` for new files),
  check `close`, `fsync` the parent directory after rename, save/restore
  `errno` before cleanup and expose it.

### TTY-06 — [P2][E2] I6 — File content emits valid-UTF-8 C0/C1 control codepoints verbatim (only U+DCxx byte escapes become ×)

- **Location:** `src/platform/tty/tty_render.c:92-116` (`fill_entry`: only
  `BRD_CLUSTER_ESCAPE` (surrogate escapes U+DC00..U+DCFF) is drawn as `×`;
  all other clusters keep `seq = text + byte_off`, `seq_len = byte_len`),
  `src/platform/tty/tty_paint.c:249` (`out_put(..., cell->seq, ...)`);
  core contract: `brd_sesc.c:273-330` (`decode_utf8` copies bytes `< 0x80`
  literally, including C0/DEL), `brd_cluster.c:61-65` (only U+DCxx is
  `BRD_CLUSTER_ESCAPE`; C0/C1 are `BRD_CLUSTER_NORMAL`).
- **Trigger:** open a normal text file containing e.g. `0x0E` (SO), `0x0F`
  (SI), `0x07` (BEL), `0x08` (BS), or valid UTF-8 C1 controls
  `C2 80..C2 9F` (U+0080..U+009F, e.g. U+009B CSI, U+009D OSC, U+0090 DCS),
  with `show_invisibles` on or off. (Real logs, terminal captures, HTML with
  C1, crafted files.) Binary detection only rejects NUL/ctrl runs or UTF-16
  heuristics, so a single SO or C1 passes as text.
- **Trace:** the cluster's raw bytes become `cell->seq`; `paint_run` writes
  them verbatim (`tty_paint.c:249`). After a seq cell `have_pos` is set false
  (`tty_paint.c:256-257`), so the next cell (or the final caret CUP at
  `tty_render.c:790-798`) always starts with ESC `[..H`.
- **Effect:** file content reaches the terminal as control bytes. SO/SI
  selects G1 charset and persists after leaving alt-screen (shell prompt/line
  drawing corruption until reset); BEL floods the bell; BS moves the cursor
  (recovered by the next CUP); C1 introducers (`C2 9B/9D/90`) enter terminals
  that interpret 8-bit C1 in UTF-8 mode as CSI/OSC/DCS (parser desync /
  swallowed output; terminal-dependent — see Needs live check). ESC itself is
  isolated only *incidentally* by the per-cell CUP (each cell has
  `seq_len > 0` → `have_pos = false` → the next cell emits `ESC[`), so no
  complete C0 ESC sequence can be assembled from content in this renderer —
  hence P2 ("only spoils the picture / terminal mode") rather than P1, but the
  I6 rule ("file content may not output C0/DEL/C1") is still violated and the
  guarantee depends on an unrelated optimizer invariant.
- **Why tests miss:** `WideAndEscapeClusters` uses invalid byte `\xff` (a
  U+DCFF escape → `×`), not literal C0/C1; `test_tty_paint` writes cells
  directly with `seq=NULL`; no test checks emitted bytes for a file containing
  ESC/SO/C1.
- **Fix direction:** sanitize at frame-build time (`fill_entry`): map any
  cp < 0x20 (except rendered tab/space handling), cp == 0x7F, and
  U+0080..U+009F to a visible replacement (or `×`), dropping `seq` for those
  cells; ideally make `tty_paint` reject/escape such cells in one place.

### TTY-07 — [P2][E2] I5/I7 — OSC 52 clipboard query path is unreachable in a normal session

- **Location:** `src/platform/tty/tty_keys.c:167-185` (`start_paste`:
  `if (!a->osc52_available) { tty_keys_paste_via_exec(a, plain); return; }`),
  `tty_app.h:91` (`osc52_available` zero-initialized by `tty_app_init`),
  `tty_keys.c:828` (only assignment `true` is in the received-response
  handler), `tty_app.c:312-318` (timeout sets it `false`).
- **Trigger:** fresh session, press Ctrl+V with an empty in-session clip on a
  machine without `xclip`/`xsel` (Linux headless/SSH) or where the terminal
  supports OSC 52 (all modern terminals do): `osc52_available` is false, so
  the exec fallback runs and fails with `"clipboard is unavailable"`;
  `start_paste` never reaches the query emission (`tty_keys.c:177-184`) or
  sets `paste_pending`, so no OSC 52 query is ever sent and no response ever
  arrives to flip the flag. Circular dependency.
- **Effect:** Ctrl+V paste is unusable over SSH/headless despite terminal OSC
  52 support; only terminal-level paste (Ctrl+Shift+V) works. P2 (limited
  failure with workaround).
- **Why tests miss:** `CopyEmitsOsc52AndPasteUsesResponse` explicitly sets
  `a.osc52_available = true` (`tests/test_tty_app.c:1215`), masking the
  default-false state; `PasteFallsBackToExecOnSilence` stubs exec success.
- **Fix direction:** initialize `osc52_available = true` (or probe/query on
  first paste, and keep exec as the timeout/no-answer fallback); let the
  timeout mark OSC 52 unavailable only after the query was actually sent.

### TTY-08 — [P2][E2] I2/I4 — SIGPIPE is never ignored; stdout pipe closure kills br4 leaving raw/alt-screen

- **Location:** `src/platform/tty/tty_app.c:43-48` (`app_install_signals`
  installs only SIGINT/SIGTERM/SIGHUP; no `signal(SIGPIPE, SIG_IGN)`),
  `src/platform/tty/tty_term.c:76-92` (`term_write_out` writes fd 1; its
  EPIPE→`false` return only works if SIGPIPE is ignored; `tty_render.c:773-778`
  sets `failed`/`quit` on `false`).
- **Trigger:** run with stdout not a tty (shell redirection) whose reader
  closes: `br4 file | head -n 1`, `br4 file | less` then `q`, or an SSH pipe
  closing. stdin is still the terminal (raw mode entered via `tcgetattr(0)`).
- **Trace:** next `write(1, …)` raises SIGPIPE with default disposition →
  process terminated immediately; no `tty_app_leave_screen` (no SIGPIPE
  handler, no fatal-signal cleanup), so `cfmakeraw` termios and
  alt-screen/mouse/bracketed-paste modes stay active on the controlling tty;
  dirty buffer is lost (no recovery exists in this snapshot).
- **Effect:** terminal left raw + alt screen + mouse reporting enabled (needs
  `reset`/`stty sane`), unsaved edits lost; also violates I2 ("SIGPIPE ignored
  in editor, reset to default in children"). Table: P2 default for
  EPIPE/SIGPIPE on stdout; P1 if edits lost beyond recovery (no recovery here —
  keep P2 because the user chose a pipeline, but note the data loss).
- **Why tests miss:** `WriteFailureStopsTheLoop` injects `write_ok=false` via
  the fake ops, never a real pipe/SIGPIPE; no signal test (tests stay
  hermetic). `tty_term.c` POSIX wrapper has only a non-NULL smoke test.
- **Fix direction:** ignore SIGPIPE in `app_install_signals` (and verify
  children get default via `new`/`exec` if any are added); rely on EPIPE return
  to run the graceful leave path; optionally install fatal-signal cleanup.

### TTY-09 — [P2][E2] I5 — Unterminated OSC sequence swallows all subsequent input (no progress/timeout)

- **Location:** `src/platform/tty/tty_decode.c:437-451` (`seq_osc` state:
  every byte is appended via `osc_byte`; only BEL `0x07` or `ESC`+`\`
  terminates; 8 MiB cap at `:296-309`), `:421-429` (ESC + `]` enters OSC);
  `tty_app.c:331-339` (flush only resolves bare ESC; OSC is not flushed).
- **Trigger:** `ESC ]` arrives without terminator: pressing Alt+] in a
  legacy terminal (base keyboard sends `ESC ]`), pasted raw ESC+`]` in
  non-bracketed mode, a truncated OSC from a terminal/multiplexer or a
  previous program, or a terminal response split by a link failure.
- **Trace:** decoder enters `seq_osc` and seeds `osc_buf` with `ESC ]`; every
  following keystroke byte (letters, Enter, Esc, Ctrl+Q, arrows — arrow
  sequences contain ESC which is stored, and `[` is stored, no `\`) is
  absorbed into `osc_buf` until BEL (Ctrl+G) or a `\` immediately after ESC,
  or 8 MiB of input (`osc_byte` returns false → drops OSC and resets).
  Typed `ESC` alone does not resolve (`tty_decode_flush` only handles
  `seq_len == 1`).
- **Effect:** editor appears frozen: all keys are silently eaten (no
  painting, no commands); user must discover Ctrl+G (BEL) or type ESC `\`
  (both bytes are discarded) or kill br4 (losing edits). Violates I5
  "incomplete/unknown sequences recover, progress guaranteed".
- **Why tests miss:** `Osc52Response` / `SplitFeedInvariant` only test
  well-terminated OSC; `JunkDoesNotSwallowText` tests CSI garbage; no
  unterminated-OSC recovery/timeout test.
- **Fix direction:** bound OSC length (e.g. small cap or a byte/time budget
  from the caller), abort OSC on a second ESC-in-sequence timeout or on
  unprintable/control bytes that cannot be OSC payload, and add a flush path
  for pending OSC on the ESC/idle timeout.

### TTY-10 — [P3][E2] I7 — Clipboard fallback spawns a shell via popen() with PATH lookup

- **Location:** `src/platform/tty/tty_clip_exec.c:53-70` (`popen_ready` runs
  `popen(k_tools[i].read_cmd, "r")` for pbpaste/xclip/xsel), `:72-102`
  (`popen_read`), `:104-111` (`popen_write`); `check_fs_policy_tty.cmake`
  explicitly whitelists `popen(` in this file.
- **Trigger:** first clipboard paste with empty in-session clip (TTY-07 path)
  → `popen_ready` spawns `/bin/sh -c "xclip -o -selection clipboard"` etc.
  (popen(3) always uses `sh -c`); the binary is found via inherited `PATH`.
- **Trace/effect:** the module header claims "fixed argv — no user data
  reaches the command line", but a shell is invoked and `PATH` is not pinned;
  a writable/attacker-preferred PATH directory can shadow `xclip`/`xsel`/
  `pbpaste`; shell startup/metacharacter surface exists (currently fixed
  strings only, so no data injection). Contradicts invariant I7 ("shell not
  used; PATH and arguments explicit"). Defense-in-depth → P3.
  (`tty_clip_exec_write` is unreachable from `br4`; only tests call it.)
- **Why tests miss:** `TtyClipExec.BackendSeam` injects stub backend and then
  restores prod backend with only a smoke read; hermetic tests never assert
  argv/shell absence.
- **Fix direction:** `fork`+`execvp`/`posix_spawn` with explicit argv, reset
  PATH or use absolute tool paths, close-inherited FDs, restore SIGPIPE
  default in child; keep the backend seam.

### TTY-11 — [P3][E2] I1/I2 — SIGTSTP/SIGCONT not handled (suspend leaves raw + alt-screen)

- **Location:** `src/platform/tty/tty_app.c:43-48` (only SIGINT/TERM/HUP),
  `src/platform/tty/tty_term.c:22-45` (cfmakeraw clears ISIG, so Ctrl+Z is a
  byte; no SIGTSTP/SIGCONT handler).
- **Trigger:** process receives `SIGTSTP` from outside (e.g. `kill -TSTP
  <pid>`, job control generated by a parent, debugger). Ctrl+Z cannot
  generate it because raw mode disables ISIG.
- **Trace:** default SIGTSTP stops the process with termios modified (raw),
  alt-screen active, mouse/bracketed-paste enabled; on SIGCONT the loop
  resumes without restoring modes or forcing a repaint/resize check (if
  `needs_paint` false no frame is redrawn, screen may be stale/cleared by
  shell output). Violates I1/I2 suspend-resume requirement.
- **Effect:** while stopped, shell/other jobs run on a raw alt-screen
  terminal; after `fg` display can be stale until the next edit; needs
  reset/repaint. Rare external trigger → P3.
- **Why tests miss:** hermetic tests never send signals; `test_tty_term` only
  smoke-checks ops pointers.
- **Fix direction:** handle SIGTSTP: restore termios/modes, re-raise default
  stop; on SIGCONT re-enter raw/alt/mouse/paste, mark full repaint and resize.

### TTY-12 — [P3][E2] I1 — `tcsetattr` result not verified with `tcgetattr` read-back

- **Location:** `src/platform/tty/tty_term.c:26-35` (`term_raw_enter` checks
  only `tcsetattr(...) != 0`; POSIX allows success when *any* part applied),
  `:38-45` (`term_raw_leave` ignores `tcsetattr` return entirely).
- **Trigger:** a terminal/driver that rejects part of `cfmakeraw` (e.g. serial
  line, unusual pty, unsupported flag/baud) returns success with partial
  application.
- **Trace:** code assumes full raw mode after one call; never compares
  `tcgetattr` result against expected `c_lflag`/`c_iflag`/`VMIN/VTIME`.
- **Effect:** partial raw mode (ECHO or ICANON or ISIG still set) → typed
  characters echoed/line-buffered or Ctrl+C raises SIGINT; editor appears
  broken until exit; leave path restores saved termios correctly if reached.
  Invariant explicitly requires read-back verification → P3 (no common
  platform trigger shown).
- **Why tests miss:** `test_tty_term` intentionally avoids real termios;
  fake ops cannot represent partial `tcsetattr`.
- **Fix direction:** after `tcsetattr`, `tcgetattr` and compare critical flags
  (or retry/refuse with error); check leave result and log/retry.

### TTY-13 — [P3][E2] I6 — Overlay text sanitizers pass C1 (`text_utf8`) and C0/DEL (`text_out`)

- **Location:** `src/platform/tty/tty_render.c:652-676`
  (`tty_render_text_utf8`: filters only `cp < 0x20 || cp == 0x7F`, leaves
  U+0080..U+009F); `:592-601` (`tty_render_text_out`: only `>= 0x80` → `?`,
  leaves C0/DEL); `tty_paint.c:250` (`utf8_put`).
- **Trigger:** filenames with valid UTF-8 C1 (bytes `C2 80..C2 9F`, e.g.
  `C2 9B` = U+009B CSI) shown in the minibuffer completion panel
  (`tty_minibuf_render` → `text_utf8`, `tty_prompt.c:862-863`) or Open Recent
  submenu (`tty_menu.c:384`); prompt/panel text after bracketed paste can
  contain C0 bytes into `text_utf8` (filtered) — `text_out` currently receives
  only constant labels (defense-in-depth gap).
- **Trace/effect:** C1 codepoint is placed in a cell and emitted as UTF-8
  (C2 9B) to the terminal — violates I6 "C1 must not be output". In this
  renderer the cell has `cp > 0x7F`, so `paint_run` sets `have_pos = false`
  and the next cell is preceded by ESC CUP, which aborts an 8-bit CSI/OSC/DCS
  on terminals that treat ESC as abort; terminals may still process the C1
  introducer or consume bytes until ST → terminal-dependent (see Needs live
  check). `text_out` would pass raw C0 if any future caller passes dynamic
  text.
- **Why tests miss:** `MinibufferRendersUtf8/WideGlyph` use ordinary UTF-8; no
  control/C1 filename test; `test_tty_paint` uses direct cell setup.
- **Fix direction:** in `utf8_at`/`tty_render_text_utf8` reject C1 ranges
  (`0x80..0x9F`) and map to `?`; in `tty_render_text_out` map all bytes
  `< 0x20` and `0x7F` to `?` as well; assert in one place that every emitted
  cp is printable or rendered as replacement.

### TTY-14 — [P3][E2] Residual — `render_status` reads past `text[1024]` when terminal has >1024 columns

- **Location:** `src/platform/tty/tty_render.c:500` (`char text[1024]`),
  `:519-523` (`for (c = 0; c < cols; c++) { uint8_t ch = text[c]; ... }`).
- **Trigger:** terminal/pty reporting `ws_col > 1024`
  (`tty_app_on_resize` clamps only minimum 4, `tty_app.c:191-192`;
  `ws_col` is up to 65535; e.g. very wide terminal, tmux default-size,
  `stty cols 2000` pty).
- **Trace/effect:** stack out-of-bounds read up to `cols` bytes; garbage bytes
  become status cells (may include controls emitted contiguously as in
  TTY-01) and can cross a guard page → SIGSEGV (unhandled signal → terminal
  left raw, edits lost). P3 (unusual width, bounded by 64 KiB read).
- **Why tests miss:** fake ops fixed at 80 columns; no wide-size test.
- **Fix direction:** clamp `cols` used for the loop to `sizeof text` and fill
  remaining cells with spaces, or build the row from the length of `text`.

### TTY-15 — [P3][E2] I1 — `tty_app_enter_screen` partial write failure leaves bracketed paste enabled

- **Location:** `src/platform/tty/tty_app.c:222-232` (`alt_entered = true`
  before writes; `bracketed = true` set only after all three writes succeed),
  `:238-253` (`leave_screen` sends `?2004l` only if `bracketed`).
- **Trigger:** `write_out(alt)` succeeds, `write_out("\x1b[?2004h")` succeeds,
  then `write_out(mouse)` fails (e.g. EIO/EPIPE mid-frame) → `enter_screen`
  returns false, main calls `leave_screen`.
- **Trace/effect:** `a->bracketed` is still false, so `leave_screen` sends
  mouse-off and alt-off but **not** `\x1b[?2004l`; terminal remains with
  bracketed paste mode on after br4 exits (shell pastes get `200~/201~`
  wrappers). P3.
- **Why tests miss:** fake write failure test only toggles all-or-nothing
  `write_ok=false` before any write; no partial-failure test.
- **Fix direction:** track each mode as soon as its enable sequence is
  successfully written (set `bracketed` immediately after the bp write
  succeeds), and always emit all disable sequences for attempted modes.

### TTY-16 — [P3][E2] I6/Residual — Incremental erase-to-EOL ignores reverse/underline flags

- **Location:** `src/platform/tty/tty_paint.c:354-365` (`blank_to_eol`
  branch resets SGR only when `ps->st->bg != DEFAULT`), versus
  `:280-287` (`paint_run` tail-erase resets when `bg != DEFAULT ||
  flags != 0`).
- **Trigger:** incremental diff whose changed span is all-default up to EOL
  while `BrdTtyPaintState.flags` carries REVERSE/UNDERLINE from an earlier
  paint (the statusline itself is always REVERSE and is the last row painted
  each frame, so `flags` is routinely non-zero; e.g. clearing a reversed
  selection/status change).
- **Trace/effect:** `paint_goto` + `\x1b[K` executes with active SGR reverse
  (and underline) → erased tail is drawn highlighted/underlined instead of
  blank on terminals applying SGR attributes to erased cells. Cosmetic P3.
- **Why tests miss:** `EraseTailToEol` / `EraseTailResetsColoredBg` start from
  a fresh paint state and only test colored bg, not reverse/flags.
- **Fix direction:** use the same reset condition as the seq-tail path
  (`bg != DEFAULT || flags != 0`) and reset `fg/bg/flags` before `\x1b[K`.

### TTY-17 — [P3][E2] I3 — POSIX read/wait seam conflates EOF/EAGAIN/errors; POLLHUP checked before POLLIN; POLLERR spins

- **Location:** `src/platform/tty/tty_term.c:47-54` (`term_read_bytes`
  returns 0 for n == 0 and all errors incl. EAGAIN/EINTR/EIO), `:94-103`
  (`term_wait_ms`: returns -1 on `POLLHUP` before checking `POLLIN`; any
  other event bit returns 1; only EINTR maps to 1).
- **Trigger:** (a) tty hangup with bytes still buffered (`POLLIN|POLLHUP`):
  poll returns -1 → `tty_app.c:327-330` quits immediately, discarding typed-
  ahead input (e.g. a Ctrl+S or text sent just before master close / SSH
  drop). (b) `POLLERR`/`POLLNVAL` without HUP: poll returns 1 forever, read
  returns -1→0, loop busy-spins until killed. (c) EOF vs EAGAIN cannot be
  distinguished by the caller.
- **Effect:** lost pending input on hangup; potential 100% CPU spin on error
  condition; violates I3 "EINTR, EAGAIN, EOF, hangup, short read are distinct
  outcomes".
- **Why tests miss:** `test_tty_term` has no real tty; fake ops return
  scripted ints, no poll flags tested.
- **Fix direction:** distinguish `n == 0`/EOF/EAGAIN/error via explicit codes
  or `errno` passthrough (map read EOF only when 0 and VMIN==0 can't know, so
  use poll first / `read` with POLLIN handling), handle `POLLIN` before
  `POLLHUP`, return -1 on `POLLERR/POLLNVAL` or `POLLHUP` without `POLLIN`.

### TTY-18 — [P3][E2] I5 — CSI `R` cursor-position report decoded as F3 key press

- **Location:** `src/platform/tty/tty_decode.c:167-178`, specifically
  `:177` (`case 'R': ev_key(d, BRD_TTY_KEY_F3, mods); return;`), and
  `tty_keys.c:113-114` (F3 = Find Next / Find Prev).
- **Trigger:** a terminal reply `ESC [ <row> ; <col> R` arrives on stdin
  (response to a DSR `CSI 6 n` left pending by a previous program, a
  terminal/multiplexer CPR on resize/font change, or injection). `csi_param`
  ignores parameters and `final == 'R'` maps to F3.
- **Trace/effect:** decoder emits `EV_KEY F3`; in normal mode this runs
  `TTY_ACT_FIND_NEXT` (opens Find prompt or jumps caret/selection to a match)
  without user intent; violates I5 "late terminal replies are never executed
  as commands". P3 (state/UI action, no data loss).
- **Why tests miss:** `ArrowsAndModifiers` tests `CSI A/B/C/D` and
  `CSI 1;5B`; no CPR fixture; no F3 collision test.
- **Fix direction:** only map `'R'` to F3 when the sequence has no parameters
  (or comes from SS3 `ESC O R`); treat parameterized `CSI ... R` as a cursor
  report event (ignored or surfaced as position).

### TTY-19 — [P3][E2] Residual — Save As mutates `sess.path` before the save succeeds

- **Location:** `src/platform/tty/tty_prompt.c:630-637` (`mb_execute`
  SAVE_AS: `snprintf(s->path, ..., path); s->has_path = true;
  tty_minibuf_close(a); (void)tty_session_save(a);`).
- **Trigger:** Save As to a path that fails (nonexistent directory,
  permission denied, read-only FS).
- **Trace/effect:** on failure `a->msg` shows the error and the document
  stays dirty (no false-saved), but `sess.path`/`has_path` now point at the
  failed destination; the original filename is forgotten, subsequent Ctrl+S
  retries the failing path, and closing/confirm-save writes the wrong target
  instead of the original. P3 (limited, recoverable via Save As again).
- **Why tests miss:** `SaveAsWritesPath` only tests the success path.
- **Fix direction:** stage the new path in a local/temporary, call save
  against it, and commit `s->path`/`has_path` only on success; on failure
  leave the previous path intact.

### TTY-20 — [P3][E2] Residual — `BrdTtyCell.seq_len` truncates clusters longer than 255 bytes

- **Location:** `src/platform/tty/tty_render.c:46-60` (`cell_put` casts
  `seq_len` to `uint8_t`), `:98-100` (`seq_len = e->byte_len` from
  `BrdCmapEntry`), `tty_paint.c:299-300` (emits `cell->seq_len` bytes);
  core `brd_cluster.c:47-160` lets a cluster absorb arbitrarily many
  combining marks (no total byte cap; only component count caps at 16).
- **Trigger:** a line containing a base character followed by ~85+ combining
  marks (each 2–3 UTF-8 bytes) so `byte_len > 255`.
- **Trace/effect:** `seq_len` wraps modulo 256 (e.g. 301 → 45); `seq_hash` was
  computed over all 301 bytes, so identity/repaint works, but only the first
  truncated bytes are emitted — the rest of the combining sequence is never
  displayed. Display-only (file content intact). P3.
- **Why tests miss:** fixtures never exceed short clusters; `fill_entry` not
  unit-tested for long clusters.
- **Fix direction:** make `seq_len` uint16/uint32 or cap cluster byte length in
  `brd_cluster_next` and render an overflow marker.

## Needs live check

1. **macOS `poll(2)` on tty device descriptors** (`tty_term.c:94-103`): `poll`
   on ttys is documented as not supporting device descriptors on macOS; verify
   input readiness/timeout behavior (idle CPU, key delivery) on macOS 14+.
   (Skill-listed platform risk.)
2. **Clipboard helper blocking without bound** (`tty_clip_exec.c:53-111`):
   `popen_ready`/`popen_read`/`pclose` wait forever; verify on Linux/macOS with
   a frozen X selection owner / hung `xclip`/`xsel`/`pbpaste` / daemon holding
   the pipe / DISPLAY unset / Wayland; does first paste freeze the editor
   (I9, I7)? Also check `popen_ready` probe side effects and 3 sequential
   spawns.
3. **SSH disconnect / terminal hangup on both platforms** (`tty_app.c:43-48`,
   `tty_term.c:94-103`): SIGHUP path sets `quit` and main runs leave_screen
   (raw/alt restored?) but unsaved edits are lost (no recovery module); also
   whether `read(2)` returns EOF/EIO before poll and whether `POLLHUP` with
   pending bytes discards input.
4. **OSC 52 via tmux / terminals** (`tty_decode.c:296-326`,
   `tty_clip.c:130-153`): tmux rewriting/ST vs BEL, refusal reply `?` with BEL
   is 8 bytes and rejected by `len < 9` (`tty_clip.c:135`) → paste deadline
   fallback; verify real terminal behavior and whether `osc52_available`
   remains false.
5. **C1 controls in file content** (`tty_render.c:98-116`): xterm/kitty/
   tmux/Alacritty handling of UTF-8 U+0080–U+009F (U+009B/009D/0090) emitted
   between CUPs; does parser desync or OSC/DCS swallow output? Also SO/SI
   (0x0E/0x0F) charset persistence after alt-screen exit on real terminals.
6. **Late CPR / resize replies** (`tty_decode.c:177`): feed `CSI 24;80 R`
   after startup; verify it is treated as F3/find; test with a terminal that
   emits CPR on resize (macOS Terminal/iTerm2/tmux) and with a preceding DSR
   query program.
7. **`SIGPIPE` / stdout pipe closure** (`tty_app.c:43-48`, `tty_term.c:76-92`):
   run `br4 file | head -c 0` with stdin a tty; confirm process dies on
   SIGPIPE and terminal is left raw/alt-screen + mouse mode; compare after
   fix.
8. **`tcsetattr` partial-application terminals** (`tty_term.c:26-35`): serial
   console / pseudo-tty emulators with restricted termios flags; confirm
   whether partial raw mode occurs without read-back.
9. **Clipboard exec write path** (`tty_clip_exec.c:104-111`, only tests call
   it today): if wired later, `fwrite` to a helper that exits early raises
   SIGPIPE in br4 (unignored) — verify after SIGPIPE ignore fix.
10. **`EV_OSC52` response after timeout (`tty_app.c:312-318`)** with a real
    terminal adding latency (tmux): confirm double paste when response arrives
    after 300 ms fallback.

## Suspected

- **`ev_text_cp` accepts surrogate and out-of-range codepoints**
  (`tty_decode.c:63-86`, used by kitty CSI u `:180-191` without range check
  and modifyOtherKeys `:226-233` with `<= 0x10FFFF` including surrogates):
  surrogates become U+FFFD via core `brd_edit_text`; codepoints >0x10FFFF
  encode invalid leads/wrap. No proven security/memory impact found — suggest
  rejecting `0xD800..0xDFFF` and `>0x10FFFF` at decode.
- **Live-find query sanitized, Enter-search raw** (`tty_prompt.c:508-509`
  uses `brd_sesc_sanitize_external` on `mb.buf`, while
  `tty_minibuf_find_again` `:404-409` and `mb_execute` `:641-642` copy raw
  bytes): invalid-UTF-8/escape-looking queries highlight different matches than
  Enter selects. Needs a test to confirm observable mismatch.
- **`tty_clip_exec` unbounded clipboard memory** (`popen_read`
  `tty_clip_exec.c:82-93` doubles `cap` without limit): huge X clipboard could
  exhaust memory; no cap shown reachable beyond self-inflicted clipboard size.
- **`tty_session_commit_settings` OOM silently truncates settings.ini**
  (`tty_session.c:361-431`, `buf_add` drops on realloc failure while `out`
  stays non-NULL): only under allocation failure; would rewrite file minus
  sections. Not reproduced.
- **`tty_dict` decoder OSC 52 minimal BEL response rejected**
  (`tty_clip.c:135` requires `len >= 9`; `ESC]52;c;?\x07` = 8 bytes): static
  length mismatch; harm is paste timeout fallback (already covered by TTY-07);
  put here because impact depends on terminal reply form.
- **`tty_menu` static `g_dyn` / unchecked `a->menu.item` in
  `render_dropdown`** (`tty_menu.c:409`): currently all mutators keep item in
  range; unvalidated if a future path changes `menu.item` without reset.
- **`tty_app_init` failure path** (`tty_app.c:103-111`): `flo_pool_create`
  failure returns false after loading MRU/prefs and installing signals; main
  prints only if `app.msg[0]` (empty) → no diagnostic, no `tty_app_close` →
  MRU/prefs leak at exit (process exit only).
- **Config dir 0755** (`tty_file_io.c:215-219`): MRU/prefs/settings world-
  readable; privacy note only (recovery absent).
- **`tty_term` `write_out` EAGAIN/EIO mapped to `false` → app quits with
  failed` (`tty_term.c:83-89`, `tty_render.c:773-778`): if stdout is inherited
  O_NONBLOCK, paint fails instead of retrying; not reproduced.
- **`tty_decode` OSC-52 oversized drop resumes parsing payload as keys**
  (`tty_decode.c:438-441`): after 8 MiB the rest is interpreted as input;
  bounded but could inject keys from a giant OSC (needs 8 MiB input, not a
  practical attack).

## Referrals

- **Core contract gap (brd_sesc/brd_cluster):** `brd_sesc_decode` keeps ASCII
  C0/DEL and valid-UTF-8 C1 codepoints as normal text, and
  `brd_cluster_next` has no control category (`src/core/brd_sesc.c:273-330`,
  `src/core/brd_cluster.c:47-160`); consequence for renderer is TTY-06. Core
  sanitizer contract should define whether internal text may contain raw
  C0/C1 or only escapes.
- **Core save contract (`brd_doc_serialize` / `brd_doc_mark_saved`)** is used
  correctly by tty for serialization failure; no core defect found in scope.
- **Recovery absent in snapshot:** `tty_session.h:9-14` states recovery is
  deferred to T4; no `tty_recovery.c`/`tty_elevate.c`/`tty_exec.c`/
  `tty_print*.c`/`tty_path_hist.c`/`tty_sha256.c` exists in CMake ledger.
  I10 and recovery sub-items of I8 are **n/a**, not clean; SIGHUP/EOF loses
  unsaved edits by design until recovery lands (coverage gap).
- **Policy script out of date with I7:** `tests/check_fs_policy_tty.cmake:19-30`
  whitelists `popen(` in `tty_clip_exec.c` under comment "fixed argv, no user
  data"; shell/PATH invariant violation is TTY-10.
- **Test helper bug:** `tests/test_tty_app.c:1128-1130`
  (`ByteFeedingEqualsWholeChunks` builds `ops2 = fake_ops(&f)` instead of
  `fake_ops(&g)`), so chunk target/out capture mismatch; this test still
  passes accidentally but does not test the second app independently.
- **`tty_file_write_direct` appears unused in prod** (only tests call it);
  header comment mentions recovery/MRU settings — dead code until recovery
  lands.
- **`app_oom_report` writes raw stderr while alt-screen active**
  (`tty_app.c:26-31`): OOM detail text bypasses terminal exit/sanitization;
  core OOM hook referral (one line, no exploit path found).

## Coverage ledger

Ledger source: `CMakeLists.txt` `BRED4_TTY_SOURCES` (9) +
`BRED4_TTY_APP_SOURCES` (7) + `src/platform/tty/tty_main.c` (1) = 17 `.c`;
all 16 `.h` in `src/platform/tty/` also inspected. **33/33 checked, 0 n/a,
0 not reviewed.** (`.c` files listed individually; headers grouped on the
matching module row.)

| File | Invariants | Status / functions inspected |
|---|---|---|
| `src/platform/tty/tty_main.c` | I1,I2 | checked — `main` (init/load/enter/loop/leave/close, exit code, debug invisibles) |
| `src/platform/tty/tty_app.c` | I1,I2,I3,I4,I7,I8 | checked — `app_oom_report`, `app_install_signals`, `sig_quit_handler`, env seams, `tty_app_init/close/load/install`, `tty_app_on_resize`, `enter/leave_screen`, `close_request`, `drain_and_dispatch`, `dispatch_popped`, `tty_app_iterate` |
| `src/platform/tty/tty_app.h` | I8,I5 | checked — `BrdTtyApp` fields, modes, paste/OSC state, defaults |
| `src/platform/tty/tty_term.c` | I1,I2,I3,I4,I7 | checked — `winch_handler`, `term_raw_enter/leave`, `term_read_bytes`, `term_get_size`, `term_winch_pop`, `term_write_out`, `term_wait_ms`, `term_now_us`, `tty_term_ops` |
| `src/platform/tty/tty_term.h` | I3,I4 | checked — ops contract |
| `src/platform/tty/tty_decode.c` | I5,I3 | checked — event queue (`ev_push`), `ev_text_cp`, `csi_param/csi_mods/csi_dispatch`, `seq_complete/dispatch`, OSC (`osc_byte/emit`), paste (`paste_hold_step/paste_feed`), `tty_decode_feed/flush/pop/close` |
| `src/platform/tty/tty_decode.h` | I5 | checked — structs, caps, event contract |
| `src/platform/tty/tty_keys.c` | I1–I8 | checked — bind table, `bind_match`, `clip_osc52_emit`, `tty_keys_paste_via_exec`, `start_paste`, `pane_view_copy`, `split_toggle`, `tty_keys_exec_action`, confirm/menu/prompt/settings dispatch, mouse (`mouse_point/row_line/select_lines/select_word/press`, `tty_keys_mouse`), `event_text`, `event_key`, `paste_chunk`, `paste_end`, `tty_keys_event` (all event kinds) |
| `src/platform/tty/tty_keys.h` | I5,I7 | checked — action enum, entry points |
| `src/platform/tty/tty_render.c` | I6,I8,residual | checked — `seq_hash_of`, `cell_put`, `style_fg`, `fill_entry`, `map_entry_at`, `row_sel`, `entry_selected`, `assign_styles`, `highlight_cells`, `blank_row`, `fill_eol_marks`, `fill_row`, `caret_screen`, `status_details`, `render_status`, `render_gutter`, overlay helpers, `utf8_at/width/put`, `tty_render_text_utf8/out/cells/byte_at_cell/suffix`, `tty_render_paint` |
| `src/platform/tty/tty_render.h` | I6 | checked — overlay/frame APIs |
| `src/platform/tty/tty_paint.c` | I4,I6,residual | checked — `cell_is_default/eq`, out buffer (`out_init/close/clear/reserve/put/str/u32`), `tty_screen_init/resize/close/at`, `utf8_put`, `paint_goto/sgr/attr_eq`, `paint_run`, `tty_paint_diff` |
| `src/platform/tty/tty_paint.h` | I6 | checked — cell/screen/paint-state contract |
| `src/platform/tty/tty_prompt.c` | I5,I6,I8 | checked — `tty_prompt_lcp`, minibuf state/begin/close/open_flow, prefill (`mb_prefill_copy/find_prefill`), editing (`mb_insert/delete/move/paste`), completion (`mb_segment/seg_match/splice/dup/load_candidates/completion`), history (`hist_push/find_push_history`), find (`tty_minibuf_find_again`, `tty_find_live_tick`), replace (`mb_replace_spans/all`), execution (`mb_expand/execute`), keys (`mb_history/toggle_flag/tty_minibuf_key`), render/click/caret |
| `src/platform/tty/tty_prompt.h` | I5 | checked — minibuf structs/API |
| `src/platform/tty/tty_menu.c` | residual | checked — item tables, dynamic Open Recent (`open_recent_items`, `sub_items_of`), `cur_section/items/focus`, `run_item`, `move_focus/section`, `menu_letter`, `tty_menu_toggle/key/click`, render (`section_x/panel_width/render_row/render_dropdown/render_bar/tty_menu_render`) |
| `src/platform/tty/tty_menu.h` | residual | checked — menu state/API |
| `src/platform/tty/tty_session.c` | I8,I6 | checked — `diag_lang_for/eq_ci/jsonc_basename/utf8_basename/json_mode_for_path/diag_mode_for/diag_attach/attach_language`, `tty_session_init/close/install_new/open_file/capture_view/save/load_mru/commit_mru/load_prefs/commit_prefs`, `tty_settings_apply/load_settings`, `buf_add`, `tty_session_commit_settings` |
| `src/platform/tty/tty_session.h` | I8 | checked — session struct/API/docs (recovery absent) |
| `src/platform/tty/tty_file_io.c` | I8,I10 | checked — `stat_mtime_ns`, `tty_file_read_bytes`, `tty_file_write_atomic`, `tty_file_write_direct`, `tty_file_stat_ex/equal`, `list_cmp/list_dir/free`, `tty_file_config_dir`, `tty_file_make_dir`, `tty_file_expand_path` |
| `src/platform/tty/tty_file_io.h` | I8 | checked — FS-owner contract |
| `src/platform/tty/tty_clip.c` | I5,I6 | checked — base64 encode/decode, `tty_clip_osc52_encode/decode`, store init/close/get/set |
| `src/platform/tty/tty_clip.h` | I5 | checked — codec/store contract |
| `src/platform/tty/tty_clip_exec.c` | I7,I9 | checked — tool table, `exec_read/write`, `popen_ready/read/write`, backend setter, `tty_clip_exec_read/write` |
| `src/platform/tty/tty_clip_exec.h` | I7 | checked — seam/API |
| `src/platform/tty/tty_settings.c` | residual | checked — `item_on/item_value/settings_toggle/dialog_box/begin/key/click/render` |
| `src/platform/tty/tty_settings.h` | residual | checked — settings API |
| `src/platform/tty/tty_scan.c` | residual,I9 | checked — `tick_now/elapsed_ms/quiet_touch/active`, `lex_target`, `scan_lex_budget`, `row_repairable`, `scan_repair_visible/missing`, `scan_lex_step`, `scan_diag_run`, `tty_scan_pending/tick/prime/progress` |
| `src/platform/tty/tty_scan.h` | residual | checked — scan driver API |
| `src/platform/tty/tty_theme.c` | residual | checked — `tty_theme_dark`, `tty_color_quantize_256` |
| `src/platform/tty/tty_theme.h` | residual | checked — palette |
| `src/platform/tty/tty_vmem.c` | I7 (mem) | checked — `page_size`, `align_range`, `p_reserve/release/commit/decommit`, `tty_vmem_ops` |
| `src/platform/tty/tty_vmem.h` | — | checked — VMemOps contract |

Policy scripts and tests inspected: `tests/check_fs_policy_tty.cmake`,
`tests/check_test_hermetic.cmake`, `tests/check_core_pure.cmake`,
`tests/test_tty_decode.c`, `tests/test_tty_paint.c`, `tests/test_tty_clip.c`,
`tests/test_tty_term.c`, `tests/test_tty_file_io.c`, `tests/test_tty_theme.c`,
`tests/test_tty_prompt.c`, `tests/test_tty_scan.c`, `tests/test_tty_app.c`
(UTEST index + helper/targeted bodies: bootstrap, open, paste, save, save-as,
find, settings, menu, resize, clipboard, MRU, split). **12 checked, 0 n/a,
0 not reviewed** (app test inspected by index + key bodies, not every line).

## Checked and clean

- `tty_clip.c`: base64 encode/decode bounds and padding validation (strict
  `mod 4`, tail pads, invalid char rejection); OSC 52 encode buffer sizes;
  store get/set ownership; `tty_clip_get` `has`/empty contract matches
  `brd_edit` seam; `tty_clip_set` frees previous first.
- `tty_decode.c`: bounded sequence buffer (64 bytes resets with progress);
  split-feed paste closer handling and `paste_hold` alias safety (refuted);
  UTF-8 pass-through; C0 normalization; mouse SGR 1006 parameter bounds
  (b,w,x,y ranges, button filtering); `tty_decode_flush` bare ESC; `ev_push`
  ring arithmetic when capacity not exceeded.
- `tty_paint.c`: full repaint vs incremental diff change detection;
  continuation-cell handling; wide-glyph CUP re-anchoring; erase-to-EOL tail
  semantics; SGR reset before seq-tail erase; out buffer growth bounds;
  screen resize initialization; `tty_screen_at` bounds checks.
- `tty_render.c` (aside from listed findings): gutter width/digits bounds;
  style span binary search; selection/highlight/underline composition;
  wrap/caret cell conversions; overlay clip checks; UTF-8 scalar validation
  (`utf8_at` rejects overlong/surrogate/out-of-range); panel/status truncation
  cursors; `tty_render_paint` write failure propagates `failed+quit`;
  `caret_screen` clamping.
- `tty_app.c`: raw_enter/alt_entered bookkeeping on normal and failed paths;
  alt/bp/mouse leave sequence on normal exit (`leave_screen` always called by
  `main` after loop, including `failed`); `drain_and_dispatch` loop/event pop
  ordering; `tty_app_iterate` winch-before-resize, timeout flush ordering;
  `tty_app_install` edit-state close/reinit ordering and doc ownership;
  `tty_app_close` cleanup order (`flo exit` marker after leave_screen from
  `main`); `tty_app_load` failure path (`close` called by `main`).
- `tty_term.c`: saved termios captured once (`g_raw` guard); `TCSANOW` leave
  restores exact snapshot on EOF/SIGINT/SIGTERM/SIGHUP path; `SIGWINCH` flag
  single `volatile sig_atomic_t` store (async-signal-safe); `write_out` EINTR
  retry and short-write loop; monotonic clock conversion; `get_size` zero
  guard.
- `tty_session.c`: dirty/saved ordering (`tty_file_write_atomic` success
  before `saved_once`/`brd_doc_mark_saved`; failure leaves dirty and emits
  error); `brd_file_from_mem` ownership on failure per core contract;
  `brd_doc_from_file` failure closes file; MRU/prefs merge read-discard-merge
  semantics; settings INI section preservation logic (excluding `[tty]` and
  `[tty-extra]`); `tty_settings_apply` after install; env overrides; open
  failure leaves previous document untouched.
- `tty_file_io.c`: `tty_file_read_bytes` fstat-on-same-fd baseline, EINTR
  retry, short/zero read handling, 2-NUL pad, `BRD_MAX_FILE_SIZE` refusal
  before malloc; `tty_file_stat_ex` missing-vs-error distinction;
  `tty_file_list_dir` sorted entries/dot filtering/free; config dir XDG/HOME
  precedence and truncation check; `expand_path` `~user` rejection.
- `tty_prompt.c`: `tty_prompt_lcp` cap; minibuf buffer capacity logic
  (`mb_insert` room clamp, UTF-8 boundary moves/deletes); completion candidate
  allocation/limit/dedup; history ring bounds (256-byte entries, 16 cap);
  live-find cap 20000 matches and debounce clock; replace span indexing and
  sanitize; goto line number clamp; prompt render clipping; `mb_replace_spans`
  frees sanitized replace buffer.
- `tty_menu.c`: disabled-item handling, submenu building bounds (16 cap),
  letter hotkey cycling, click row/column bounds, panel width clipping to
  screen, render clipping.
- `tty_scan.c`: budgeted loops using virtual clock (no wall-clock sleeps);
  quiet-window gating; evict band clamping; `tty_scan_progress` bounds/zero
  line guard.
- `tty_settings.c`: toggles applied to both panes, ambiwidth persisted-not-
  applied comment, settings render clipping, click mapping within dialog box.
- `tty_vmem.c`: page rounding matches `tests/posix_vmem.c` contract; MAP_NORESERVE
  reserve; commit/decommit protect state; `flo_pool` reserve size is page
  aligned.
- `tty_theme.c`: palette values match win k_dark conversion; deterministic
  256-color quantizer bounds (0..231/232..255); tested values exact.
- `tty_clip_exec.c`: backend seam; no user data on command line (hardcoded
  strings); pclose status checked; popen failure returns false.
- Tests/hermetic: no real tty/focus/Sleep in `test_tty*`; virtual clock used in
  `test_tty_app`/`test_tty_scan`; `TtyClipExec.BackendSeam` restores backend;
  `check_fs_policy_tty.cmake`/`check_test_hermetic.cmake`/`check_core_pure.cmake`
  satisfy their stated checks (modulo policy gap referral).

## Not reviewed

- **Elevated save (I10), `tty_exec`, `tty_elevate`, `tty_print*`,
  `tty_path_hist`, `tty_sha256`, `tty_recovery`:** referenced by the skill
  but absent from this snapshot's CMake ledger and directory; no root-side
  code to inspect → I10 and recovery-specific parts of I8 are `n/a`, not
  clean. (`tty_file_io.h` mentions recovery in a comment only.)
- **Full `src/core/**` audit:** only contract call sites listed in Method;
  core internals (decoder correctness, save encoder, diagnostic/language
  subsystems, wrap math) are out of scope (separate core audit).
- **Win32/macOS platform layers:** out of scope, except POSIX/macOS `ifdef`
  in `tty_file_io.c` and `tty_vmem.c` read statically; no macOS build.
- **Runtime execution:** no build, no tests, no live terminal probes, no
  sanitizers — base build/ctest counts pending from coordinator.
- **Generated tables/files** (`brd_lex_vm_blob.c`, width tables etc.) not
  audited beyond width lookup contract.

## Severity table

| Severity | Evidence E1 | Evidence E2 | Total |
|---|---|---|---|
| P1 | 0 | 4 (TTY-01, TTY-02, TTY-03, TTY-04) | 4 |
| P2 | 0 | 5 (TTY-05, TTY-06, TTY-07, TTY-08, TTY-09) | 5 |
| P3 | 0 | 11 (TTY-10 … TTY-20) | 11 |
| **Total** | **0** | **20** | **20** |

E3 (Needs live check): 10 items listed above (not counted as Findings).
Suspected: 10 candidates listed above (no priority).

## TOP-3

1. **TTY-01 (P1, E2)** — statusline raw C0 from filename/message: complete
   terminal escape sequences (OSC 52 clipboard write, title, mode changes)
   execute from opening a crafted filename or pasting an ESC query into Find.
2. **TTY-02 (P1, E2)** — atomic save replaces symlinks/hard links and marks
   clean while the real target file is never updated (false saved, destroyed
   link).
3. **TTY-03 (P1, E2)** — decoder's 32-event queue silently drops input events
   when one read yields >32 events (non-bracketed paste loses all but ~16
   lines), plus leak of a dropped OSC 52 buffer.

## Tests / tools

1. **Decoder overflow test** (hermetic, `test_tty_decode`): feed a single
   ~2 KiB non-bracketed paste (e.g. 100 short lines) through one
   `tty_decode_feed` + drain; assert every byte of input arrives as events
   (currently only 32 events delivered). Also feed 40 SGR mouse events in one
   chunk.
2. **Output-sanitization test** (hermetic, `test_tty_app` with captured fake
   `write_out`): open files with (a) ESC/OSC/C1 in name, (b) `0x0E`, `0x1B`,
   `C2 9B`, `0x07` in content; assert no byte `< 0x20` (other than the
   renderer's own CSI/CUP/SGR/OSC 52 frames) and no C1 UTF-8 sequence emerges
   from cells/text; exercise statusline, completion panel and Open Recent menu.
3. **Save-preservation test** (`test_tty_file_io` + `test_tty_app`): create
   `real` mode 0755, symlink `link -> real`; open `link`, edit, save; assert
   `link` is still a symlink, `real` has new content, `real` mode is 0755;
   also verify temp mode and parent-dir fsync via a small LD_PRELOAD/`strace`
   check (manual) or a `stat` assertion.
4. **OSC 52 flow test** (`test_tty_app` with stub exec failing): fresh app
   (`osc52_available` default), Ctrl+V; assert OSC 52 query is emitted (or
   fix decides exec-first policy) and timeout path; also feed an unsolicited
   `ESC ]52;c;…` with `paste_pending == false` and assert buffer/clipboard
   unchanged.
5. **Property/fuzz harness for `tty_decode_feed`** (hermetic): random byte
   streams through split/whole feeds with a property that concatenated
   TEXT/PASTE payloads equal the input modulo recognized keys, event count
   never silently truncated, and flush always resolves/abandons ESC; plus a
   small signal/pipe smoke test outside ctest (manual pty) for SIGPIPE cleanup.
