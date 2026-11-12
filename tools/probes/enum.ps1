# enum.ps1 — list all windows of a PID with their classes.
param([int]$ProcId)

Add-Type @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public class E {
    public delegate bool CB(IntPtr h, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool EnumWindows(CB cb, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr h, CB cb, IntPtr lp);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)]
    public static extern int GetClassNameW(IntPtr h, StringBuilder s, int max);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)]
    public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int max);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
}
"@

function Show($h) {
    $cn = New-Object System.Text.StringBuilder 256
    $tt = New-Object System.Text.StringBuilder 256
    [E]::GetClassNameW($h, $cn, 256) | Out-Null
    [E]::GetWindowTextW($h, $tt, 256) | Out-Null
    Write-Output ("h={0} class='{1}' title='{2}'" -f $h, $cn, $tt)
}

$cb = {
    param($h, $lp)
    $pid2 = 0
    [E]::GetWindowThreadProcessId($h, [ref]$pid2) | Out-Null
    if ($pid2 -eq $ProcId) { Show $h }
    return $true
}

[E]::EnumWindows($cb, [IntPtr]::Zero) | Out-Null
# also enumerate children of each found window
Get-Process -Id $ProcId -ErrorAction SilentlyContinue | ForEach-Object {
    $m = $_.MainWindowHandle
    if ($m -ne 0) {
        Write-Output "MainWindowHandle=$m"
        [E]::EnumChildWindows($m, { param($h, $lp) Show $h; return $true }, [IntPtr]::Zero) | Out-Null
    }
}