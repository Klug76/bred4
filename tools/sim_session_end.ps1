# bred4 session-end simulator for manual recovery acceptance: writes a
# recovery snapshot and exits the app without the WM_CLOSE save prompt
# (WM_QUERYENDSESSION, WM_ENDSESSION(TRUE), then WM_DESTROY). WM_CLOSE is
# deliberately avoided: it prompts and, on "Don't Save", deletes the
# recovery via recovery_forget().
#
# Usage (the app must be running with a dirty document):
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\sim_session_end.ps1
#   ... -List             only list Bred4MainWnd windows (HWND, PID, title)
#   ... -TargetPid <pid>  pick one of several instances
# Run it at the same elevation as bred4 (UIPI blocks cross-integrity sends).

param(
    [int]$TargetPid = 0,
    [switch]$List
)

$ErrorActionPreference = 'Stop'

Add-Type @"
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class Bred4W32
{
    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

    [DllImport("user32.dll")]
    public static extern bool EnumWindows(EnumWindowsProc cb, IntPtr lp);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetClassName(IntPtr hWnd, StringBuilder sb, int nMax);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetWindowText(IntPtr hWnd, StringBuilder sb, int nMax);

    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint pid);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr SendMessage(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
}
"@

$WM_QUERYENDSESSION = 0x0011
$WM_ENDSESSION      = 0x0016
$WM_DESTROY         = 0x0002
$ENDSESSION_LOGOFF  = [IntPtr]0x80000000

$targets = New-Object System.Collections.Generic.List[object]
$cb = [Bred4W32+EnumWindowsProc]{
    param([IntPtr]$h, [IntPtr]$lp)
    $cls = New-Object System.Text.StringBuilder 256
    [void][Bred4W32]::GetClassName($h, $cls, $cls.Capacity)
    if ($cls.ToString() -eq 'Bred4MainWnd') {
        $title = New-Object System.Text.StringBuilder 512
        [void][Bred4W32]::GetWindowText($h, $title, $title.Capacity)
        $procId = [uint32]0
        [void][Bred4W32]::GetWindowThreadProcessId($h, [ref]$procId)
        $targets.Add([pscustomobject]@{
            Hwnd  = $h
            Pid   = [int]$procId
            Title = $title.ToString()
        })
    }
    return $true
}
[void][Bred4W32]::EnumWindows($cb, [IntPtr]::Zero)

if ($targets.Count -eq 0) {
    Write-Host 'bred4 main window (class Bred4MainWnd) not found.'
    exit 1
}

Write-Host 'bred4 windows:'
$targets | Format-Table -AutoSize | Out-String | Write-Host

if ($List) { exit 0 }

if ($TargetPid -ne 0) {
    $pick = $targets | Where-Object { $_.Pid -eq $TargetPid }
} elseif ($targets.Count -eq 1) {
    $pick = $targets[0]
} else {
    Write-Host 'More than one bred4 window; rerun with -TargetPid <pid>.'
    exit 2
}
if (-not $pick) {
    Write-Host "No bred4 window with PID $TargetPid."
    exit 2
}

if (-not $pick.Title.StartsWith('*')) {
    Write-Host "WARNING: title does not start with '*': the document looks clean,"
    Write-Host '         recovery_write_if_dirty() will write nothing.'
    Write-Host '         Make an edit in the editor first.'
}

Write-Host ('Sending WM_QUERYENDSESSION to HWND 0x{0:X} (PID {1})' -f $pick.Hwnd.ToInt64(), $pick.Pid)
[void][Bred4W32]::SendMessage($pick.Hwnd, $WM_QUERYENDSESSION, [IntPtr]::Zero, $ENDSESSION_LOGOFF)

Write-Host 'Sending WM_ENDSESSION(TRUE)'
[void][Bred4W32]::SendMessage($pick.Hwnd, $WM_ENDSESSION, [IntPtr]1, $ENDSESSION_LOGOFF)

Write-Host 'Sending WM_DESTROY (bypasses WM_CLOSE, so the recovery file is kept)'
[void][Bred4W32]::SendMessage($pick.Hwnd, $WM_DESTROY, [IntPtr]::Zero, [IntPtr]::Zero)

$gone = $false
for ($i = 0; $i -lt 50; $i++) {
    Start-Sleep -Milliseconds 100
    if (-not (Get-Process -Id $pick.Pid -ErrorAction SilentlyContinue)) {
        $gone = $true
        break
    }
}
if ($gone) {
    Write-Host 'bred4 process exited.'
} else {
    Write-Host 'bred4 process is still running; close it manually (do not use /F).'
}

$dir = $env:BRED4_RECOVERY_DIR
if (-not $dir) { $dir = Join-Path $env:LOCALAPPDATA 'Bred4\Recovery' }
Write-Host "Recovery dir: $dir"
if (Test-Path $dir) {
    Get-ChildItem -Path $dir -Filter '*.brd' |
        Sort-Object LastWriteTime -Descending |
        Select-Object -First 5 Name, Length, LastWriteTime |
        Format-Table -AutoSize | Out-String | Write-Host
}
Write-Host 'Log: bred4_dbg.log next to bred4.exe; look for "recovery: wrote".'
