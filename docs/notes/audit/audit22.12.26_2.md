Verdict: the root-cause analysis is right (a disabled window can't be activated, so Windows hands foreground to the next window in Z-order). But the fix repairs the damage after the fact and has weak spots on the cancel and timeout paths. I'd change the approach rather than harden it.

Q4 (avoid the activation loss) and Q3 (ownership), the core issue

Yes, you can avoid it. The problem is EnableWindow(owner, FALSE) on the foreground window. Once the UAC secure desktop and the child dialog are gone, Windows wants to reactivate Bred4, can't, and picks ZCode. The same thing happens on UAC cancel, where no child ever runs.

Don't disable the main window. Keep it enabled and block input yourself while g_dlg_depth > 0: swallow keyboard and mouse input, block WM_CLOSE/SC_CLOSE, and show the wait cursor. Activation then returns to Bred4 naturally on every path (Continue, Cancel, X/Esc, UAC cancel, timeout), and the explicit restore becomes a safety net instead of the mechanism.
The catch: an enabled Bred4 can be clicked above the unowned elevated dialog, which hides it. Either make the dialog HWND_TOPMOST in TDN_CREATED (short-lived, so acceptable), or show a small parent-owned modal "Waiting for administrator confirmation…" dialog with a Cancel button. Destroying an owned active window reactivates its owner, which is the standard, supported behavior, and it gives you a place to kill the child.
Cross-process ownership (hwndParent = parent_hwnd) is technically possible from high to low integrity, but it is undocumented territory. It also means taking an HWND from a medium-IL process over a pipe into an elevated one. I'd skip it.
LockSetForegroundWindow would block the child's own SetForegroundWindow, so it's the wrong tool.

Q1 (is the AllowSetForegroundWindow + SetForegroundWindow pair sound?)

It works on the happy path, but each case differs:

Same-user consent, Continue: fine, since the child is foreground at the click.
X/Esc: TaskDialog reports these as TDN_BUTTON_CLICKED with IDCANCEL, so you're covered.
UAC cancel/deny: the child never runs, so there's no grant. The parent relies on its own rights, and that's the weakest cell in your matrix. The AttachThreadInput fallback is probably what rescues it today. Test this one explicitly.
Timeout/auto-cancel: the dialog usually isn't foreground, so the child's grant call fails harmlessly. But then the parent's restore (including the attach hack) steals focus from whatever app the user moved to during the 10 minutes.
Over-the-shoulder (different admin user): PIDs aren't user-scoped, so the grant should work, but I can't confirm it from documentation. Verify on a VM, along with OpenProcess on the parent for the liveness check.
Parent killed: the grant fails harmlessly, but PID reuse is possible. Open a process handle to the parent at child startup. That pins the PID and replaces the creation-time comparison, and you can also wait on it.

Q5 (revocation race)

Yes. Foreground grants are short-lived and any user input clears them, though this is thinly documented, so treat it as observed behavior. Right now the parent restores only after the child has finished the write and replied over the pipe, which widens the window. Better ordering:

The child sends a "confirmed/dismissed" pipe message immediately after the dialog closes, before the write.
The parent restores foreground on that message, then waits for the write result.

If the user pressed a key in the gap, they've chosen another window, so losing the race is the correct outcome. Even better, if the main window isn't disabled, the child can call SetForegroundWindow(parent_hwnd) itself in TDN_BUTTON_CLICKED. It holds foreground rights at that moment, so no grant is needed. With the owner disabled that call would fail, which is another reason to drop the disable.

Q2 (AttachThreadInput fallback)

It's an unsupported hack, and I'd demote it. Attached threads share input state, so a hung foreground thread can stall your input for the duration. It fails with access denied against a higher-IL thread (your code checks the return, so it no-ops safely), and it's less dependable on current Windows. SwitchToThisWindow is undocumented and deprecated. The supported fallback is FlashWindowEx(FLASHW_TRAY | FLASHW_TIMERNOFG) and letting the user click.

Gate any forced restore: only do it if the current foreground is NULL, belongs to the child PID, or is where Bred4 was when the modal started. Otherwise flash. This also applies to the SW_RESTORE on iconic, which currently un-minimizes a window the user may have minimized on purpose. Also, in TDN_CREATED, check that GetForegroundWindow() == hwnd afterwards and flash the dialog if not.

Q6 (focus on all outcomes)

Yes, restore it explicitly. EnableWindow(FALSE) on a window containing the focus clears the focus (focus becomes NULL), so the remembered child isn't reliably restored on reactivation. Capture GetFocus() before the modal (not just g_active_pane, since the user may be in a find bar) and restore that on every outcome.

I can't see your disk-change check, so this is an assumption: if it hangs off WM_SETFOCUS/WM_ACTIVATEAPP, keep g_dlg_depth raised until after win_session_save_committed(). Then restore focus, then win_modal_leave(), then run one explicit check on the non-success paths. With input-gating instead of EnableWindow, you also get fewer spurious activation events.

Q7 (compatibility and edge cases)

Windows 7: the APIs all exist and the rules are the same. The foreground lock timeout can be changed by users or tools via SPI_SETFOREGROUNDLOCKTIMEOUT, so never assume SetForegroundWindow succeeds.
DPI/multi-monitor: the elevated child needs the same DPI awareness (per-monitor v2 manifest), or the dialog is blurry and mispositioned. With hwndParent = NULL it won't center on Bred4's monitor. Pass Bred4's window rect or monitor through the pipe and SetWindowPos in TDN_CREATED.
Alt-Tab/taskbar: the unowned dialog gets its own taskbar button and Alt-Tab entry, which is good for discoverability. When foreground is denied, the flashing button is the user's only cue, which is another argument for the parent-side wait dialog.
ShellExecuteExW on a worker thread: make sure that thread has called CoInitializeEx, and consider SEE_MASK_NOASYNC.

Suggested test matrix additions: UAC cancel, UAC deny, timeout with the user in another app, minimize during the wait, and OTS credentials. All of these hit the paths where the grant is absent or the forced restore is rude.