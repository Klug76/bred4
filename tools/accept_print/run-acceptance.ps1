<#
    bred4 manual print acceptance in Windows Sandbox.

    Stages the app (ReleaseStatic by default), print fixtures and the
    guest driver, writes job.wsb, launches the sandbox visibly and waits
    for C:\out\result.txt written by the guest's Finish step. The
    sandbox is left open for inspection; close its window when done.

    Usage:
      powershell -NoProfile -ExecutionPolicy Bypass -File tools\accept_print\run-acceptance.ps1
      ... -Config Debug -MemoryMB 8192 -PrepareOnly
#>
param(
    [ValidateSet('Debug', 'Release', 'ReleaseStatic')]
    [string]$Config = 'ReleaseStatic',
    [int]$MemoryMB = 4096,
    [int]$TimeoutMin = 90,
    [int]$HeavyMB = 200,
    [switch]$PrepareOnly,
    [switch]$KeepOut,
    [switch]$Smoke,
    [switch]$PreviewStress,
    [switch]$NoPrinterRedirection,
    [switch]$Visible,
    [switch]$KeepOpen
)

$ErrorActionPreference = 'Stop'
if ($PreviewStress) { $Smoke = $true }

$here = $PSScriptRoot
$root = Split-Path (Split-Path $here -Parent) -Parent
Set-Location $root
$work = Join-Path $root 'temp\accept-print'
$stage = Join-Path $work 'stage'
$out = Join-Path $work 'out'
$wsb = Join-Path $work 'job.wsb'

if ($Config -eq 'Debug') {
    $exe = Join-Path $root 'build\bred4.exe'
} else {
    $exe = Join-Path $root "build\$Config\bred4.exe"
}
if (-not (Test-Path $exe)) {
    throw "Missing $exe. Build it first: cd `"$root`" then build.bat $Config"
}
$sandbox = Join-Path $env:WINDIR 'System32\WindowsSandbox.exe'
if (-not (Test-Path $sandbox)) {
    throw 'Windows Sandbox is not installed (Pro/Enterprise, Containers-DisposableClientVM).'
}

if (-not $KeepOut -and (Test-Path $out)) {
    Remove-Item $out -Recurse -Force -ErrorAction Stop
}
if (Test-Path $stage) {
    Remove-Item $stage -Recurse -Force -ErrorAction Stop
}
New-Item -ItemType Directory -Force -Path $stage, (Join-Path $stage 'docs'), `
    (Join-Path $out 'logs'), (Join-Path $out 'pdf'), `
    (Join-Path $out 'settings'), (Join-Path $out 'recovery') | Out-Null
$result = Join-Path $out 'result.txt'
if (Test-Path $result) {
    # -KeepOut keeps the previous artifacts, but the guest must still write a
    # fresh result: drop only the stale marker. A file that cannot be removed
    # means a live sandbox still owns the share, so the error stays fatal.
    Remove-Item $result -Force -ErrorAction Stop
}

Copy-Item $exe (Join-Path $stage 'bred4.exe')
Get-ChildItem (Split-Path $exe -Parent) -Filter '*.dll' -File `
    -ErrorAction SilentlyContinue | Copy-Item -Destination $stage
Copy-Item (Join-Path $here 'guest\run.ps1') $stage
Copy-Item (Join-Path $here 'guest\checklist.md') $stage
$capture = Join-Path $here 'guest\capture_dxgi.exe'
if (-not (Test-Path $capture)) {
    & (Join-Path $here 'build_capture.bat') | Write-Host
    if ($LASTEXITCODE -ne 0) {
        throw "build_capture.bat failed with exit code $LASTEXITCODE"
    }
}
if (Test-Path $capture) {
    Copy-Item $capture $stage
} else {
    Write-Warning 'capture_dxgi.exe is missing; DXGI capture is skipped.'
}
Set-Content (Join-Path $stage 'config.txt') `
    ("config={0}`nbuilt={1}" -f $Config, (Get-Item $exe).LastWriteTime) `
    -Encoding ASCII
Set-Content (Join-Path $stage 'heavy_mb.txt') $HeavyMB -Encoding ASCII
if ($Smoke) {
    Set-Content (Join-Path $stage 'smoke.txt') 'smoke' -Encoding ASCII
}
if ($PreviewStress) {
    Set-Content (Join-Path $stage 'hold.txt') 'hold' -Encoding ASCII
}
Remove-Item (Join-Path $out 'print-ready.txt'),
    (Join-Path $out 'finish.txt') -Force -ErrorAction SilentlyContinue

# -- fixtures ----------------------------------------------------------
$docs = Join-Path $stage 'docs'
$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine('# bred4 print acceptance')
[void]$sb.AppendLine('')
for ($i = 0; $i -lt 120; $i++) {
    switch ($i % 6) {
        0 { [void]$sb.AppendLine("## Section $i") }
        1 { [void]$sb.AppendLine("Paragraph $i with normal words, digits 0123456789 and punctuation.") }
        2 { [void]$sb.AppendLine("`tindented`tline`t$i") }
        3 { [void]$sb.AppendLine('    code line ' + $i + ': if (a < b) { x = y + z; }') }
        4 { [void]$sb.AppendLine(('long line {0} ' -f $i) + ('abcdefghij' * 30)) }
        default { [void]$sb.AppendLine('') }
    }
}
Set-Content (Join-Path $docs 'accept.md') $sb.ToString() -Encoding UTF8

$sb = New-Object System.Text.StringBuilder
for ($i = 0; $i -lt 9000; $i++) {
    [void]$sb.AppendLine(('line {0:D5} tail of a printable document' -f $i))
}
Set-Content (Join-Path $docs 'long.txt') $sb.ToString() -Encoding UTF8

Set-Content (Join-Path $docs 'minified.js') `
    (('var a=1;function f(x){return x*2;}' * 12000) + "`n") -Encoding UTF8
Set-Content (Join-Path $docs 'empty.txt') '' -Encoding ASCII

$mixed = "alpha`r`nbeta`ngamma`rdelta`r`n"
[System.IO.File]::WriteAllText((Join-Path $docs 'mixed-eol.txt'), $mixed,
    (New-Object System.Text.UTF8Encoding($false)))

# -- sandbox config ----------------------------------------------------
function XmlEsc([string]$s) {
    return $s.Replace('&', '&amp;').Replace('<', '&lt;').Replace('>', '&gt;')
}
$printerRedir = if ($NoPrinterRedirection) { 'Disable' } else { 'Enable' }
$cfg = @"
<?xml version="1.0" encoding="utf-8"?>
<Configuration>
  <MemoryInMB>$MemoryMB</MemoryInMB>
  <PrinterRedirection>$printerRedir</PrinterRedirection>
  <MappedFolders>
    <MappedFolder>
      <HostFolder>$(XmlEsc $stage)</HostFolder>
      <SandboxFolder>C:\stage</SandboxFolder>
      <ReadOnly>false</ReadOnly>
    </MappedFolder>
    <MappedFolder>
      <HostFolder>$(XmlEsc $out)</HostFolder>
      <SandboxFolder>C:\out</SandboxFolder>
      <ReadOnly>false</ReadOnly>
    </MappedFolder>
  </MappedFolders>
  <LogonCommand>
    <Command>cmd.exe /c powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\stage\run.ps1 &gt; C:\out\console.log 2&gt;&amp;1</Command>
  </LogonCommand>
</Configuration>
"@
[System.IO.File]::WriteAllText($wsb, $cfg,
    (New-Object System.Text.UTF8Encoding($false)))

Write-Host "Config : $Config ($exe)"
$mode = if ($Smoke) { 'auto-smoke' } else { 'manual menu' }
if ($Smoke -and -not $Visible) { $mode += ' (hidden desktop)' }
Write-Host "Mode   : $mode"
Write-Host "Printer: $printerRedir redirection"
Write-Host "Stage  : $stage"
Write-Host "Out    : $out"
Write-Host "WSB    : $wsb"
if ($PrepareOnly) {
    Write-Host ''
    Write-Host 'PrepareOnly: launch manually with:'
    Write-Host ('  "{0}" "{1}"' -f $sandbox, $wsb)
    exit 0
}

# 24H2+: RemoteSession + vmmemWindowsSandbox; WindowsSandboxServer.exe is
# a long-lived broker (survives wsb stop, PID changes), not a VM marker.
$sandboxProcs = @('WindowsSandbox', 'WindowsSandboxClient',
    'WindowsSandboxRemoteSession', 'vmmemWindowsSandbox')
if (Get-Process $sandboxProcs -ErrorAction SilentlyContinue) {
    throw 'Windows Sandbox is already running; close it first (only one instance is supported).'
}

# Hidden launch (howto section 4): the client runs on a private Win32 desktop,
# so its window is invisible and the foreground window does not change.
function Start-HiddenSandbox([string]$sandboxExe, [string]$wsbPath) {
    if (-not ('Bred4HiddenSandbox' -as [type])) {
        Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class Bred4HiddenSandbox {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct STARTUPINFO {
        public int cb;
        public string lpReserved;
        public string lpDesktop;
        public string lpTitle;
        public int dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars;
        public int dwFillAttribute, dwFlags;
        public short wShowWindow, cbReserved2;
        public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError;
    }
    [StructLayout(LayoutKind.Sequential)]
    public struct PROCESS_INFORMATION {
        public IntPtr hProcess, hThread;
        public int dwProcessId, dwThreadId;
    }
    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern IntPtr CreateDesktop(string name, IntPtr dev,
        IntPtr dm, int flags, uint access, IntPtr sa);
    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool CloseDesktop(IntPtr desk);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern bool CreateProcess(string app, string cmd,
        IntPtr pa, IntPtr ta, bool inherit, uint flags, IntPtr env,
        string cwd, ref STARTUPINFO si, out PROCESS_INFORMATION pi);
    [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
    public static int Launch(string exe, string args, string desktop) {
        STARTUPINFO si = new STARTUPINFO();
        si.cb = Marshal.SizeOf(si);
        si.lpDesktop = desktop;
        si.dwFlags = 1;          /* STARTF_USESHOWWINDOW */
        si.wShowWindow = 4;      /* SW_SHOWNOACTIVATE */
        string cmd = "\"" + exe + "\" \"" + args + "\"";
        PROCESS_INFORMATION pi;
        if (!CreateProcess(null, cmd, IntPtr.Zero, IntPtr.Zero, false, 0,
                IntPtr.Zero, null, ref si, out pi))
            return -1;
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return pi.dwProcessId;
    }
}
"@
    }
    $name = 'bred4-sbx-' + $PID
    $desk = [Bred4HiddenSandbox]::CreateDesktop($name, [IntPtr]::Zero,
        [IntPtr]::Zero, 0, 0x10000000, [IntPtr]::Zero)
    if ($desk -eq [IntPtr]::Zero) { return $null }
    $sandboxPid = [Bred4HiddenSandbox]::Launch($sandboxExe, $wsbPath, $name)
    if ($sandboxPid -lt 0) {
        [void][Bred4HiddenSandbox]::CloseDesktop($desk)
        return $null
    }
    return [pscustomobject]@{ Desktop = $desk; Pid = $sandboxPid }
}

function Get-ForegroundWindow {
    if (-not ('Bred4Fg' -as [type])) {
        Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class Bred4Fg {
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
}
"@
    }
    return [Bred4Fg]::GetForegroundWindow()
}

function Invoke-WinappPreviewStress {
    $shotsDir = Join-Path $out 'screens'
    New-Item -ItemType Directory -Force -Path $shotsDir | Out-Null
    $log = Join-Path $shotsDir 'host-winrt-stress.txt'
    Add-Content -Path $log -Value ('start ' + (Get-Date -Format o)) `
        -Encoding UTF8
    if (-not (Get-Command winapp -ErrorAction SilentlyContinue)) {
        Add-Content -Path $log -Value 'winapp not found; skipped' `
            -Encoding UTF8
        return
    }
    $shot = Join-Path $shotsDir 'target-winrt.png'
    Add-Content -Path $log -Value ('winapp target screenshot sandbox -o ' +
        $shot) -Encoding UTF8
    # winapp writes progress to stderr; a native stderr record would stop
    # the harness under $ErrorActionPreference = 'Stop'.
    $old = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        & winapp target screenshot sandbox -o $shot 2>&1 |
            Out-File -FilePath $log -Append -Encoding UTF8
        $code = $LASTEXITCODE
        Add-Content -Path $log -Value ('screenshot exit={0}' -f $code) `
            -Encoding UTF8
        & winapp target exec sandbox -- cmd /c echo exec-ok 2>&1 |
            Out-File -FilePath $log -Append -Encoding UTF8
        Add-Content -Path $log -Value ('exec exit={0}' -f $LASTEXITCODE) `
            -Encoding UTF8
    } finally {
        $ErrorActionPreference = $old
    }
    Start-Sleep -Seconds 1
    Add-Content -Path $log -Value ('done ' + (Get-Date -Format o)) `
        -Encoding UTF8
}

$hidden = $Smoke -and -not $Visible
$before = @(Get-Process $sandboxProcs -ErrorAction SilentlyContinue |
    ForEach-Object { $_.Id })
$vmwpBefore = @(Get-Process vmwp -ErrorAction SilentlyContinue |
    ForEach-Object { $_.Id })
$hiddenInfo = $null
$fgBefore = Get-ForegroundWindow
$failCode = $null
try {
    if ($hidden) {
        $hiddenInfo = Start-HiddenSandbox $sandbox $wsb
        if ($hiddenInfo) {
            Start-Sleep -Seconds 2
            $fgAfter = Get-ForegroundWindow
            Write-Host ('Sandbox launched on a hidden desktop; foreground unchanged: {0}' -f ($fgBefore -eq $fgAfter))
        } else {
            Write-Warning 'Hidden launch failed; falling back to a visible sandbox.'
            Start-Process -FilePath $sandbox -ArgumentList ('"' + $wsb + '"')
        }
    } else {
        Start-Process -FilePath $sandbox -ArgumentList ('"' + $wsb + '"')
        Write-Host 'Sandbox launched visibly.'
    }

    $started = Get-Date
    $deadline = (Get-Date).AddMinutes($TimeoutMin)
    $ready = Join-Path $out 'print-ready.txt'
    $finish = Join-Path $out 'finish.txt'
    $stressDone = $false
    while ($true) {
        if (Test-Path $result) {
            if ((Get-Item $result).LastWriteTime -ge $started) { break }
            Remove-Item $result -Force -ErrorAction SilentlyContinue
        }
        if ((Get-Date) -gt $deadline) {
            Write-Warning "No fresh result.txt after $TimeoutMin min. See $out and $stage."
            $failCode = 2
            break
        }
        $alive = Get-Process $sandboxProcs -ErrorAction SilentlyContinue
        if (-not $alive) {
            Write-Warning "The sandbox exited without result.txt. See $out\console.log, $out\guest-start.txt and $stage\guest-start.txt."
            $failCode = 3
            break
        }
        if ($PreviewStress -and -not $stressDone -and (Test-Path $ready) -and
            ((Get-Item $ready).LastWriteTime -ge $started)) {
            Write-Host 'Preview stress: driving the WinRT print UI via winapp...'
            Invoke-WinappPreviewStress
            Set-Content -Path $finish -Value 'done' -Encoding ASCII
            $stressDone = $true
        }
        Start-Sleep -Seconds 2
    }

    if (Test-Path $result) {
        Write-Host ''
        Write-Host '-- result.txt --'
        Get-Content $result
        Write-Host ''
        Write-Host '-- artifacts --'
        Get-ChildItem $out -Recurse -File |
            ForEach-Object { Write-Host ("{0}  {1} bytes" -f $_.FullName, $_.Length) }
        Write-Host ''
    }

    # A smoke run must fail when the guest reports failed checks: the guest
    # only writes the flags and always exits 0, the host owns the verdict.
    if (-not $failCode -and $Smoke -and (Test-Path $result)) {
        $flags = @{}
        foreach ($line in Get-Content $result) {
            if ($line -match '^([a-z-]+)=(.*)$') {
                $flags[$Matches[1]] = $Matches[2]
            }
        }
        $bad = @()
        if ($flags['winrt-app'] -eq 'False') { $bad += 'winrt-app' }
        if ($flags['gdi-app'] -eq 'False') { $bad += 'gdi-app' }
        if ($flags['pdf-printer']) {
            if ($flags['cli-winrt-ok'] -eq 'False') { $bad += 'cli-winrt-ok' }
            if ($flags['cli-gdi-ok'] -eq 'False') { $bad += 'cli-gdi-ok' }
        }
        if ($bad.Count -gt 0) {
            Write-Warning ('smoke failed: ' + ($bad -join ', '))
            $failCode = 4
        }
    }
} finally {
    if ((-not $KeepOpen) -or $hidden) {
        # Close from the host (howto sections 3/4): no shutdown from inside, so no
        # "Windows Sandbox is shutting down..." modal.
        Start-Sleep -Seconds 1
        $new = @(Get-Process $sandboxProcs -ErrorAction SilentlyContinue |
            Where-Object { $before -notcontains $_.Id })
        foreach ($proc in $new) {
            try { Stop-Process -Id $proc.Id -Force } catch { }
        }
        if ($hiddenInfo -and $hiddenInfo.Desktop -ne [IntPtr]::Zero) {
            Start-Sleep -Seconds 2
            try {
                [void][Bred4HiddenSandbox]::CloseDesktop($hiddenInfo.Desktop)
            } catch { }
        }
        Write-Host 'Sandbox closed; artifacts are in out.'
        Start-Sleep -Seconds 3
        $orphan = @(Get-Process vmwp -ErrorAction SilentlyContinue |
            Where-Object { $vmwpBefore -notcontains $_.Id })
        if ($orphan) {
            $ids = ($orphan | ForEach-Object { $_.Id }) -join ','
            Write-Warning ("Sandbox VM worker still running (PID {0}). From an elevated shell: Stop-Process -Id {0} -Force" -f $ids)
        }
    } else {
        Write-Host 'Close the sandbox window when you are done inspecting it.'
    }
}
if ($failCode -ne $null) { exit $failCode }
