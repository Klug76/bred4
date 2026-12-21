Independent audit of the elevated-save foreground/focus handoff
The mechanism is a classic cross-process, cross-integrity UAC elevation flow: limited parent disables itself, launches an elevated child that shows an unowned TaskDialog, grants the parent AllowSetForegroundWindow on button click, then the parent re-enables and forces foreground + focus. The observed failure mode (caret appears in Bred4 but keystrokes go to the window that became active when the owner was disabled) is correctly diagnosed.
1. Soundness of AllowSetForegroundWindow(parent_pid) + later SetForegroundWindow(owner)
Mostly sound for the common cases, with a few caveats:

Same-user UAC consent / Continue path: works. The child is still alive when it calls AllowSetForegroundWindow, so the permission is granted to the parent PID.
Cancel / Esc / X / timeout / parent death: the callback still fires TDN_BUTTON_CLICKED (or the timer forces a click), so the grant still occurs if the parent is alive. Good.
Over-the-shoulder elevation (different admin credentials): the elevated process runs under a different user token. AllowSetForegroundWindow is still permitted from the elevated process to the original limited process in the same session, but the permission is short-lived and the subsequent SetForegroundWindow can be more easily refused by the system if the user has interacted with another window in the meantime. In practice it usually still works, but it is the weakest case.
Parent already dead when the dialog closes: the grant is a no-op; the parent never gets to restore anything. Acceptable.

Overall the pair is the standard, supported pattern for this exact scenario.
2. Safety of the AttachThreadInput fallback
It is the classic (and still recommended) fallback when SetForegroundWindow is refused. Risks:

Attaching to a hung foreground thread can hang the caller until the other thread pumps messages. In practice this is rare for interactive desktop windows.
Cross-integrity attachment is allowed when the elevated process previously granted the limited process foreground rights, but it is not free of edge cases.
Prefer keeping the fallback, but consider a short timeout or a second attempt after a brief Sleep(0) / SwitchToThisWindow (undocumented but widely used) if the first SetForegroundWindow fails.

A pure SwitchToThisWindow(owner, TRUE) after re-enable is sometimes more reliable than the attach dance on modern Windows; worth testing as a primary or secondary path.
3. Owning the TaskDialog with the main HWND vs. current design
Cross-process / cross-integrity hwndParent is not viable for a TaskDialog shown from an elevated process. Windows will either ignore the parent or refuse to create the dialog cleanly because the parent is lower integrity. Even if it worked, modality semantics across integrity levels are poorly defined.
Alternatives that are cleaner than the current “disable main window + later restore”:

Keep the dialog unowned (current) but do not call EnableWindow(owner, FALSE). Instead use a modal message loop that only processes messages for the owner (or use EnableWindow only on non-client areas / a transparent overlay). Disabling is the root cause of the Z-order activation of the background window.
A hidden intermediate window owned by the limited process that the elevated dialog is notionally related to is possible but adds complexity and still doesn’t solve integrity.
LockSetForegroundWindow(LSFW_LOCK) around the elevation is fragile and not recommended for this pattern.

Recommendation: keep the unowned TaskDialog, stop disabling the main window (or disable it only after the elevated dialog has taken foreground), and rely on the AllowSetForegroundWindow + restore path.
4. Avoiding EnableWindow(FALSE) activation of another app
Yes — this is the preferred direction. Disabling the owner is what forces Windows to activate the next Z-order window. Better patterns:

Leave the main window enabled but capture mouse/keyboard with a modal loop that discards input for the owner until the elevated operation finishes.
Or disable only after the elevated dialog has been shown and has taken foreground (so the activation change has already happened in the elevated process).
Or use a full-screen transparent layered window owned by the limited process that sits above everything else for the duration (heavy-handed but bulletproof).

Restoring foreground after the fact is a necessary safety net, but removing the root cause (the disable) is better.
5. Race on AllowSetForegroundWindow permission lifetime
Yes, there is a real race. The permission granted by AllowSetForegroundWindow is temporary and can be revoked by any subsequent user input or by the system’s foreground lock rules. If the user clicks elsewhere (or another app steals focus) between the elevated process’s TDN_BUTTON_CLICKED and the parent’s SetForegroundWindow, the call can fail.
Recommended ordering:

Elevated process calls AllowSetForegroundWindow(parent_pid).
Elevated process closes the dialog and exits as quickly as possible.
Parent immediately re-enables the window and calls SetForegroundWindow (the current code already does this right after EnableWindow(TRUE)).
Keep the AttachThreadInput fallback.

A small Sleep(10–50) is sometimes used in the wild but is not ideal; the tight sequence above is better.
6. Focus restoration on cancel / failure paths
Normal Windows activation after SetForegroundWindow usually restores keyboard focus to the previously focused control inside the window, but it is not 100 % reliable (especially after the window was disabled, or under multi-monitor / DPI / remote-desktop conditions). Explicitly calling SetFocus(g_active_pane) (or the last focused control) on every path, including cancel/failure, is safer and cheap.
To avoid triggering an unwanted disk-change check before metadata is committed:

Only call the focus restoration after the session state has been updated (or after you have decided that the document is still “dirty” / “changed”).
Or guard the disk-change detection so that it ignores the focus event that occurs immediately after an elevation attempt.

7. Windows 7 / DPI / multi-monitor / Alt-Tab / Taskbar edge cases

Windows 7: The same APIs exist and the pattern works, but foreground-stealing rules were slightly stricter in some builds. The AttachThreadInput fallback is more often needed on Win7.
DPI / multi-monitor: SetForegroundWindow + SetFocus are generally fine; the main risk is when the elevated dialog appears on a different monitor from the main window. BringWindowToTop in the elevated process helps.
Alt-Tab / Taskbar: After the restore, the main window should correctly appear in the Alt-Tab order. If the window was disabled for a long time, occasionally the taskbar button state needs a FlashWindow or a brief ShowWindow(SW_SHOW) to refresh.
Remote Desktop / Citrix / other session virtualization: these can make the AllowSetForegroundWindow grant less reliable; the attach fallback becomes more important.

Summary recommendation
The current design is functional and the post-fix tests confirm it, but the root cause (disabling the owner) is avoidable and is what made the original bug possible. Preferred evolution:

Stop calling EnableWindow(owner, FALSE) (or delay it until after the elevated dialog is visible).
Keep the AllowSetForegroundWindow grant + immediate SetForegroundWindow + AttachThreadInput fallback.
Explicitly SetFocus the edit pane on all exit paths.
Consider SwitchToThisWindow as an additional or primary restore method.

The existing code is already close to best practice for a cross-integrity elevation dialog; the remaining improvements are mostly about removing the disable and hardening the restore path.