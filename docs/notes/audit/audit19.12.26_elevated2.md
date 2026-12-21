The architecture is sound. The main change I'd make is to treat the observed disk state as the commit criterion, and to put the trust in the child's exit code rather than in result.txt. Details follow.

Red flags
The elevated binary is the real attack surface. If bred4.exe sits in a user-writable directory (portable build, %LOCALAPPDATA%), a same-user process can replace it and then wait for the user's legitimate UAC click. Launch with lpFile set to the absolute GetModuleFileNameW path and lpDirectory set to the system directory. Ship signed in Program Files if you can. For portable builds, accept the risk and document it.
Your spec contradicts itself on authority. It says the exit code is authoritative, but it also fails the save if result.txt can't be created. A child that wrote the file, then failed to create result.txt, makes the parent report failure over a changed disk. Make result.txt best-effort diagnostics. Give each status its own exit code.
Clean-marking needs a revision counter. Snapshot the doc revision when you serialize. Mark clean only if the revision is unchanged on success. EnableWindow(FALSE) does not stop programmatic WM_COMMAND, WM_COPYDATA from a second instance, or recovery timers.
Q1, Q6: Verification when the parent can't read the target

Use the on-disk state as the commit criterion, not the child's claim. That also covers "child wrote it, parent died or result.txt failed". Run it as a tiered check:

Tier 1: the parent can read the file. Stream-compare against the in-memory buffer in 1 MB chunks, with no second 256 MB copy. This is better than size+hash because you already hold the bytes and the cost is I/O either way. It also catches payload.bin tampering or corruption in transit, which child-side checks can't.
Tier 2: the parent can't read the file.
The child fsyncs, reopens by a fresh handle, and returns size, SHA-256 and FILE_ID_INFO.
The parent compares the size and identity using a FILE_READ_ATTRIBUTES open, which works without read access. It also confirms the mtime changed from the baseline.
It compares the child's SHA-256 against the hash of its own buffer.
It marks clean, with a quiet status note such as "verified by elevated helper".
Tier 3: the child verification failed or is missing. Leave the doc dirty with "written, unverified".

"Written but dirty" is acceptable only as that tier 3 fallback. As the normal path it makes close and quit prompts lie in the other direction.

Preflight: GENERIC_READ on an existing target is exact, because ReplaceFileW preserves the ACL (as you observed). Don't compute effective rights by hand with AccessCheck. For directories, just try. Warn that a newly created file under an elevated admin is owned by Administrators, so reloading it later may fail for the user.

Switch CRC32 to SHA-256 (BCrypt). CRC32 only catches accidents, and you need the hash for tier 2 anyway.

Q2: Is authenticated IPC worth it?

No, not now. A same-user, same-integrity process is in your trust domain. It can already launch --elevated-save itself, edit the temp files, or read your process memory. The channels that actually resist a medium-integrity attacker are:

The exit code from the SEE_MASK_NOCLOSEPROCESS handle. A medium-integrity process can't forge it unless it is the elevated process, and then it's already admin.
The mandatory child confirmation.

So forging result.txt is mostly a data-integrity issue, not a privilege issue. The same goes for option B in Q1.

If you add a pipe later, its main value would be an elevated-peer check on the result channel. The server impersonates the client and checks the token for High integrity. Payload confidentiality and integrity against same-user processes remain unsolved either way.

A hash or first bytes in the child dialog adds almost nothing, because the user can't verify a hash and an attacker can choose benign-looking bytes. The path is what the user can actually judge.

Q3: Handle-based write
Your own open handle with FILE_SHARE_DELETE doesn't block ReplaceFileW. But ReplaceFileW re-resolves the path, so the handle gives you a pre-check, not a binding.
FileRenameInfoEx can be made directory-relative, but the new file's ACL comes from directory inheritance. You would have to copy the target's security descriptor yourself. Since ACL preservation is a feature here, I'd keep ReplaceFileW.
Elevation is needed precisely when the user can't modify the directory, so the TOCTOU window is mostly theoretical. Open the parent directory without FILE_SHARE_DELETE to pin the path prefix against renames. Then verify identity and call ReplaceFileW.
Test parity with your current non-elevated save for Zone.Identifier, EAs, EFS, compression and hardlink count. Don't assume what ReplaceFileW preserves. Reject or direct-write reparse points and nlink>1 to match existing behavior.
For the direct-write fallback: write at offset 0, then SetEndOfFile. Don't truncate first. After a crash you keep the old tail, not an empty file.
Q4, Q7: Waiting, timeouts and crash invariants

Don't put a timeout in the parent, but do put one in the child. The child's timeout is safe, because the parent is waiting on the process handle and never declares failure before the child has exited.

Child timeout: Use TDF_CALLBACK_TIMER, for example 10 minutes. Disable it once the user clicks Continue.
Parent-liveness watch: The request carries the parent PID and creation time. The child waits on that process and auto-cancels if the parent dies. Together these fix the 24 h cleanup race, because no child outlives 10 minutes.
Parent dies after the child writes: Before launching, journal {path, size, sha256} into recovery metadata. On startup, if the target matches, drop the recovery entry. Otherwise offer the recovery as usual.
ShellExecuteExW: Call it on a worker thread with its own CoInitializeEx. The UI thread then keeps its normal pump with no hand-rolled MsgWaitForMultipleObjectsEx reentrancy.
Shutdown: Handle WM_QUERYENDSESSION while busy by returning FALSE, and use ShutdownBlockReasonCreate.
Waiting UI: Add a small "Waiting for administrator confirmation" panel with no fake Cancel, plus a "Bring prompt to front" button. Enumerate windows by child PID and call SetForegroundWindow. UIPI shouldn't block that, but verify it. Don't offer "stop waiting": a later silent write would be invisible to the user.
Protocol hardening: Cap sizes and read request.bin once with a length check. Echo the protocol version and a nonce. Add the target's expected identity and expected_exists to the request.
Q5: UX and path display

Skipping the parent dialog on later saves is fine, since UAC and the child dialog are the real consent. Key the remembered permission on file identity (volume serial plus file index), not the path string. Reset it on Save As, on identity change, and on a failed elevated save. Always try the normal save first on each Ctrl+S, since permissions may have changed. Show an "Administrator save" indicator in the status bar so behavior is predictable.

For the child dialog:

Show the path from GetFinalPathNameByHandle on the verified handle, and the requested path too if they differ. This catches junction and symlink retargeting, which a purely lexical check doesn't.
Reject, or show escaped, control characters, U+202A–202E, U+2066–2069, U+200E/F, U+061C, zero-width characters and BOM. Also reject : after the drive, trailing dots or spaces, and device names.
Put the directory and file name on separate lines.
In TDN_CREATED, set HWND_TOPMOST and flash the taskbar entry. Keep Cancel as the default.
Consider a ~400 ms delay before enabling Continue, to guard against stray keystrokes.
Q8: Testing UAC

On a Hyper-V VM, use policy settings to make UAC deterministic:

ConsentPromptBehaviorAdmin=0: runas elevates silently, for the "allow" path.
ConsentPromptBehaviorUser=0: standard-user elevation is auto-denied, giving ERROR_CANCELLED from ShellExecuteExW.
PromptOnSecureDesktop=0: the prompt appears on the user desktop, so an elevated UIA driver can click it.

For CI, put the confirmation behind your PlatformServices vtable and inject an auto-confirm fake in test builds only. Run the --elevated-save child directly under an elevated shell for protocol, ACL and cleanup tests. A GitHub runner is already elevated, so the not_elevated path needs a filtered-token fixture.

Manual checklist:

Cancel at UAC.
Cancel in the child dialog.
Continue.
Typing into the editor while the prompt appears.
Over-the-shoulder with a different admin.
Kill the parent mid-wait.
Kill the child mid-dialog.
Logoff during the wait.
RDP and fast user switching.
150% DPI and high contrast.
Screen reader reading the full path.
Bidi file name fixtures.