# A second opinion on the `br4` TTY audit skill

I have not seen the `br4` source, the two existing skills or the 2025-11 findings. What follows is design advice. Claims about yield are predictions, and section 5 shows how to test them.

## Summary

Don't copy the Win32 skill's sequence. Keep its report format and memo-log step, but drive the TTY audit with **invariants**, and use layers only to **account for coverage**.

| Question | Recommendation |
|---|---|
| Scope shape | Invariants find, layers count |
| Verification | Hermetic or static proof is enough; a pty harness is optional corroboration |
| Severity | One P1–P3 axis, plus a separate evidence label |
| Boundaries | Decide by the lowest layer at which the defect reproduces |

## 1. Scope shape

### Recommendation

Each pass takes one invariant and follows it across every file that can affect it. A ledger then lists every in-scope file once, with the invariants that apply and a status: `checked`, `n/a` or `not reviewed`.

I expect this to yield more *proven* findings than a layer walk, because each invariant states what a violation looks like. "Review signals and lifecycle" does not. Terminal defects also tend to cross layers: raw-mode balance involves startup, the sudo prompt, printing, signals and fatal errors.

Generate the file list from CMake (sources of the `br4` target minus those of the core target), not from a directory glob.

### Checklist to keep

| ID | Invariant | What to check |
|---|---|---|
| I1 | **Terminal modes balance** | Every mode entered (termios, alternate screen, cursor, bracketed paste, mouse, keyboard protocol) is restored on normal exit, fatal error, catchable signals, suspend/resume and around children. The original termios is saved once. `tcsetattr` results are verified, since it reports success if *any* change was applied. |
| I2 | **Signal safety** | Handlers call only async-signal-safe functions and preserve `errno`. A resize cannot be lost between testing the flag and blocking (self-pipe or `pselect`). |
| I3 | **Read contract** | `EINTR`, `EAGAIN`, EOF, hangup, short reads and split sequences are distinct outcomes. EOF does not spin. The lone-ESC timeout is bounded. |
| I4 | **Write contract** | Short writes, `EINTR`, `EAGAIN`, `EPIPE` and `EIO` are handled. `SIGPIPE` is ignored by the editor and reset to default in children. |
| I5 | **Parser resynchronisation** | Buffers and parameters are bounded, progress is guaranteed, and unterminated or unknown sequences recover. Paste content and late terminal replies never run as commands. |
| I6 | **One sanitising output sink** | File content, file names, `errno` text, child output, recovery metadata and settings cannot emit C0, DEL or C1 controls. Enumerate *all* terminal writes. |
| I7 | **Descriptor and child ownership** | Close-on-exec, one `waitpid` per child, `_exit` after failed exec, no shell, safe `PATH` and argument handling. Check for pipe deadlock, and for clipboard helpers that daemonise while holding a pipe open. |
| I8 | **Save and recovery truth** | No "saved" state or cleared dirty flag before verification. Recovery files are private. Signals and hangup during save leave a usable old file or recovery copy. |
| I9 | **Bounded or cancellable waits** | This covers `accept`, child waits, pipe I/O and terminal replies. |
| I10 | **Elevated-save trust** | Socket directory permissions, peer credentials, frame length limits, `sun_path` length, symlink and time-of-check races, and what the root side validates itself. |

Keep the Win32 skill's ownership map and error-path traces as *methods* inside I7 and I8, not as separate phases.

### Failure modes

- Invariant passes miss ordinary logic bugs, such as a wrong key mapping or a bad `lp` option. Add one short, time-boxed "residual" pass over ledger files that matched few invariants.
- `n/a` becomes a way to skip files. Require a short reason.
- A long checklist produces shallow ticks. Require each `checked` to name the function or path examined.

### Prototype model

Run I1, I3+I4 and I6 only. Find sites by searching for termios calls, `read`/`write`/stdio, signal registration and `fork`/`exec`.

## 2. Verification

### Recommendation

Label every finding with one evidence level:

| Label | Meaning | Listed as |
|---|---|---|
| **E1 Executed** | A hermetic reproducer fails | Finding |
| **E2 Traced** | Complete static path: trigger, each step with `file:line`, violated contract, effect | Finding |
| **E3 Live** | Depends on kernel, terminal or external tool behaviour not yet observed | "Needs live check" |
| **Suspected** | A step in the path is missing | Separate appendix, no priority |

E2 must be acceptable. Many signal and cleanup defects are clearer as a path than as a test.

| Area | Hermetic proof | Seam needed | Still live-only |
|---|---|---|---|
| Decoder | Table cases, chunk splits, fuzz | Bytes in, events out | Which bytes a given terminal sends |
| ESC timeout | Virtual clock | Injected clock and wait | Latency over ssh |
| Read/write errors | Scripted `EINTR`, `EIO`, short counts | Injected I/O functions | What a real disconnect delivers |
| Mode balance | Record enter/leave calls on each exit path | Injected termios and write | How an emulator renders the result |
| Signals and resize | Call the handler's logic at chosen points | Flag and wait hooks | Delivery and timing |
| Output injection | Capture painter output, assert no unapproved controls | Output sink | Emulator-specific interpretation |
| OSC 52 | Exact bytes, size limit, fallback choice | Sink and process runner | Acceptance, truncation, tmux forwarding |
| Child processes | Fake runner: exec failure, early exit, partial frames | Spawn/wait interface | `sudo`, PAM and CUPS behaviour |

Two properties are especially worth fuzzing:

- **Split invariance:** the same input split at any boundary gives the same events, apart from the defined ESC timeout.
- **Recovery:** after malformed input and a stated terminator or bound, a known key decodes correctly.

A pipe or socketpair is not a tty (`tcgetattr` fails on it), so mode tests need injected functions. Where the code has no seam, the audit should record "not hermetically testable" and recommend the seam, without adding it.

### Should a pty harness be required?

**No.** It would conflict with the hermetic-test rule, depend on timing, and differ by platform (`script` takes different arguments on Linux and macOS). A passing pty run also says little about races or emulator behaviour. Allow it as optional, manually run corroboration, recording the OS, terminal, command and observed bytes.

Live checks worth listing explicitly:

- ssh disconnect on both platforms;
- the `sudo` password prompt and return to raw mode, including with `use_pty` (the default since sudo 1.9.14);
- OSC 52 through tmux;
- on macOS, any `poll` on a device descriptor, because its man page says `poll` does not support devices.

Decide whether the audit may write throwaway reproducers. I would allow them in a temporary directory outside the source tree, with their source quoted in the report. This keeps the audit read-only. Note that fuzzing needs a toolchain with libFuzzer, which Apple's Xcode clang does not ship.

### Failure modes

- The fake behaves unlike POSIX. State the assumed contract beside each scripted result.
- A green ASan/TSan run is treated as proof of signal safety. It is not.
- A fuzzer finds only crashes because it has no properties to assert.

### Prototype model

Decoder table and split tests, a capturing output sink, and written traces for everything else.

## 3. Severity

### Recommendation

Keep one P1–P3 axis. A second terminal-hazard axis would make reports harder to rank and would not compare with the Win32 and macOS ones. Rate by **consequence and reachability**, and keep evidence separate.

- **P1:** lost or corrupted user data, false "saved" state, crossing a privilege boundary, or untrusted data causing actions or clipboard writes, in a plausible scenario.
- **P2:** session unusable, terminal needs `reset`, hang that requires killing the editor, or a bounded failure with a workaround.
- **P3:** cosmetic or self-healing, or defence in depth with no demonstrated harm.

| Hazard | Default | Raise or lower when |
|---|---|---|
| Raw mode or alternate screen left after a handled exit | P2 | P1 if it also blocks saving or recovery |
| Control sequences from file name or content reach the terminal | **P1** | P2 if the reachable bytes can only garble the display |
| Pasted bytes interpreted as editor commands | P1 | P2 if they cannot modify, save or discard |
| Resize race | P3 stale paint | P2 for a hang; P1 for memory corruption, or if `EINTR` is taken as EOF and discards edits |
| `EPIPE`/`SIGPIPE` on stdout | P2 | P1 if edits are lost beyond what recovery restores |
| OSC 52 reports success it cannot know | P3 | P2 or P1 if a cut or other destructive step depends on it |
| OSC 52 reply accepted unsolicited | P2 | P1 if it can insert or run anything without user intent |

`SIGKILL` leaving the terminal raw is not a finding, because no process can handle it.

Opening an untrusted file is normal editor use, so output injection starts high. State in each such finding which sequences actually survive the sanitiser.

### Failure modes

- Every theoretical race becomes P1. Require a concrete trigger and effect.
- Unproven findings inflate counts. Keep them in the appendix.
- Severity changes between runs. Include the table above in the skill, with one example per level.

### Prototype model

Ask in order: Can it lose data or cross a trust boundary? Can it make the session unusable? Otherwise P3.

## 4. Boundaries

### Recommendation: core versus TTY

| Case | Treatment |
|---|---|
| Reproducer needs a TTY entry point, or the fix belongs in TTY code | TTY finding |
| TTY code breaks a documented core contract | TTY finding |
| Reproducer calls only the core API and core breaks its contract | One-line **referral**, no priority, no further investigation |
| Contract is undocumented | Referral marked "contract gap"; rate the TTY effect only if traced |
| POSIX file already covered by the macOS audit | Audit only the `br4` call sites |

A TTY problem whose tempting fix would put platform code in core remains a TTY finding.

### Recommendation: child processes

The boundary is the **process contract**.

- **In scope:** arguments, environment, inherited descriptors, payload framing, waiting, cancellation, exit status, cleanup and terminal handover.
- **In scope in full:** any `br4` code that runs as root. Review this first, and treat everything it receives as untrusted.
- **Out of scope:** the internals of `sudo`, CUPS and clipboard tools. Record each assumption about their behaviour.
- **PDF:** generation in shared core is a referral; handing the bytes to `lp` or a file from `br4` is in scope.

### Failure modes

- The audit follows a call into core and grows into a core audit. Stop at the signature and documented contract.
- A shared helper falls between audits. List excluded shared files in the ledger and name the audit that owns each. If none does, report a coverage gap.
- A child is assumed well behaved. Trace missing executable, early exit, partial output and never exiting.

### Prototype model

"Fix in TTY files means finding; otherwise referral." Handle shared helpers by hand at first.

## 5. Skill outline and acceptance test

```text
0. Record commit, platforms and toolchain. Modify nothing in the tree.
1. Build the file ledger from CMake targets.
2. Map entry/exit paths, descriptors, children and terminal writes.
3. Run passes: I10, I8, I1, I6, I5, I3/I4, I2, I7, I9.
4. Run the residual pass.
5. Try to disprove each candidate (guard elsewhere? path reachable?).
6. Write docs/notes report and memo-log entry.

Finding: ID, priority, evidence, invariant, platform, trigger,
         trace (file:line), effect, reproducer, suggested direction.
Report:  findings, needs-live-check, suspected, referrals,
         coverage ledger.
```

Before adopting it, run it on the **commit audited in 2025-11**, without showing it that report.

- **Recall:** how many of the 1 P1 and 14 P2 does it find? Check each miss for a missing invariant.
- **Precision:** how many new findings survive review? The old list is not ground truth.
- **Repeatability:** do two fresh runs agree on all P1s and most P2s? Set the threshold before running.
- **Shape comparison:** run a layer-shaped version with the same time budget. This answers question 1 with your own data.

If I had to build the smallest useful version first, it would be I1, I6, I8 and I10, the file ledger and the evidence labels.
