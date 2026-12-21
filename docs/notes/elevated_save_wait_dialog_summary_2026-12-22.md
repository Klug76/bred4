# Elevated-save wait dialog: modal vs modeless summary (2026-12-22)

Context: after fixing the focus/foreground bug caused by
`EnableWindow(main, FALSE)` during UAC, the planned next step was a
parent-owned wait UI plus input-gating. Two options were compared.

## Option A — modeless parent-owned wait window + input-gating

- Main window stays enabled; a modeless owned wait window
  (`Bred4ElevWaitWnd`) is shown and the modal pump drops keyboard/mouse/IME/
  close input to our thread.
- Pros: literally no `EnableWindow(owner, FALSE)`; no extra modal dialog.
- Cons: taskbar/Alt-Tab/shell activation can still raise the main window
  above the unowned elevated child dialog (`WM_MOUSEACTIVATE` and input
  filtering cover clicks, not shell activation); needs `HWND_TOPMOST` or
  extra activation guards. Custom window paint (dark theme, accessibility),
  block list for input messages, more code and more edge cases.

## Option B — standard modal parent-owned wait dialog

- A standard modal dialog/TaskDialog owned by the main window is shown while
  the worker runs the UAC/child flow; closed from code when the worker is
  done.
- Pros: standard modality keeps activation inside our process (the wait
  dialog is the active same-process anchor); main cannot be raised over the
  elevated child dialog; existing disabled-owner `WM_CLOSE` handling already
  raises the active popup; less custom code.
- Cons: the dialog manager disables the owner internally (`EnableWindow`
  still happens, just not in our code); two dialogs can be visible briefly
  (wait dialog behind the elevated confirmation dialog); closing a modal
  TaskDialog from code without a Cancel button needs `TDF_ALLOW_DIALOG_CANCELLATION`
  + `TDM_CLICK_BUTTON(IDCANCEL)` from the timer callback and blocking
  premature Esc/X/Alt+F4 via `S_FALSE`; plain `TaskDialogIndirect` does not
  go through darkmodelib; creation-failure fallback is needed; minimize/
  Alt-Tab/timeout still need gated foreground restore/flash and host tests.

## Recommendation

Use **Option B (standard modal parent-owned wait dialog)**. It removes the
root cause by keeping an active same-process anchor instead of fighting
activation after the fact, and resolves the "main covers elevated child"
risk by construction. Keep input-gating only as a fallback if wait-dialog
creation fails; drop the separate modeless wait window. The rest of the
plan (focus capture/restore on all outcomes, `g_dlg_depth` through commit,
gated `SetForegroundWindow`/`FlashWindowEx`, protocol v3 parent rect/monitor
positioning, early parent `OpenProcess`, `SEE_MASK_NOASYNC`, VM/host tests)
stays.

Required verifications: real secure-desktop UAC Cancel/deny and OTS on host
(auto-approve VM is insufficient), wait dialog is foreground before UAC
starts, cannot be dismissed early, no activation steal after minimize/Alt-Tab,
and DPI/multi-monitor positioning of the elevated dialog.

See `docs/notes/plan_elev_save_v3_2026-12-22.md` and
`docs/notes/audit_plan_elev_save_v3_2026-12-22.md`.
