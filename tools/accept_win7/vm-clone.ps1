#Requires -Version 5.1
<#
Win7 acceptance clone lifecycle on top of the frozen golden.
Actions: create (differencing clone + start), start, stop, remove, status.
The active clone is described by vm-state.json; one clone at a time is the
caller's (run-acceptance lock) responsibility.
#>
param(
    [ValidateSet('create', 'start', 'stop', 'remove', 'status')]
    [string]$Action = 'status',
    [string]$RunId = '',
    [string]$VmName = '',
    [int]$MemoryGB = 4,
    [int]$CpuCount = 2,
    [string]$LabSwitch = 'Win7Lab',
    [string]$CloneDir = '',
    [string]$ResultsRoot = '',
    [switch]$Wait
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'win7-common.ps1')

if (-not $CloneDir) {
    $CloneDir = Join-Path $script:Win7Project 'clones'
}
if (-not $ResultsRoot) {
    $ResultsRoot = $script:Win7ResultsRoot
}
if (-not $RunId) {
    $RunId = 'run-' + (Get-Date -Format 'yyyyMMdd-HHmmss')
}
if (-not $VmName) {
    $VmName = "win7accept-$RunId"
}

function Show-State {
    $st = Read-Win7State
    if (-not $st) { return 'no active clone state' }
    $vm = Get-VM -Name $st.vmName -ErrorAction SilentlyContinue
    return [pscustomobject]@{
        runId = $st.runId
        vmName = $st.vmName
        state = if ($vm) { [string]$vm.State } else { 'Missing' }
        cloneVhd = $st.cloneVhd
        vhdExists = (Test-Path -LiteralPath $st.cloneVhd)
        resultsDir = $st.resultsDir
        startedAt = $st.startedAt
        ready = $st.ready
    }
}

switch ($Action) {
    'status' {
        $s = Show-State
        $s | Format-List
        break
    }
    'create' {
        $golden = Get-VM -Name $script:Win7GoldenVm -ErrorAction Stop
        if ($golden.State -ne 'Off') {
            throw "golden VM '$($script:Win7GoldenVm)' must be Off (State=$($golden.State))"
        }
        if (-not (Test-Path -LiteralPath $script:Win7GoldenVhd)) {
            throw "golden VHDX is missing: $($script:Win7GoldenVhd)"
        }
        if (-not (Get-Item -LiteralPath $script:Win7GoldenVhd).IsReadOnly) {
            throw 'golden VHDX is not read-only'
        }
        $prev = Read-Win7State
        if ($prev -and (Get-VM -Name $prev.vmName -ErrorAction SilentlyContinue)) {
            throw ("active clone already exists: $($prev.vmName) ($($prev.runId)); " +
                   'remove it first (vm-clone.ps1 -Action remove)')
        }
        if (Get-VM -Name $VmName -ErrorAction SilentlyContinue) {
            throw "VM '$VmName' already exists"
        }
        New-Item -ItemType Directory -Path $CloneDir -Force | Out-Null
        $cloneVhd = Join-Path $CloneDir ($VmName + '.vhdx')
        if (Test-Path -LiteralPath $cloneVhd) {
            throw "clone VHDX already exists: $cloneVhd"
        }
        $resultsDir = Join-Path $ResultsRoot $RunId
        New-Item -ItemType Directory -Path $resultsDir -Force | Out-Null

        New-VHD -Path $cloneVhd -ParentPath $script:Win7GoldenVhd `
            -Differencing | Out-Null
        New-VM -Name $VmName -Generation 1 -MemoryStartupBytes ($MemoryGB * 1GB) `
            -VHDPath $cloneVhd | Out-Null
        Set-VM -Name $VmName -ProcessorCount $CpuCount `
            -AutomaticCheckpointsEnabled $false -AutomaticStartAction Nothing `
            -AutomaticStopAction ShutDown | Out-Null
        Set-VMMemory -VMName $VmName -DynamicMemoryEnabled $false | Out-Null
        $extra = Get-VMNetworkAdapter -VMName $VmName -Name 'Network Adapter' `
            -ErrorAction SilentlyContinue
        if ($extra) {
            Remove-VMNetworkAdapter -VMName $VmName -Name 'Network Adapter'
        }
        Add-VMNetworkAdapter -VMName $VmName -Name 'Lab NIC' -IsLegacy $true `
            -SwitchName $LabSwitch | Out-Null

        $state = @{
            runId = $RunId
            vmName = $VmName
            cloneVhd = $cloneVhd
            resultsDir = $resultsDir
            createdAt = (Get-Date).ToString('s')
            status = 'created'
        }
        $state | ConvertTo-Json | Set-Content -Path $script:Win7StatePath `
            -Encoding UTF8

        Start-VM -Name $VmName | Out-Null
        $state['startedAt'] = (Get-Date).ToString('s')
        $state['status'] = 'running'
        $state['startedUnity'] = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
        Write-Win7State -State $state
        "CLONE_CREATED vm=$VmName vhd=$cloneVhd results=$resultsDir"

        if ($Wait) {
            $ready = Wait-Win7Ready
            $st = Read-Win7State
            $st['ready'] = $ready
            $st['status'] = 'ready'
            Write-Win7State -State $st
            "WIN7_READY portSec=$($ready.portReadySec) consoleSec=$($ready.consoleReadySec) ps=$($ready.ps)"
        }
        break
    }
    'start' {
        $st = Read-Win7State
        if (-not $st) { throw 'no active clone state' }
        Start-VM -Name $st.vmName | Out-Null
        if ($Wait) {
            $ready = Wait-Win7Ready
            $st['ready'] = $ready
            $st['status'] = 'ready'
            Write-Win7State -State $st
            "WIN7_READY portSec=$($ready.portReadySec) consoleSec=$($ready.consoleReadySec) ps=$($ready.ps)"
        } else {
            'STARTED'
        }
        break
    }
    'stop' {
        $st = Read-Win7State
        if (-not $st) { throw 'no active clone state' }
        $vm = Get-VM -Name $st.vmName -ErrorAction SilentlyContinue
        if (-not $vm) { 'NO_VM'; break }
        if ($vm.State -ne 'Off') {
            $graceful = $false
            try {
                if (Test-Win7Port) {
                    Invoke-Win7Command -ScriptBlock { & shutdown.exe /s /t 0 } |
                        Out-Null
                    $graceful = $true
                }
            } catch {
            }
            if ($graceful) {
                $deadline = (Get-Date).AddSeconds(90)
                while ((Get-Date) -lt $deadline) {
                    Start-Sleep -Seconds 2
                    $s2 = (Get-VM -Name $st.vmName).State
                    if ($s2 -eq 'Off') { break }
                }
            }
            $s3 = (Get-VM -Name $st.vmName -ErrorAction SilentlyContinue).State
            if ($s3 -and $s3 -ne 'Off') {
                Stop-VM -Name $st.vmName -Force -ErrorAction SilentlyContinue |
                    Out-Null
                Start-Sleep -Seconds 2
            }
        }
        $st['status'] = 'stopped'
        Write-Win7State -State $st
        "STOPPED $($st.vmName)"
        break
    }
    'remove' {
        $st = Read-Win7State
        if (-not $st) { 'NO_STATE'; break }
        $vm = Get-VM -Name $st.vmName -ErrorAction SilentlyContinue
        if ($vm -and $vm.State -ne 'Off') {
            try {
                if (Test-Win7Port) {
                    Invoke-Win7Command -ScriptBlock { & shutdown.exe /s /t 0 } |
                        Out-Null
                    $deadline = (Get-Date).AddSeconds(60)
                    while ((Get-Date) -lt $deadline) {
                        Start-Sleep -Seconds 2
                        if ((Get-VM -Name $st.vmName).State -eq 'Off') { break }
                    }
                }
            } catch {
            }
            if ((Get-VM -Name $st.vmName -ErrorAction SilentlyContinue).State -ne 'Off') {
                Stop-VM -Name $st.vmName -Force -ErrorAction SilentlyContinue |
                    Out-Null
            }
        }
        if (Get-VM -Name $st.vmName -ErrorAction SilentlyContinue) {
            Remove-VM -Name $st.vmName -Force | Out-Null
        }
        if (Test-Path -LiteralPath $st.cloneVhd) {
            Remove-Item -LiteralPath $st.cloneVhd -Force
        }
        Remove-Item -LiteralPath $script:Win7StatePath -Force `
            -ErrorAction SilentlyContinue
        "CLONE_REMOVED vm=$($st.vmName) vhd=$($st.cloneVhd)"
        break
    }
}
