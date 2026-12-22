# br4 elevated save: second opinion

## Verdict

The design is workable, but I would change these before building it:

1. **Do not give sudo its own process group.** Run it in br4’s foreground group.
2. **Compare against the file identity captured when the buffer was loaded**, not a stat taken just before sudo. A fresh stat silently accepts every external change made since load.
3. **The parent cannot inspect a root child’s `/proc/<pid>/exe`.** That needs ptrace read access. If the parent is meant to do the check, it will fail with `EACCES`. Check `SO_PEERCRED` uid 0 plus the nonce instead.
4. **Preserve or reject mode bits `07000`.** Copying only `0777` silently drops setuid, setgid and sticky.
5. **Refuse untrusted directories in the prototype.** This matters more than narrowing the final rename race.

## 1. Terminal and job control

### Recommended model

1. Check that there is a controlling tty and that `tcgetpgrp()` equals `getpgrp()`.
2. Leave the alternate screen, restore cooked termios, and flush output.
3. Ignore `SIGINT` and `SIGQUIT` in the parent. Reset them in the child before `exec`.
4. Temporarily replace br4’s own `SIGTSTP`/`SIGCONT` handlers with the defaults, so resume does not re-enter raw mode while sudo is prompting.
5. Fork and exec sudo **without** `setpgid` or `tcsetpgrp`.
6. Poll the IPC descriptors and a `pidfd` (or `signalfd` for `SIGCHLD`).
7. Restore handlers and termios, re-read the window size, and redraw fully. If br4 was suspended meanwhile, restore only once it is in the foreground.

This is what `system()`-style shell-outs do. The terminal delivers Ctrl-C and Ctrl-Z to the whole job, and the shell handles suspend and resume.

### If you keep a separate process group

- Call `setpgid` in both parent and child, and hold the child on a sync pipe until `tcsetpgrp` is done.
- Block `SIGTTOU` around `tcsetpgrp`, especially when taking the terminal back.
- Use `waitpid(WNOHANG | WUNTRACED)`. Otherwise Ctrl-Z stops sudo while br4 keeps polling and the user sees a hung terminal.
- On a stopped child: reclaim the terminal, stop br4, and after `SIGCONT` hand the terminal back and `killpg(SIGCONT)`.

### `use_pty` changes what the child sees

sudo 1.9.14 and later [enables `use_pty` by default](https://github.com/sudo-project/sudo/releases), and [sudo-rs does too](https://crates.io/crates/sudo-rs). sudo-rs is the default on Ubuntu 26.04. The child’s `/dev/tty` is then a pseudo-terminal relayed by sudo, not br4’s terminal. So:

- Do not assume the child shares br4’s session, process group or tty device.
- Never carry protocol data or results over the tty.
- Test sudo.ws and sudo-rs, each with `use_pty` on and off, including Ctrl-Z, resize and piped stdin.

### Failure cases to handle

| Case | Handling |
| --- | --- |
| Auth fails or is cancelled before connect | Poll the listener and child exit together. Never block in `accept()`. |
| Child connects, then dies | EOF without a final record is “outcome unknown” once commit may have started. |
| No controlling tty, or br4 is in the background | Refuse elevation before forking. |
| Terminal closes (`SIGHUP`) | Child aborts if not yet committing; otherwise it finishes. |
| Peer disappears during a write | Use `MSG_NOSIGNAL` or ignore `SIGPIPE`. |
| Signals during commit | Child blocks `INT`, `QUIT`, `TERM`, `HUP`, `TSTP`. `SIGKILL` and power loss remain. |
| Resize while sudo runs | Do not rely on having received `SIGWINCH`; query `TIOCGWINSZ` afterwards. |

In the child, receive the **whole payload and verify its length and hash before prompting or touching the target**. Call `tcflush(TCIFLUSH)` before `Continue? [y/N]` so typed-ahead input cannot answer it. Show the resolved path and byte count, with control characters escaped.

The child prompt guards against accidents. It is not a security boundary against malware running as the same user, which can invoke sudo itself or tamper with the terminal session.

## 2. TOCTOU

### What matters

Only someone who can modify the file, or rename entries in its path, can race you. Root can always do so. For a prototype, require every directory from `/` to the parent to be root-owned and not group- or world-writable. Then the remaining race is with other privileged processes, and documenting it is reasonable.

Do this by walking with `openat(O_DIRECTORY | O_NOFOLLOW)` (or `openat2` with `RESOLVE_NO_SYMLINKS`) and keeping the parent `dirfd`. Use it for every later `openat`, `fstatat` and `renameat`. Resolve symlinks before the prompt and show the real path, or reject them.

Open the target with `O_NOFOLLOW | O_NONBLOCK`, never `O_CREAT`, then require `S_ISREG`.

### Baseline

Capture at load, and refresh after each successful save: `dev`, `ino`, size, `mtime` and `ctime` with nanoseconds, mode, uid, gid, `nlink`, and a content hash. The hash catches changes that timestamps miss. On mismatch, abort and report a conflict.

### `renameat2(RENAME_EXCHANGE)`

It is better at **not losing** a competing version, but it is not compare-and-swap:

1. Exchange the temp file with the target.
2. Check that the file now under the temp name is the baseline inode with the same size, `mtime` and content. Ignore `ctime`, which the exchange itself may change.
3. On mismatch, **keep the displaced file** and report it. An automatic swap back can race again.

It does not catch a process that already holds the old file open and writes later, and some filesystems do not support it. I would ship plain `renameat` first.

`flock` only stops cooperating programs. Files such as `/etc/passwd` and sudoers have their own locking and validation protocols, so I would refuse them and point to `vipw` or `visudo`.

### In-place writes (`st_nlink > 1`)

This path cannot be atomic. Readers can see mixed content, and a crash can leave a damaged file.

1. Create and `fsync` a backup in a protected location, with access no broader than the original, and `fsync` its directory.
2. Open without `O_TRUNC` and recheck the baseline on the fd.
3. If the file grows, `fallocate` the new size first. This reduces `ENOSPC` risk but does not remove it, notably on copy-on-write filesystems.
4. `pwrite` everything, handling short writes, then `ftruncate` and `fsync`.
5. Restore any metadata the write cleared. Writing removes file capabilities even when root does it.
6. On failure, keep the backup and tell the user its path.

For a prototype, **refusing multiply-linked files** is much simpler. That changes your constraint, but it removes the most dangerous path.

## 3. Metadata and verification

### Metadata

Fail-closed is the right policy. I would refine it:

- **Order:** write data, `fchown`, `fchmod`, set xattrs, verify them, `fsync`, rename, `fsync` the directory. `fchown` can clear special bits and capabilities.
- **Make the xattr set match.** A default ACL on the directory can give the temp file an ACL the original never had. Remove extras.
- **Narrow the skip rule.** Skip only when the filesystem does not support *listing* xattrs. If an attribute exists on the source and setting it returns `ENOTSUP`, that is real metadata loss: fail.
- **Do not copy `security.ima` or `security.evm` blindly.** They can be invalid for new content. In the prototype, reject files that have them.
- **Reject setuid, setgid and capability-bearing files.** Transferring privilege to edited content deserves more than a generic save prompt.
- **Expect other inode-level differences:** `chattr` flags and birth time are not carried over.
- **Bind-mounted files** (common for `/etc/resolv.conf` in containers) can fail rename with `EBUSY`. Do not silently fall back to in-place.

Create the temp file with `O_EXCL` and mode `0600`. Remove it on ordinary failures.

### Verification

The child should return a structured outcome:

| Outcome | Meaning | Buffer |
| --- | --- | --- |
| `NOT_WRITTEN` | Target untouched | Stays dirty |
| `COMMITTED` | Written and synced; parent hash matches | Clean |
| `COMMITTED_UNVERIFIED` | Child succeeded; parent cannot read back | Clean only with a visible warning |
| `COMMITTED_NOT_DURABLE` | Rename succeeded, directory `fsync` failed | Stays dirty, explain |
| `UNKNOWN` | Child lost mid-commit, partial in-place write, or records disagree | Stays dirty, no automatic retry |

On the `EACCES` policy: matching stat data says nothing independent about content. Accepting it contradicts “read-back is mandatory”. Either define the rule as “read-back is mandatory **when permitted**” and label the result unverified, or keep the buffer dirty. I would do the former, and have the child hash the final file through an fd and report that hash.

Also:

- If stat returns `EACCES` too, there is no parent-side check at all. Say so in the warning.
- A read-back mismatch may be a later legitimate write. Report a conflict and do not overwrite.
- Use distinct child exit codes and avoid `1`, which sudo uses for its own failures. An exit status without a final record proves little.
- Send the nonce over IPC, not in `argv`. It correlates messages but does not authenticate a same-user attacker.
- `fsync` errors are not safely fixed by calling `fsync` again.

## A simpler prototype

This revisits your settled socket choice, but I would consider it:

- **stdin pipe:** length, hash, path, baseline and payload.
- **stdout pipe:** one final result record.
- **`/dev/tty`:** password and confirmation only.

That removes the socket directory, peer credential checks and nonce. sudo normally closes descriptors above 2, so use the standard streams. Drain stdout while waiting, handle `EPIPE`, and test this with both sudo implementations.

Scope version 1 to: a root-only-writable directory chain, a regular file with one link, no special bits or capabilities, temp plus `renameat`, and an abort on any metadata or baseline mismatch.

## Tests worth writing first

- Wrong password, Ctrl-C at the password and at the confirmation, Ctrl-Z at both.
- External edit after load, during the password prompt, and during confirmation.
- Kill the child at each commit step.
- Full filesystem, injected `fsync` failure, unsupported xattr.
- Default ACL on the directory, SELinux enforcing, hard link, symlink swap, FIFO.