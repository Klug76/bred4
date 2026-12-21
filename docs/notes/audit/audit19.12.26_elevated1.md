This is a exceptionally well-thought-out design. Your probe observations already caught the classic Windows pitfalls (cross-account %TEMP% profiles, OICI inheritance for over-the-shoulder UAC, \\?\ prefix parsing, and TOCTOU around handle identity).
The biggest architectural adjustment I recommend is replacing the %TEMP% file handoff with a dynamically named, ACL-protected Named Pipe (or ALPC/shared section) and keeping your fail-closed parent verification policy. Moving to an in-memory pipe eliminates disk-clutter cleanup races, removes sensitive unencrypted document payloads from %TEMP%, and allows you to enforce GetNamedPipeClientProcessId so only the exact hProcess spawned by ShellExecuteExW can read the payload or report status.
Below is a concrete review addressing your open questions and highlighting specific Win32 edge cases.

1. Same-User Trust Boundary & IPC (%TEMP% vs. Named Pipe)

Recommendation: Switch to a CSPRNG-named Pipe (\\.\pipe\bred4-elevate-<CSPRNG>).
While your mandatory child TaskDialog mitigates silent arbitrary file overwrites by a same-user malware process, leaving plaintext payloads in %TEMP% has two drawbacks:
• Data exposure & cleanup races: Even with a protected DACL, writing sensitive files (like hosts, configs, or scripts) to disk creates recoverable artifacts and requires your 24-hour garbage collector.
• Spoofing --elevated-save: Any same-user process can invoke your binary with --elevated-save.
How the Pipe pattern solves this cleanly:
1. Parent creates a single-instance duplex named pipe (PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE) with your exact D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;<userSid>) DACL.
2. Parent launches ShellExecuteExW with SEE_MASK_NOCLOSEPROCESS and passes --elevated-save <pipe-uuid>.
3. Child connects to the pipe. Crucial check: Parent calls GetNamedPipeClientProcessId and verifies it matches GetProcessId(sei.hProcess). (Note: In over-the-shoulder UAC, ShellExecuteExW still returns the handle to the elevated child process created by the AppInfo service, so the PID matches).
4. Parent streams the header + payload over the pipe; child displays the TaskDialog, writes the file, and sends the result struct back over the same pipe before closing.
5. Zero disk artifacts, zero 24-hour cleanup race conditions, and strict PID binding.
(If you stick with %TEMP% for simplicity, your current design is acceptable provided you keep the mandatory child TaskDialog, as that puts a human in the loop behind the UAC boundary. Do not rely on CRC32 for security—use SHA-256 if you want integrity verification, though against a same-user attacker with full read/write to %TEMP%, any hash in request.bin can be recomputed anyway.)

2. Parent Read-Back Failure (Q9 & Q14)

Recommendation: Keep the fail-closed model, pre-flight GENERIC_READ for existing files, and leave new unreadable files "unverified / dirty".
• Existing targets: Your pre-flight GENERIC_READ check is spot-on. If the standard user cannot read the file before saving, refuse elevation and offer Save As... instead.
• New targets in write-only/blind directories: If the child returns ok (and the exit code is 0), the write succeeded, so you should not show an error dialog—instead, update the UI status bar to "Saved (elevated), unverified (read access denied)" and keep the document marked dirty (or prompt on close).
• Why not trust child-returned hashes? If you use a PID-bound named pipe, trusting the child's returned SHA-256 + final WinFileIdentity is actually cryptographically sound because the child runs at High IL and its PID is verified. If you stay with %TEMP%, a same-user process could theoretically race the result.txt creation if the child crashed before creating it, so keeping parent byte-compare as the gold standard is wise. (For files > 64 MB, streaming SHA-256 comparison in 64 KB chunks is fast and avoids allocating a second 256 MB buffer in the parent).

3. Handle-Based Write & ReplaceFileW Traps (Q11)

Red Flag: Holding a target handle open during ReplaceFileW can fail or deadlock depending on sharing and oplocks.
Your plan to open the target handle first (CreateFileW with FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE), verify GetFileInformationByHandle against your baseline, and then call ReplaceFileW has subtle Win32 caveats:
• ReplaceFileW internals: ReplaceFileW opens the target internally with DELETE and WRITE_DAC / WRITE_OWNER (to copy ACLs and attributes). Because your open handle specifies FILE_SHARE_DELETE, ReplaceFileW can rename the original file out of the way while your handle remains open to the now-unlinked backup/original stream.
• Hardlinks & Reparse Points: ReplaceFileW breaks hardlinks (it unlinks the target name and renames the temp file into place, leaving other hardlink names pointing to the old data) and replaces reparse points rather than writing through them.
• Better Pattern for Hardlinks / Reparse Points / In-Place Writes:
	1. Check GetFileInformationByHandle (nNumberOfLinks > 1) and GetFileAttributesW (FILE_ATTRIBUTE_REPARSE_POINT) on your verified handle.
	2. If it is a hardlink or reparse point, do not use ReplaceFileW. Write directly to the already-open verified handle (SetFilePointerEx to 0 → WriteFile → SetEndOfFile → FlushFileBuffers). You already hold the exact verified handle, so there is zero TOCTOU.
	3. For standard single-link files, stage the sibling temp file in the target directory (inheriting the target directory's ACL), copy the explicit DACL/SACL from the verified handle if needed, close the verified handle immediately before ReplaceFileW, or use SetFileInformationByHandle with FileRenameInfo (FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS on Win10 1607+) for atomic replacement.

4. UI Pumping, Reentrancy & Modal Guard (Q12)

Red Flag: Pumping messages with a disabled parent window still allows timers, WM_COPYDATA, DDE, and re-entrant shell actions.
• Timers & Background Work: Disabling the main HWND (EnableWindow(hwnd, FALSE)) stops keyboard/mouse input, not WM_TIMER messages, file-watcher notifications (e.g., your editor noticing the file changed on disk while the elevated child is writing it!), or COM/RPC callbacks.
	• Action: Set an explicit m_isModalElevatedSaveInProgress = true flag on the window state. Suppress your file-change watcher while this flag is true so the editor doesn't pop up a "File modified externally, reload?" prompt mid-save.
• WM_CLOSE Handling: On WM_CLOSE while waiting, do not destroy the window. Either flash/beep (MessageBeep(MB_OK)) or bring the elevated child window to the foreground if you have its HWND (note: UIPI prevents SetForegroundWindow from non-elevated to elevated unless the child calls AllowSetForegroundWindow or takes focus itself).
• ShellExecuteExW blocking: ShellExecuteExW with "runas" blocks the calling thread until the user dismisses the UAC consent prompt (or it times out). Calling it on the UI thread is standard and fine since the UI is intentionally blocked during a synchronous save, just ensure the window is disabled before calling ShellExecuteExW so the user cannot click "Save" twice before UAC appears.

5. Confirmation UX & Path Spoofing Hardening (Q13)

• Skip parent dialog after first success, always show child TaskDialog: This is the exact right balance. The parent remembers intent for the session ((docId, canonicalPath)), avoiding double-prompt fatigue on Ctrl+S, while the child TaskDialog guarantees the elevated boundary can never be silently crossed.
• Hardening the TaskDialog against UI/Path spoofing:
	• Control & Bidi characters: Strip or escape Unicode bidirectional override characters (U+202A–U+202E, U+2066–U+2069) and ASCII control characters (0x00–0x1F) from the displayed path so a malicious filename like notes[RLO]txt.exe cannot visually masquerade as a .txt file.
	• Long paths: Strip the \\?\ prefix for display, or wrap the path cleanly using TDF_ENABLE_HYPERLINKS / MainInstruction + Content so Windows doesn't truncate the middle of a deep path with ... and hide the actual filename.
	• Focus after UAC: When the secure desktop closes, Windows sometimes leaves the newly spawned elevated TaskDialog unfocused behind other windows. Explicitly call SetForegroundWindow and BringWindowToTop in the TDN_CREATED callback of TaskDialogIndirect.

6. Automated Testing in CI (Q16)

Because consent.exe runs on the Winlogon secure desktop, UI automation (SendInput) cannot interact with it unless UAC secure desktop is disabled.
• CI Strategy (GitHub Actions / Azure Pipelines / Hyper-V):
	1. Split your test matrix: Run 95% of your tests (protocol validation, CRC/SHA checks, DACL enforcement, GetFileInformationByHandle identity mismatch detection, symlink/junction skipping, cross-user ACL behavior) by invoking --elevated-save directly from an already-elevated CI runner (most CI agents run as Administrator or SYSTEM with full token privileges) and testing the TokenElevation == 0 rejection from a restricted/standard token created via CreateRestrictedToken or runas /trustlevel:0x20000.
	2. End-to-End UAC Test (Hyper-V / VM): In a dedicated test VM, set the registry key PromptOnSecureDesktop = 0 (HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System). This renders the UAC prompt on the standard user desktop where Windows UI Automation (IUIAutomation) can inspect the dialog text and click "Yes" / "No" to validate the full ShellExecuteExW("runas") → TaskDialog → parent verification flow end-to-end.

Summary Checklist of Immediate Action Items

1. Replace %TEMP% files with a CSPRNG Named Pipe + GetNamedPipeClientProcessId verification to eliminate disk artifacts and 24-hour cleanup races.
2. Suppress your editor's external file-change watcher during the modal wait loop so the parent doesn't react to its own elevated write.
3. Branch on nNumberOfLinks > 1 or FILE_ATTRIBUTE_REPARSE_POINT before calling ReplaceFileW; use direct handle writes (SetEndOfFile) for hardlinks/reparse targets so links aren't broken.
4. Sanitize Bidi/control characters in the TaskDialog path string and force foreground focus in TDN_CREATED.
For more details on these Win32 APIs, refer to the Microsoft ReplaceFileW documentation and TaskDialogIndirect documentation.