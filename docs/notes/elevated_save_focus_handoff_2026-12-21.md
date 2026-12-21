# Elevated save: foreground/focus handoff mechanism (2026-12-21)

This note describes how Bred4 restores foreground and keyboard focus around
the elevated-save UAC flow, and lists questions for an independent audit.

## 1. Window ownership of the elevated TaskDialog

The elevated confirmation dialog is **not owned/parented by the main Bred4
window**. It is a top-level `#32770` TaskDialog created inside the elevated
child process with:

```c
TASKDIALOGCONFIG cfg = { 0 };
cfg.cbSize = sizeof cfg;
cfg.hwndParent = NULL;
cfg.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_CALLBACK_TIMER;
cfg.pszWindowTitle = L"Bred4";
cfg.pszMainIcon = TD_WARNING_ICON;
cfg.pszMainInstruction =
    L"Bred4 will save this file with administrator rights.";
cfg.pszContent = content; /* final path, size, replacing/creating */
cfg.pButtons = k_btns;    /* Continue (100), Cancel (IDCANCEL) */
cfg.cButtons = 2;
cfg.nDefaultButton = IDCANCEL;
cfg.pfCallback = confirm_cb;
```

The child process is a separate elevated process launched by the limited
parent:

```c
si.fMask = SEE_MASK_NOCLOSEPROCESS;
si.lpVerb = L"runas";
si.lpFile = exe;                 /* absolute bred4.exe */
si.lpParameters = L"--elevated-save \"<pipe-name>\"";
si.lpDirectory = L"C:\\Windows\\System32";
si.nShow = SW_SHOWNORMAL;
ShellExecuteExW(&si);
```

The parent passes only `parent_pid` and `parent_creation_time` in the pipe
request (for liveness checks), not its HWND. The elevated child runs in the
same interactive session/desktop but with a different token/integrity level;
the parent main window stays in the limited process and is disabled while the
worker thread runs.

## 2. Flow and code

### Parent main thread (`win_main_save.c`, `win_elevate.c`)

```c
win_modal_enter();                 /* g_dlg_depth++ */
bool ran = win_elevate_run_modal(g_main, gi.path, bytes, len,
                                 &gi.baseline, gi.target_existed, &er);
win_modal_leave();                 /* g_dlg_depth-- */
/* process er: on WIN_ELEVATE_OK -> ok = true; elevate_ok = true */
/* ... metadata commit ... */
win_session_save_committed(&g_session, path, enc, bom, eol);
doc_ui_refresh();
if (elevate_ok && g_active_pane) SetFocus(g_active_pane);
```

`win_elevate_run_modal()`:

```c
BOOL was_enabled = owner && IsWindowEnabled(owner);
if (owner && was_enabled) EnableWindow(owner, FALSE);
HCURSOR prev_cursor = GetCursor();
SetCursor(LoadCursorW(NULL, IDC_WAIT));
uintptr_t th = _beginthreadex(NULL, 0, elevate_worker, &job, 0, NULL);
for (;;) {
    DWORD w = MsgWaitForMultipleObjectsEx(1, &job.done, INFINITE,
                                          QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    if (w == WAIT_OBJECT_0) break;
    if (w == WAIT_OBJECT_0 + 1) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        SetCursor(LoadCursorW(NULL, IDC_WAIT));
        continue;
    }
    break;
}
WaitForSingleObject((HANDLE)th, INFINITE);
CloseHandle((HANDLE)th);
if (owner && was_enabled) {
    EnableWindow(owner, TRUE);
    restore_owner_foreground(owner);
}
SetCursor(prev_cursor ? prev_cursor : LoadCursorW(NULL, IDC_ARROW));
```

`restore_owner_foreground()`:

```c
static void restore_owner_foreground(HWND owner)
{
    if (!owner || GetForegroundWindow() == owner) return;
    if (IsIconic(owner)) ShowWindow(owner, SW_RESTORE);
    if (SetForegroundWindow(owner)) return;
    HWND fg = GetForegroundWindow();
    DWORD fg_tid = fg ? GetWindowThreadProcessId(fg, NULL) : 0;
    DWORD tid = GetCurrentThreadId();
    if (fg_tid && fg_tid != tid && AttachThreadInput(tid, fg_tid, TRUE)) {
        SetForegroundWindow(owner);
        AttachThreadInput(tid, fg_tid, FALSE);
    }
}
```

### Elevated child (`win_elevate.c`)

`ConfirmCtx` carries `parent_pid` from the request. TaskDialog callback:

```c
case TDN_CREATED:
    SetForegroundWindow(hwnd);
    BringWindowToTop(hwnd);
    return S_OK;
...
case TDN_BUTTON_CLICKED:
    if (ctx && ctx->parent_pid)
        AllowSetForegroundWindow(ctx->parent_pid);
    return S_OK;
```

Timer fallback (10 min timeout, parent process death, pipe closure) calls
`SendMessageW(hwnd, TDM_CLICK_BUTTON, IDCANCEL, 0)`, which also goes through
`TDN_BUTTON_CLICKED` and grants foreground permission if the parent is alive.
On success the parent later restores focus to the edit pane only after
`win_session_save_committed()`/`doc_ui_refresh()`; on non-success the parent
does not call `SetFocus` (the CHANGED path shows a toast only and marks the
disk notice).

## 3. Problem found on host and reproduction

Observed with ZCode window behind Bred4 on the interactive host desktop:

1. After clicking **Continue** in the elevated TaskDialog, the caret blinked
   in Bred4 and the edit pane had keyboard focus, but typed characters went to
   the ZCode window behind Bred4.
2. Clicks on ZCode initially did not bring its window to the foreground; only
   clicking Bred4 (and then ZCode) normalized activation.

Root cause: `EnableWindow(owner, FALSE)` while Bred4 was foreground made
Windows activate the next window in Z-order (ZCode). The elevated child
dialog is in another process and took foreground while shown; after it closed,
foreground returned to the previously active background window rather than to
the disabled/just-re-enabled Bred4. `SetFocus(g_active_pane)` set focus inside
the Bred4 thread (so the caret appeared), but did not restore foreground, so
keyboard input stayed with the background window.

Reproduced in VM S9 with a background WinForms window (`Bred4BgWindow`) behind
Bred4:

- Before fix: `s9-focus` PASS, `s9-foreground` FAIL
  (`GetForegroundWindow()` was the background window PID).
- After fix: VM S9 32/32 PASS (`s9-foreground` PASS, `s9-focus` PASS);
  `gate.bat` Debug 83/83 + perf 6/6.

## 4. Questions for an independent audit

1. Is the pair `AllowSetForegroundWindow(parent_pid)` in
   `TDN_BUTTON_CLICKED` + `SetForegroundWindow(owner)` after
   `EnableWindow(owner, TRUE)` sound across: same-user UAC consent, UAC
   cancel, over-the-shoulder elevation (different admin credentials), dialog
   closed with X/Esc, auto-cancel timeout, parent killed while dialog open?
2. Is the `AttachThreadInput(current, foreground_thread)` fallback safe and
   sufficient when `SetForegroundWindow` is refused? Could attaching to a
   hung or cross-integrity foreground thread cause issues or is there a
   better supported fallback (`SwitchToThisWindow`, owner window, etc.)?
3. Would it be better to pass the main HWND to the elevated child and make
   the TaskDialog owned by it (`TASKDIALOGCONFIG.hwndParent = parent_hwnd`),
   or is cross-process/cross-integrity ownership not viable? Would a hidden
   intermediate window or `LockSetForegroundWindow` be preferable to
   disabling the main window?
4. Could `EnableWindow(owner, FALSE)` activation of another app be avoided
   altogether while still blocking interaction during the modal wait? Is
   restoring foreground after the fact the right approach?
5. Is there a race where `AllowSetForegroundWindow(parent_pid)` permission is
   revoked by a subsequent user input before the parent calls
   `SetForegroundWindow`? If yes, what is the recommended ordering?
6. On cancel/failure paths, the parent restores foreground but does not
   explicitly `SetFocus` the edit pane. Does normal Windows activation restore
   focus reliably, or should the edit pane be focused explicitly for every
   outcome (and how to avoid triggering the disk-change check before session
   metadata is committed)?
7. Any Windows 7 compatibility or DPI/multi-monitor/Alt-Tab/Taskbar edge
   cases for this foreground handoff?
