Recommendation confirmed: Option B (standard modal parent-owned wait dialog).Your analysis is solid. After the EnableWindow(main, FALSE) focus/foreground fix, the core problem is keeping a same-process active anchor so the shell/Alt-Tab/taskbar cannot raise the main window over the elevated child. A standard modal dialog/TaskDialog owned by the main window does this by construction:
The dialog manager keeps activation inside the process.
Existing disabled-owner WM_CLOSE handling already surfaces the active popup.
You avoid the larger set of custom activation guards, input-message block lists, and paint/accessibility work that a modeless Bred4ElevWaitWnd would require.
The remaining cons are manageable and already scoped in your plan:
Owner is still disabled (by the dialog manager, not your code).
Brief dual-dialog visibility (wait dialog behind the elevated confirmation) is acceptable.
Closing a TaskDialog from code without a visible Cancel button needs the documented path: TDF_ALLOW_DIALOG_CANCELLATION + TDM_CLICK_BUTTON(IDCANCEL) from the timer/worker completion callback, returning S_FALSE from the callback to block premature Esc/X/Alt+F4.
Dark theme will need an explicit path (plain TaskDialogIndirect bypasses darkmodelib).
Creation-failure fallback keeps the input-gating path as a safety net only.
Minimize/Alt-Tab/timeout still require the gated SetForegroundWindow + FlashWindowEx restore you already planned.
Everything else in the plan stays intact: focus capture/restore on all outcomes, g_dlg_depth through commit, protocol v3 parent rect/monitor positioning, early parent OpenProcess, SEE_MASK_NOASYNC, and the host (not just auto-approve VM) verification matrix.Required verifications (keep these as hard gates)
Real secure-desktop UAC Cancel / deny and OTS on a host machine.
Wait dialog is foreground before the elevated UI appears.
Wait dialog cannot be dismissed early (Esc/X/Alt+F4 blocked until the worker signals completion).
No activation steal after minimize or Alt-Tab.
Correct DPI / multi-monitor positioning of the elevated dialog relative to the parent.