#Requires -Version 5.1
# bred4 VM acceptance: one persistent Hyper-V clone per workday.
# Runs elevated or as a member of Hyper-V Administrators (after re-login).
# The VM is headless: no VMConnect window, no host focus/mouse use.
param(
    [string]$Project = 'bred4win32',
    [string]$VmName = '',
    [ValidateSet('all', 'l0', 'smoke')][string]$Mode = 'all',
    [string]$Scenarios = 'S1,S5',
    [string]$Config = 'DebugStatic',
    [string]$SkillDir = 'C:\Users\admin\.zcode\skills\vm-ui-test',
    [string]$StoreDir = 'C:\HyperV\WinRT',
    [string]$StateFile = '',
    [int]$MemoryGB = 4,
    [int]$TimeoutSec = 300,
    [switch]$CleanupVm
)
$ErrorActionPreference = 'Stop'
Import-Module Hyper-V
. (Join-Path $PSScriptRoot 'vm-lock.ps1')

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$scripts = Join-Path $SkillDir 'scripts'
$user = 'ciadmin'
$password = 'C1-Testing-VM'
$cred = New-Object System.Management.Automation.PSCredential(
    $user, (ConvertTo-SecureString $password -AsPlainText -Force))
if ($StateFile -eq '') {
    $StateFile = Join-Path $root "temp\accept_vm\vm-$Project.json"
}

function Test-HvAccess {
    try { Get-VM -ErrorAction Stop | Out-Null; return $true } catch { return $false }
}
if (-not (Test-HvAccess)) {
    throw ('No Hyper-V access. Run this script elevated, or sign out/in after ' +
           'joining Hyper-V Administrators.')
}

$goldens = @(Get-VM | Where-Object { $_.Name -like 'golden-*' })
foreach ($g in $goldens) {
    if ($g.State -ne 'Off') {
        throw "Golden VM '$($g.Name)' is $($g.State); stop it before cloning."
    }
}
$goldenDisks = @(Get-ChildItem -Path (Join-Path $StoreDir 'base') `
    -Filter golden.vhdx -Recurse -ErrorAction SilentlyContinue)
foreach ($d in $goldenDisks) {
    if (-not $d.IsReadOnly) {
        throw ("Golden disk is writable: {0}. Set IsReadOnly = `$true " +
               "before cloning (parallel clones share it)." -f $d.FullName)
    }
}
Get-VM | Select-Object Name, State | Format-Table -AutoSize |
    Out-String | Write-Host

function Get-FreeRamGB {
    [math]::Round(
        (Get-CimInstance Win32_OperatingSystem).FreePhysicalMemory / 1MB, 1)
}

function Save-State([string]$vm) {
    New-Item -ItemType Directory -Path (Split-Path $StateFile -Parent) -Force |
        Out-Null
    @{ project = $Project; vm = $vm; created = (Get-Date).ToString('o') } |
        ConvertTo-Json | Set-Content -Path $StateFile -Encoding UTF8
}
function Read-State {
    if (-not (Test-Path $StateFile)) { return $null }
    Get-Content $StateFile -Raw | ConvertFrom-Json
}

$lockPath = Join-Path $StoreDir "projects\$Project\accept.lock"
$lock = Lock-VmAcceptance -Path $lockPath `
    -Owner ("{0}/{1}" -f $env:USERNAME, $PID)
try {
if ($CleanupVm) {
    $st = Read-State
    if (-not $st) { throw "No state file: $StateFile" }
    & (Join-Path $scripts '06_cleanup_clones.ps1') -Project $st.project `
        -CloneNames @($st.vm) -StoreDir $StoreDir
    Remove-Item $StateFile -Force
    Write-Host "Removed VM '$($st.vm)' (project '$($st.project)')."
    return
}

$exe = if ($Config -eq 'Debug') { Join-Path $root 'build\bred4.exe' }
       else { Join-Path $root "build\$Config\bred4.exe" }
if (-not (Test-Path $exe)) {
    throw "Missing $exe. Build it first: cd `"$root`" then build.bat $Config"
}
foreach ($s in @('04_make_clone.ps1', '06_cleanup_clones.ps1',
                 '08_ui_test.ps1', 'wad-lib.ps1')) {
    if (-not (Test-Path (Join-Path $scripts $s))) {
        throw "Skill script missing: $(Join-Path $scripts $s)"
    }
}

function Wait-PsDirect([string]$vm, [int]$seconds) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $deadline) {
        try {
            $null = Invoke-Command -VMName $vm -Credential $cred `
                -ScriptBlock { $true } -ErrorAction Stop
            return
        } catch { }
        Start-Sleep -Seconds 5
    }
    throw "PowerShell Direct to '$vm' not ready in $seconds s"
}

function Send-FileToGuest([string]$vm, [string]$hostPath, [string]$guestPath) {
    $bytes = [IO.File]::ReadAllBytes($hostPath)
    $guestDir = Split-Path $guestPath -Parent
    $null = Invoke-Command -VMName $vm -Credential $cred -ScriptBlock {
        param($d, $p)
        New-Item -ItemType Directory -Path $d -Force | Out-Null
        Remove-Item $p -Force -ErrorAction SilentlyContinue
    } -ArgumentList $guestDir, $guestPath
    $chunk = 262144
    for ($off = 0; $off -lt $bytes.Length; $off += $chunk) {
        $n = [Math]::Min($chunk, $bytes.Length - $off)
        $part = New-Object byte[] $n
        [Array]::Copy($bytes, $off, $part, 0, $n)
        $null = Invoke-Command -VMName $vm -Credential $cred -ScriptBlock {
            param($p, $b)
            $fs = [IO.File]::Open($p, [IO.FileMode]::Append,
                                  [IO.FileAccess]::Write)
            try { $fs.Write($b, 0, $b.Length) } finally { $fs.Dispose() }
        } -ArgumentList $guestPath, $part
    }
    $remote = Invoke-Command -VMName $vm -Credential $cred -ScriptBlock {
        param($p) (Get-Item $p).Length
    } -ArgumentList $guestPath
    if ($remote -ne $bytes.Length) {
        throw "transfer $guestPath`: $remote != $($bytes.Length) bytes"
    }
}

function Send-TextToGuest([string]$vm, [string]$text, [string]$guestPath) {
    $null = Invoke-Command -VMName $vm -Credential $cred -ScriptBlock {
        param($p, $t)
        New-Item -ItemType Directory -Path (Split-Path $p -Parent) -Force |
            Out-Null
        Set-Content -Path $p -Value $t -Encoding ASCII
    } -ArgumentList $guestPath, $text
}

# The persistent VM of the day: reuse, start if stopped, or create.
$st = Read-State
if ($VmName -eq '' -and $st) { $VmName = $st.vm }
$created = $false
if ($VmName -ne '') {
    $existing = Get-VM -Name $VmName -ErrorAction SilentlyContinue
    if (-not $existing) { $VmName = '' }
}
if ($VmName -eq '') {
    $runId = Get-Date -Format 'yyyyMMdd-HHmmss'
    & (Join-Path $scripts '04_make_clone.ps1') -Project $Project -RunId $runId `
        -MemoryGB $MemoryGB -StoreDir $StoreDir
    $VmName = "$Project-$runId-01"
    $created = $true
    Save-State $VmName
} else {
    $vm = Get-VM -Name $VmName
    if ($vm.State -ne 'Running') {
        $free = Get-FreeRamGB
        if ($free -lt ($MemoryGB + 2)) {
            throw ("Only {0} GB free RAM; need at least {1} GB to start " +
                   "the clone." -f $free, ($MemoryGB + 2))
        }
        Start-VM -Name $VmName
    }
    Write-Host "Reusing VM '$VmName' (state $($vm.State))."
}
Wait-PsDirect -vm $VmName -seconds 240
Write-Host "VM '$VmName' ready (created=$created)."

$tag = Get-Date -Format 'yyyyMMdd-HHmmss'
$artRoot = Join-Path $StoreDir "projects\$Project\results\$VmName\$tag"
New-Item -ItemType Directory -Path $artRoot -Force | Out-Null
Start-Transcript -Path (Join-Path $artRoot 'host.txt') -Force | Out-Null

try {
    # L0: the lab self-test on the same persistent VM (probe apps only).
    if ($Mode -ne 'smoke') {
        & (Join-Path $scripts '08_ui_test.ps1') -VmName $VmName -Project 'probe' `
            -User $user -Password $password -StoreDir $StoreDir
        Write-Host '[L0] probe PASS x2'
    }

    if ($Mode -ne 'l0') {
        $outDir = "C:\testshare\accept\$tag"
        $null = Invoke-Command -VMName $VmName -Credential $cred -ScriptBlock {
            param($d)
            Get-Process -Name bred4 -ErrorAction SilentlyContinue |
                Stop-Process -Force
            Remove-Item 'C:\testshare\apps\*' -Recurse -Force `
                -ErrorAction SilentlyContinue
            Remove-Item 'C:\testshare\accept\*' -Recurse -Force `
                -ErrorAction SilentlyContinue
            Remove-Item "$env:LOCALAPPDATA\Bred4" -Recurse -Force `
                -ErrorAction SilentlyContinue
            New-Item -ItemType Directory -Path 'C:\testshare\apps', $d `
                -Force | Out-Null
        } -ArgumentList $outDir

        $docHost = Join-Path $root 'temp\accept_vm\doc.txt'
        New-Item -ItemType Directory -Path (Split-Path $docHost -Parent) `
            -Force | Out-Null
        $lines = for ($i = 1; $i -le 200; $i++) {
            if ($i % 10 -eq 1) { "alpha line $i of the smoke document" }
            else { "line $i of the smoke document" }
        }
        Set-Content -Path $docHost -Value $lines -Encoding ASCII

        Send-FileToGuest -vm $VmName -hostPath $exe `
            -guestPath 'C:\testshare\apps\bred4.exe'
        Send-FileToGuest -vm $VmName -hostPath $docHost `
            -guestPath 'C:\testshare\apps\doc.txt'
        Send-FileToGuest -vm $VmName `
            -hostPath (Join-Path $root 'assets\render\emoji_slot.txt') `
            -guestPath 'C:\testshare\apps\emoji.txt'
        Send-FileToGuest -vm $VmName `
            -hostPath (Join-Path $root 'assets\render\foo3.txt') `
            -guestPath 'C:\testshare\apps\foo3.txt'
        $texts = @{
            'driver.ps1'   = Join-Path $PSScriptRoot 'guest\driver.ps1'
            'capture.ps1'  = Join-Path $PSScriptRoot 'guest\capture.ps1'
            'wad-lib.ps1'  = Join-Path $scripts 'wad-lib.ps1'
        }
        foreach ($k in $texts.Keys) {
            Send-TextToGuest -vm $VmName -text (Get-Content $texts[$k] -Raw) `
                -guestPath ("C:\testshare\apps\{0}" -f $k)
        }

        $taskArg = ('-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass ' +
                    '-Command "& ''C:\testshare\apps\driver.ps1'' -OutDir ' +
                    '''{0}'' -Scenarios ''{1}'' *> ''{0}\driver.log''"') -f
                   $outDir, $Scenarios
        $null = Invoke-Command -VMName $VmName -Credential $cred -ScriptBlock {
            param($arg)
            Unregister-ScheduledTask -TaskName 'Bred4Accept' -Confirm:$false `
                -ErrorAction SilentlyContinue
            $a = New-ScheduledTaskAction -Execute 'powershell.exe' `
                -Argument $arg
            $p = New-ScheduledTaskPrincipal -UserId $env:USERNAME `
                -LogonType Interactive -RunLevel Highest
            Register-ScheduledTask -TaskName 'Bred4Accept' -Action $a `
                -Principal $p -Force | Out-Null
            Start-ScheduledTask -TaskName 'Bred4Accept'
        } -ArgumentList $taskArg

        $deadline = (Get-Date).AddSeconds($TimeoutSec)
        $raw = $null
        while ((Get-Date) -lt $deadline) {
            Start-Sleep -Seconds 2
            try {
                $raw = Invoke-Command -VMName $VmName -Credential $cred `
                    -ScriptBlock {
                        param($p)
                        if (Test-Path $p) { Get-Content $p -Raw } else { $null }
                    } -ArgumentList (Join-Path $outDir 'result.json')
            } catch { $raw = $null }
            if ($raw) { break }
        }
        if (-not $raw) {
            throw "driver produced no result.json in $TimeoutSec s (see $outDir\driver.log)"
        }
        $res = $raw | ConvertFrom-Json

        # The driver's verdict first: a lingering app can still lock its log.
        $driverLog = Invoke-Command -VMName $VmName -Credential $cred `
            -ScriptBlock {
                param($p)
                if (Test-Path $p) { Get-Content $p -Raw } else { '' }
            } -ArgumentList (Join-Path $outDir 'driver.log')
        Set-Content -Path (Join-Path $artRoot 'driver.log') -Value $driverLog `
            -Encoding UTF8
        $res | ConvertTo-Json -Depth 8 |
            Set-Content -Path (Join-Path $artRoot 'result.json') -Encoding UTF8

        $shotDir = Join-Path $artRoot 'screens'
        New-Item -ItemType Directory -Path $shotDir -Force | Out-Null
        foreach ($s in @($res.screenshots)) {
            if (-not $s) { continue }
            $bytes = Invoke-Command -VMName $VmName -Credential $cred `
                -ScriptBlock {
                    param($p)
                    if (Test-Path $p) { [IO.File]::ReadAllBytes($p) }
                } -ArgumentList (Join-Path $outDir $s)
            if ($bytes) {
                [IO.File]::WriteAllBytes((Join-Path $shotDir $s), $bytes)
            }
        }
        $logBytes = $null
        for ($i = 0; $i -lt 5 -and -not $logBytes; $i++) {
            try {
                $logBytes = Invoke-Command -VMName $VmName -Credential $cred `
                    -ScriptBlock {
                        $p = 'C:\testshare\apps\bred4_dbg.log'
                        if (Test-Path $p) { [IO.File]::ReadAllBytes($p) }
                    }
            } catch {
                Start-Sleep -Seconds 2
            }
        }
        if ($logBytes) {
            [IO.File]::WriteAllBytes((Join-Path $artRoot 'bred4_dbg.log'),
                                     $logBytes)
        } else {
            Write-Host '[smoke] bred4_dbg.log is locked or missing; skipped'
        }

        Write-Host ("[smoke] status={0} steps={1}" -f $res.status,
                    @($res.steps).Count)
        if ($res.status -ne 'PASS') {
            throw "bred4 smoke FAILED; artifacts: $artRoot"
        }
    }

    Write-Host ("VM {0} left running; cleanup with -CleanupVm" -f $VmName)
} finally {
    Stop-Transcript | Out-Null
}
Write-Host "Artifacts: $artRoot"
} finally {
    Unlock-VmAcceptance $lock
}
