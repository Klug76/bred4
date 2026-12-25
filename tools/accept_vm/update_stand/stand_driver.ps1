#requires -Version 5.1
<#
Drives one updater run inside the guest session: starts the client with the
dev gate pointing at the local stand, posts the Help command, clicks the
dialogs it recognizes and records the outcome.

ASCII-only (PowerShell 5.1 reads a BOM-less file as ANSI).
#>
param(
    [Parameter(Mandatory = $true)][string]$ClientExe,
    [Parameter(Mandatory = $true)][string]$ApiUrl,
    [Parameter(Mandatory = $true)][string]$ResultPath,
    [Parameter(Mandatory = $true)][string]$ShotsDir,
    [int]$Seconds = 60
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Path $ShotsDir -Force | Out-Null

Add-Type -Namespace Stand -Name Win -MemberDefinition @"
[DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
[DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr p, EnumProc cb, IntPtr l);
public delegate bool EnumProc(IntPtr h, IntPtr l);
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, System.Text.StringBuilder s, int n);
[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, System.Text.StringBuilder s, int n);
[DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, out IntPtr none);
[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern bool SetWindowTextW(IntPtr h, string s);
[DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
[DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
[DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
"@

$env:BRED4_UPDATE_ENABLE = '1'
$env:BRED4_UPDATE_API = $ApiUrl
$env:BRED4_LOG = 'debug'

function Get-Text([IntPtr]$h)
{
    $sb = New-Object System.Text.StringBuilder 256
    [void][Stand.Win]::GetWindowTextW($h, $sb, 256)
    return $sb.ToString()
}

function Get-ChildButtonText([IntPtr]$dlg, [int]$id)
{
    $c = [Stand.Win]::GetDlgItem($dlg, $id)
    if ($c -eq [IntPtr]::Zero) { return '' }
    return (Get-Text $c)
}

function Get-ChildTexts([IntPtr]$dlg)
{
    $texts = New-Object System.Collections.ArrayList
    $cb = [Stand.Win+EnumProc]{
        param($h, $l)
        $t = Get-Text $h
        if ($t) { [void]$texts.Add($t) }
        return $true
    }
    [void][Stand.Win]::EnumChildWindows($dlg, $cb, [IntPtr]::Zero)
    return $texts
}

function Get-ProcessWindows([uint32]$pid_)
{
    $list = New-Object System.Collections.ArrayList
    $cb = [Stand.Win+EnumProc]{
        param($h, $l)
        $p = 0
        [void][Stand.Win]::GetWindowThreadProcessId($h, [ref]$p)
        if ($p -eq $pid_) {
            if ([Stand.Win]::IsWindowVisible($h)) {
                $cls = New-Object System.Text.StringBuilder 128
                [void][Stand.Win]::GetClassNameW($h, $cls, 128)
                [void]$list.Add([pscustomobject]@{
                    Hwnd = $h; Caption = (Get-Text $h); Class = $cls.ToString()
                })
            }
        }
        return $true
    }
    [void][Stand.Win]::EnumWindows($cb, [IntPtr]::Zero)
    return $list
}

function Save-Shot([string]$name)
{
    try {
        Add-Type -AssemblyName System.Drawing
        $b = [System.Windows.Forms.SystemInformation]::VirtualScreen
        $bmp = New-Object System.Drawing.Bitmap($b.Width, $b.Height)
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.CopyFromScreen($b.X, $b.Y, 0, 0, $bmp.Size)
        $bmp.Save((Join-Path $ShotsDir $name), [System.Drawing.Imaging.ImageFormat]::Png)
        $g.Dispose()
        $bmp.Dispose()
    } catch { }
}

Add-Type -AssemblyName System.Windows.Forms

$result = [ordered]@{
    mode = if ($ApiUrl) { 'stand' } else { 'none' }
    client = $ClientExe
    started = (Get-Date).ToString('s')
    windows = @()
    version_before = $null
    version_after = $null
    old_files = @()
    log_tail = @()
    shots = @()
}

$result.version_before = [Diagnostics.FileVersionInfo]::GetVersionInfo($ClientExe).FileVersion

$proc = Start-Process -FilePath $ClientExe -WindowStyle Normal -PassThru
$deadline = (Get-Date).AddSeconds($Seconds)
$main = [IntPtr]::Zero
while ((Get-Date) -lt $deadline) {
    $proc.Refresh()
    if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { $main = $proc.MainWindowHandle; break }
    Start-Sleep -Milliseconds 300
}
if ($main -eq [IntPtr]::Zero) {
    $result.windows += 'main-window-timeout'
    $result | ConvertTo-Json -Depth 4 | Set-Content -Path $ResultPath -Encoding UTF8
    try { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue } catch { }
    exit 1
}

Start-Sleep -Seconds 1
[void][Stand.Win]::PostMessageW($main, 0x0111, [IntPtr]0x321, [IntPtr]::Zero) # WM_COMMAND 801
$result.windows += 'posted-idm-help-update'

$handled = @{}
$shot_seq = 0
while ((Get-Date) -lt $deadline) {
    foreach ($w in (Get-ProcessWindows $proc.Id)) {
        $key = ('{0}' -f $w.Hwnd)
        if ($handled.ContainsKey($key)) { continue }
        if ($w.Caption -ne 'Bred4 Update') { continue }
        $handled[$key] = $true
        $result.windows += ("dialog:{0}:{1}" -f $w.Class, $w.Caption)
        $shot_seq++
        Save-Shot (('{0:d2}-{1}.png' -f $shot_seq, ($w.Class -replace '[^A-Za-z0-9]', '_')))
        $result.shots += $shot_seq
        $texts = Get-ChildTexts $w.Hwnd
        if (($texts -contains 'Update') -or ((Get-ChildButtonText $w.Hwnd 1) -eq 'Update')) {
            [void][Stand.Win]::PostMessageW($w.Hwnd, 0x0111, [IntPtr]1, [IntPtr]::Zero)
            $result.windows += 'clicked-update'
        } elseif ($texts -contains 'Yes') {
            [void][Stand.Win]::PostMessageW($w.Hwnd, (0x0400 + 102), [IntPtr]6, [IntPtr]::Zero)
            $result.windows += 'clicked-yes'
        } else {
            [void][Stand.Win]::PostMessageW($w.Hwnd, (0x0400 + 102), [IntPtr]2, [IntPtr]::Zero)
            $result.windows += 'clicked-taskdialog-close'
        }
    }
    Start-Sleep -Milliseconds 400
}

if ($main -ne [IntPtr]::Zero) {
    [void][Stand.Win]::PostMessageW($main, 0x0112, [IntPtr]0xF100, [IntPtr]0x48)
    Start-Sleep -Milliseconds 800
    Save-Shot '99-help-menu.png'
    [void][Stand.Win]::PostMessageW($main, 0x001F, [IntPtr]::Zero, [IntPtr]::Zero)
}

try { $proc.Refresh(); if (-not $proc.HasExited) { [void][Stand.Win]::PostMessageW($main, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) } } catch { }
Start-Sleep -Seconds 2

$result.version_after = [Diagnostics.FileVersionInfo]::GetVersionInfo($ClientExe).FileVersion
$dir = Split-Path -Parent $ClientExe
$result.old_files = @(Get-ChildItem -Path $dir -Filter '*.old-*' -ErrorAction SilentlyContinue |
    ForEach-Object { $_.Name })

$log = Join-Path $env:LOCALAPPDATA 'Bred4\bred4_dbg.log'
if (Test-Path $log) {
    $result.log_tail = @(Get-Content $log -Tail 40 | Where-Object { $_ -match 'update:' })
}
$result | ConvertTo-Json -Depth 4 | Set-Content -Path $ResultPath -Encoding UTF8
"driver done: before=$($result.version_before) after=$($result.version_after)"
