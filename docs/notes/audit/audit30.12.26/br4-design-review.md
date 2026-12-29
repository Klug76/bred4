# br4: four design decisions from the blind audit

This is a design opinion based on your description. I have not seen the code.

## Verdicts

| # | Topic | Recommendation |
|---|---|---|
| 1 | Paste expiry | Quarantine. A timer may change the UI, never how bytes are interpreted. |
| 2 | Cut publication | Do not gate Cut on a helper. Keep it undoable and report exactly where the text went. |
| 3 | Executable binding | **The self-hash proposal does not protect you.** Verify who can modify the path before calling sudo. |
| 4 | Save metadata | Replace atomically only if the temp file verifiably matches. Otherwise refuse. |

Suggested order of work: 3, 4, 1, 2.

---

## 1. Unterminated bracketed paste

### Recommendation

Use three decoder states: `NORMAL`, `PASTE` and `PASTE_STALLED`.

- After 2 s idle, `PASTE` becomes `PASTE_STALLED`. Bytes are still literal text.
- The end marker returns either paste state to `NORMAL`.
- The end-marker matcher, partial UTF-8 sequence and CR/LF state survive the stall. A marker split across the gap must still match.
- The status line says something like `Paste incomplete: input is being inserted as text. Pause, then press Esc alone to end.`
- The whole paste is one undo step.

You need a way out if the marker is really lost. In `PASTE_STALLED` only, accept an isolated Esc: at least 1 s of silence, a read containing only Esc (in whatever encoding your keyboard mode uses), then 500 ms of silence. No in-band gesture is completely unambiguous, but stalled paste data is very unlikely to look like this.

### The trade-off

| Error | Cost |
|---|---|
| Stay in paste mode after the marker is lost | Keys appear as text. Visible, bounded and undoable. |
| Resume commands while the paste is only delayed | Pasted control bytes can save, cut or quit. Possibly irreversible. |

A stall longer than 2 s on SSH or a mobile link is also far more plausible than a lost marker. I would not accept the current behavior as a documented risk.

### Failure modes that remain

- After a user aborts, late paste bytes are processed as keys. If a stray end marker then arrives, warn that this happened.
- A paste that itself contains the end marker ends early. A timeout policy does not fix that.
- A split end marker could in theory deliver a lone Esc that satisfies the gesture.
- An endless paste can exhaust memory. At a size cap, keep consuming the input, then roll back the whole paste and say so. Never keep a silently truncated one.
- `SIGHUP` and `SIGTERM` must still work while stalled and must preserve the buffer if br4 has a recovery mechanism.

### Tests

With the injected clock, split a paste at every byte offset and insert a 3 s gap. Assert that no command event is emitted before the end marker. Test the Esc gesture both ways, including Esc arriving in the same chunk as other bytes.

---

## 2. Cut and clipboard publication

### Recommendation

Do not require exit status 0 before deleting. It is not the verification it looks like.

- A helper can succeed against the wrong clipboard. Under SSH, `pbcopy` writes the remote Mac's pasteboard, and `xclip` writes to whatever `DISPLAY` points at.
- `xclip` and `xsel` success does not guarantee the content stays available.
- Cut is already recoverable: the text is in the internal clipboard and the undo history.

Make that internal store the contract, and make the publication result explicit:

| Result | Status message |
|---|---|
| Internal only, known failure | `Cut. System clipboard failed; text is in br4 only.` |
| OSC 52 written | `Cut. Sent to terminal (unconfirmed).` |
| Helper exit 0 | `Cut. Accepted by xclip.` (add "on remote host" under SSH) |
| tmux buffer loaded | `Cut. Stored in tmux buffer.` |

Inside tmux, try `tmux load-buffer -w -` (`-w` needs tmux 3.2 or later). Exit 0 is evidence that the text now lives outside br4, in the tmux server. It does not prove the outer terminal clipboard received it. This also matters because tmux's default `set-clipboard external` ignores OSC 52 from applications ([tmux wiki](https://github.com/tmux/tmux/wiki/Clipboard)).

### Failure modes

- The internal clipboard is overwritten by a later Cut or Copy, leaving the first text only in undo.
- The user saves and quits after publication failed. Consider a quit confirmation when the latest cut is a **known** failure. Do not prompt for merely unconfirmed OSC 52, or OSC 52 users will learn to dismiss it.
- A terminal rejects or caps a large OSC 52 sequence. Set a size limit and report "too large". Never send a truncated payload.
- A helper hangs. Run it with a deadline, handle `SIGPIPE`, and do not wait for EOF on pipes that a background clipboard process may inherit.

### Simpler model

Cut and Copy always succeed internally. Publication is a separate, best-effort step with an honest status. A strict "Cut needs a confirmed external store" option is possible, but I would not add it to a first version.

### Tests

Inject a fake publisher that returns each outcome, including timeout. Assert the buffer, internal clipboard, undo and status.

---

## 3. Elevated-save executable binding

### The problem with the proposal

If an attacker replaces the executable, **sudo runs the attacker's program as root**. That program has no reason to hash itself, check the digest or follow your protocol. A check performed by the file being verified cannot establish its trust.

A digest or build ID in the handshake is still useful for detecting an accidental upgrade mismatch. It is not a security control.

### Recommendation

Decide before invoking sudo, in the unprivileged parent:

1. Resolve the executable to a canonical path. Reject failures and a ` (deleted)` result.
2. `lstat` the file and every ancestor directory. Require a regular executable file, real directories, owner uid 0 and no group or other write permission.
3. Reject ACLs that grant write access. On macOS they are invisible in the mode bits and need an explicit ACL query.
4. Execute a fixed `/usr/bin/sudo`, with `--` and that exact canonical path.
5. If any check fails, refuse elevation and explain why.

If only root can change every component, a non-root attacker cannot swap the file between check and exec.

Also check two related things:

- `/proc/self/exe` does not exist on macOS. Use `_NSGetExecutablePath` plus `realpath` there, and check what the current build really does.
- The binary must not have an RPATH or RUNPATH into a writable directory. sudo's environment cleaning does not remove paths embedded in the binary.

### Consequences

Builds in a home directory or build tree will be refused, as will installs under a user-owned Homebrew prefix. That is intentional.

This mainly defends against other accounts and groups with write access. An attacker already running as your user has other ways to abuse your sudo session or capture your password.

### Alternatives

| Option | View |
|---|---|
| fd-based execution | Awkward through sudo, which closes extra descriptors by default. Keeping them needs sudoers permission. |
| `sudo /proc/<parent>/exe` | Linux only, affects path-based sudoers rules, and has a PID-reuse risk if the parent dies at the password prompt. |
| Small root-owned helper at a compile-time path | Best long-term design. Much less code runs as root. |
| No built-in elevation; document `sudoedit` with `SUDO_EDITOR` set to br4 | Simplest choice for a prototype. Test that br4's save behavior round-trips. |

### Tests

Make the trust decision a pure function over injected path metadata. Cover user ownership, a writable ancestor, a write ACL, a deleted executable and a failed stat.

---

## 4. Atomic-save metadata

### The constraint that decides it

An unprivileged process cannot give its new temp file to another user. So for a file you do not own, atomic replacement **always changes the owner**. "Best-effort" means silently transferring ownership, and the previous owner may lose access they had through the owner bits.

### Recommendation

1. Create the temp file and apply group, owner, mode, ACLs and xattrs, in that order.
2. Read the temp file's metadata back and compare it with the original.
3. On any relevant mismatch, delete the temp file and refuse. The original stays untouched and the buffer stays dirty.
4. Re-check the original just before rename to catch concurrent changes.

Do not keep best-effort handling for security labels, since a different label can change who may access the file. Compare the **end state**, not the result of each set call: a new file may already have the correct SELinux label through inheritance even if setting it is denied.

Cases that need their own rule:

| Case | Rule |
|---|---|
| setuid, setgid or `security.capability` | Refuse. Do not reapply privilege to new content. |
| `security.ima`, `security.evm` | Do not copy. They are bound to the old file. Refuse in a first version. |
| macOS ACLs | Handle through the ACL or `copyfile` APIs; copying xattrs misses them. |
| Extra inherited ACL entries on the temp file | Mismatch. They may grant more access. |
| System-managed attributes that cannot be reproduced | Short, explicit, tested ignore list. |
| Hard links (`st_nlink > 1`) | Do not replace atomically. |

### For files you do not own

Offer elevated save, where root can preserve ownership and the same comparison still applies. Alternatively, offer an explicit in-place write that says it is **not atomic**. It needs a durable backup first: write and `fsync` the backup and its directory, overwrite, truncate, `fsync`, and keep the backup if anything fails. Check mode bits afterwards, because writing can clear setuid and setgid.

### Simpler policy for a first prototype

Unprivileged save replaces a file only if you own it, it has one link, it has no special privilege bits and its metadata can be reproduced exactly. Otherwise refuse and offer Save As or elevation. Skip the unprivileged in-place path.

### Failure modes

- Legitimate saves in shared group directories are refused. This is the main usability cost.
- Some filesystems add or reject attributes and will cause false refusals.
- An unprivileged process cannot see `trusted.*` xattrs, so it cannot promise to preserve them.
- A change can still race between the final check and `rename`.
- If the directory `fsync` fails after `rename`, report "replaced, durability unknown", not "save failed, file unchanged".

### Tests

Return a plain metadata snapshot through injected I/O. Keep the comparison in a pure function that returns "OK" or a specific refusal reason. Assert that every refusal happens before `rename`. This also keeps POSIX types out of the portable core.
