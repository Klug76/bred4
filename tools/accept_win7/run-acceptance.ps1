#Requires -Version 5.1
<#
Win7 print acceptance orchestrator: clone the frozen golden, push the
ReleaseStatic binary, fixtures and guest scripts, run the CLI matrix, the
GUI driver and the XPS Viewer pass (interactive scheduled tasks), pull the
artifacts, verify them and remove the clone.
#>
param(
    [ValidateSet('all', 'cli', 'gui', 'viewer')]
    [string]$Stage = 'all',
    [string]$RunId = '',
    [ValidateSet('auto', 'gdi')]
    [string]$Backend = 'auto',
    [string]$OutRoot = '',
    [string]$Bred4 = '',
    [switch]$Keep
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'win7-common.ps1')
. (Join-Path $PSScriptRoot '..\accept_vm\vm-lock.ps1')

$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $RunId) { $RunId = 'run-' + (Get-Date -Format 'yyyyMMdd-HHmmss') }
if (-not $OutRoot) { $OutRoot = $script:Win7ResultsRoot }
if (-not $Bred4) { $Bred4 = Join-Path $repo 'build\ReleaseStatic\bred4.exe' }
$runDir = Join-Path $OutRoot $RunId
if (Test-Path -LiteralPath $runDir) { throw "run dir already exists: $runDir" }
New-Item -ItemType Directory -Path $runDir -Force | Out-Null
$fixtures = Join-Path $script:Win7Project 'fixtures'
$transcript = Join-Path $runDir 'orchestrator.log'
Start-Transcript -Path $transcript -Force | Out-Null
$lock = $null
$failed = $false

function Pull-GuestDir([string]$Remote, [string]$Local) {
    New-Item -ItemType Directory -Path $Local -Force | Out-Null
    $names = @(Invoke-Win7Command -ScriptBlock {
        param($d) @(Get-ChildItem -LiteralPath $d -File -ErrorAction SilentlyContinue |
            Select-Object -ExpandProperty Name)
    } -ArgumentList $Remote)
    foreach ($n in $names) {
        $d = Receive-Win7File -RemotePath ($Remote + '\' + $n) `
            -LocalPath (Join-Path $Local $n)
        "  pull $n $($d.bytes)"
    }
}
function Golden-Info {
    $g = Get-VM -Name $script:Win7GoldenVm -ErrorAction Stop
    $f = Get-Item -LiteralPath $script:Win7GoldenVhd
    return @{ readonly = [bool]$f.IsReadOnly; size = $f.Length;
              mtime = $f.LastWriteTimeUtc.ToString('o'); state = [string]$g.State }
}

try {
    $lock = Lock-VmAcceptance -Path $script:Win7LockPath -Owner "run-acceptance $RunId"
    "run=$RunId stage=$Stage backend=$Backend dir=$runDir"

    if (-not (Test-Path -LiteralPath $Bred4)) { throw "missing binary: $Bred4" }
    if ((Get-Service WinRM).Status -ne 'Running') {
        throw 'host WinRM service is stopped: run prep_host.ps1 elevated'
    }
    if (Read-Win7State) {
        throw 'active clone state exists: remove it first (vm-clone.ps1 -Action remove)'
    }
    $goldenBefore = Golden-Info
    if ($goldenBefore.state -ne 'Off' -or -not $goldenBefore.readonly) {
        throw "golden is not Off/readonly: $($goldenBefore | ConvertTo-Json -Compress)"
    }

    "generating fixtures..."
    $pyOut = & python (Join-Path $PSScriptRoot 'gen_fixtures.py') --out $fixtures 2>&1
    if ($LASTEXITCODE -ne 0) { throw "gen_fixtures failed: $pyOut" }

    "creating clone..."
    & (Join-Path $PSScriptRoot 'vm-clone.ps1') -Action create -RunId $RunId -Wait
    $state = Read-Win7State
    $ready = $state['ready']
    "clone ready: port=$($ready.portReadySec)s console=$($ready.consoleReadySec)s ps=$($ready.ps)"

    "pushing assets..."
    $bred4Hash = (Get-FileHash -LiteralPath $Bred4 -Algorithm SHA256).Hash
    $up = @(
        @{ L = $Bred4; R = 'C:\testlab\apps\bred4.exe' },
        @{ L = (Join-Path $PSScriptRoot 'guest\ui.ps1'); R = 'C:\testlab\apps\ui.ps1' },
        @{ L = (Join-Path $PSScriptRoot 'guest\printer.ps1'); R = 'C:\testlab\apps\printer.ps1' },
        @{ L = (Join-Path $PSScriptRoot 'guest\cli_matrix.ps1'); R = 'C:\testlab\apps\cli_matrix.ps1' },
        @{ L = (Join-Path $PSScriptRoot 'guest\driver.ps1'); R = 'C:\testlab\apps\driver.ps1' },
        @{ L = (Join-Path $PSScriptRoot 'guest\viewer.ps1'); R = 'C:\testlab\apps\viewer.ps1' }
    )
    foreach ($f in Get-ChildItem -LiteralPath $fixtures -File) {
        $up += @{ L = $f.FullName; R = ('C:\testlab\files\' + $f.Name) }
    }
    foreach ($u in $up) {
        $r = Send-Win7File -LocalPath $u.L -RemotePath $u.R -ChunkBytes 131072
        "  push $($u.R) $($r.bytes)"
    }
    $backendVal = if ($Backend -eq 'gdi') { 'gdi' } else { '' }
    [void](Invoke-Win7Command -ScriptBlock {
        param($b) Set-Content -Path 'C:\testlab\files\driver.cfg' -Value @("backend=$b") -Encoding ASCII
    } -ArgumentList $backendVal)
    "driver.cfg backend='$backendVal'"

    $suffix = $RunId -replace '[^A-Za-z0-9]', '_'
    if ($Stage -in @('all', 'cli')) {
        "running CLI matrix..."
        $ir = Invoke-Win7Interactive -RemoteScript 'C:\testlab\apps\cli_matrix.ps1' `
            -RunId "$RunId-cli" -TaskName "W7_${suffix}_Cli" -TimeoutMin 10
        "cli task exit=$($ir.exit)"
        Pull-GuestDir 'C:\testlab\results\cli' (Join-Path $runDir 'cli')
        if ($ir.exit -ne 0) { throw "CLI matrix task exit=$($ir.exit)" }
    }
    if ($Stage -in @('all', 'gui')) {
        "running GUI driver..."
        $ir = Invoke-Win7Interactive -RemoteScript 'C:\testlab\apps\driver.ps1' `
            -RunId "$RunId-gui" -TaskName "W7_${suffix}_Gui" -TimeoutMin 12
        "gui task exit=$($ir.exit)"
        Pull-GuestDir 'C:\testlab\results\gui' (Join-Path $runDir 'gui')
        if ($ir.exit -ne 0) { throw "GUI driver task exit=$($ir.exit)" }
    }
    if ($Stage -in @('all', 'viewer')) {
        "running XPS Viewer pass..."
        $ir = Invoke-Win7Interactive -RemoteScript 'C:\testlab\apps\viewer.ps1' `
            -RunId "$RunId-viewer" -TaskName "W7_${suffix}_Viewer" -TimeoutMin 6
        "viewer task exit=$($ir.exit)"
        Pull-GuestDir 'C:\testlab\results\viewer' (Join-Path $runDir 'viewer')
        if ($ir.exit -ne 0) { throw "XPS Viewer task exit=$($ir.exit)" }
    }

    $meta = [ordered]@{
        runId = $RunId
        stage = $Stage
        backend = $Backend
        startedAt = $state.createdAt
        ready = $ready
        clonedAt = $state.createdAt
        cloneVm = $state.vmName
        bred4 = $Bred4
        bred4Sha256 = $bred4Hash
        bred4Bytes = (Get-Item -LiteralPath $Bred4).Length
        fixtures = (Get-Content -LiteralPath (Join-Path $fixtures 'manifest.json') -Raw | ConvertFrom-Json)
        goldenBefore = $goldenBefore
        kept = [bool]$Keep
    }
} catch {
    $failed = $true
    "RUN_ERROR: $($_.Exception.Message)"
} finally {
    try {
        if (-not $Keep) {
            if (Read-Win7State) {
                "removing clone..."
                & (Join-Path $PSScriptRoot 'vm-clone.ps1') -Action remove
            }
        }
        $goldenAfter = Golden-Info
        if ($meta) {
            $meta['finishedAt'] = (Get-Date).ToString('s')
            $meta['goldenAfter'] = $goldenAfter
            $meta | ConvertTo-Json -Depth 8 |
                Set-Content -Path (Join-Path $runDir 'run-meta.json') -Encoding UTF8
        }
    } catch {
        "CLEANUP_ERROR: $($_.Exception.Message)"
        $failed = $true
    }
    Stop-Transcript | Out-Null
    Unlock-VmAcceptance $lock
}

if (-not $failed) {
    "verifying..."
    $verifyOut = & python (Join-Path $PSScriptRoot 'verify_run.py') $runDir 2>&1
    $verifyExit = $LASTEXITCODE
    $verifyOut | ForEach-Object { "  $_" }
    if ($verifyExit -ne 0) { $failed = $true }
}
if ($failed) {
    "RUN_FAILED dir=$runDir"
    exit 1
}
"RUN_PASSED dir=$runDir"
exit 0
