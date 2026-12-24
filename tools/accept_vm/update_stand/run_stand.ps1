param(
    [Parameter(Mandatory = $true)][string]$Vm,
    [Parameter(Mandatory = $true)][ValidateSet('failure', 'happy')][string]$Mode,
    [string]$Work = 'C:\HyperV\WinRT\projects\updatestand',
    [string]$User = 'ciadmin',
    [string]$Password = 'C1-Testing-VM'
)
$ErrorActionPreference = 'Stop'
$cred = New-Object System.Management.Automation.PSCredential(
    $User, (ConvertTo-SecureString $Password -AsPlainText -Force))
$guestRoot = 'C:\testshare\update_stand'
$s = New-PSSession -VMName $Vm -Credential $cred

function Send-File([string]$local, [string]$remote)
{
    $bytes = [IO.File]::ReadAllBytes($local)
    Invoke-Command -Session $s -ArgumentList $remote -ScriptBlock {
        param($p)
        New-Item -ItemType Directory -Path (Split-Path $p -Parent) -Force | Out-Null
        if (Test-Path $p) { Remove-Item $p -Force }
        [IO.File]::WriteAllBytes($p, [byte[]]@())
    } | Out-Null
    $chunkSize = 262144
    for ($off = 0; $off -lt $bytes.Length; $off += $chunkSize) {
        $end = [Math]::Min($off + $chunkSize, $bytes.Length) - 1
        $chunk = [byte[]]$bytes[$off..$end]
        Invoke-Command -Session $s -ArgumentList $remote, $off, $chunk -ScriptBlock {
            param($p, $o, $c)
            $fs = [IO.File]::Open($p, 'Open', 'Write', 'Read')
            $fs.Seek($o, 'Begin') | Out-Null
            $fs.Write($c, 0, $c.Length)
            $fs.Close()
        } | Out-Null
    }
    $len = Invoke-Command -Session $s -ArgumentList $remote -ScriptBlock {
        param($p) (Get-Item $p).Length
    }
    if ([uint64]$len -ne [uint64]$bytes.Length) {
        throw "transfer mismatch: $remote ($len != $($bytes.Length))"
    }
}

try {
    Invoke-Command -Session $s -ScriptBlock {
        Stop-Process -Name bred4 -Force -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 500
    } | Out-Null
    Invoke-Command -Session $s -ArgumentList $guestRoot -ScriptBlock {
        param($root)
        New-Item -ItemType Directory -Path $root -Force | Out-Null
    } | Out-Null

    Send-File (Join-Path $Work 'cert\stand.pfx') "$guestRoot\cert\stand.pfx"
    Send-File (Join-Path $Work 'cert\stand.cer') "$guestRoot\cert\stand.cer"
    Send-File (Join-Path $Work 'root\releases.json') "$guestRoot\root\releases.json"
    Send-File (Join-Path $Work 'root\dist\v0.3.4\bred4-win64.manifest') "$guestRoot\root\dist\v0.3.4\bred4-win64.manifest"
    Send-File (Join-Path $Work 'root\dist\v0.3.4\bred4-0.3.4-windows-x64.exe') "$guestRoot\root\dist\v0.3.4\bred4-0.3.4-windows-x64.exe"
    Send-File (Join-Path $Work 'client-0.3.3.exe') "$guestRoot\client\bred4.exe"
    Send-File (Join-Path $PSScriptRoot 'stand_driver.ps1') "$guestRoot\stand_driver.ps1"
    Send-File (Join-Path $PSScriptRoot 'guest_server.ps1') "$guestRoot\guest_server.ps1"

    # Signature: the failure run serves 64 zero bytes instead of the real sig.
    if ($Mode -eq 'failure') {
        Invoke-Command -Session $s -ArgumentList "$guestRoot\root\dist\v0.3.4\bred4-win64.manifest.sig" -ScriptBlock {
            param($p)
            [IO.File]::WriteAllBytes($p, (New-Object byte[] 64))
        } | Out-Null
    } else {
        Send-File (Join-Path $Work 'root\dist\v0.3.4\bred4-win64.manifest.sig') "$guestRoot\root\dist\v0.3.4\bred4-win64.manifest.sig"
    }

    # Start the stand server as a SYSTEM task: detached from the WinRM session.
    Invoke-Command -Session $s -ScriptBlock {
        Get-CimInstance Win32_Process |
            Where-Object { $_.CommandLine -like '*guest_server.ps1*' } |
            ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
        $a = New-ScheduledTaskAction -Execute 'cmd.exe' -Argument (
            '/c powershell -NoProfile -ExecutionPolicy Bypass ' +
            '-File C:\testshare\update_stand\guest_server.ps1 ' +
            '-PfxPassword standtest > C:\testshare\update_stand\server.out 2>&1')
        $p = New-ScheduledTaskPrincipal -UserId 'SYSTEM' `
            -LogonType ServiceAccount -RunLevel Highest
        Register-ScheduledTask -TaskName 'upd-stand-server' -Action $a `
            -Principal $p -Force | Out-Null
        Start-ScheduledTask 'upd-stand-server'
    } | Out-Null

    $ready = $false
    for ($i = 0; $i -lt 40; $i++) {
        try {
            $code = Invoke-Command -Session $s -ScriptBlock {
                try {
                    (Invoke-WebRequest 'https://localhost:8443/api/releases' `
                        -UseBasicParsing -TimeoutSec 5).StatusCode
                } catch { 0 }
            }
            if ([int]$code -eq 200) { $ready = $true; break }
        } catch { }
        Start-Sleep -Milliseconds 500
    }
    "server_ready=$ready"
    if (-not $ready) { throw 'stand server did not become ready' }

    # Run the driver in the interactive session.
    Invoke-Command -Session $s -ArgumentList $guestRoot -ScriptBlock {
        param($root)
        Stop-Process -Name bred4 -Force -ErrorAction SilentlyContinue
        Remove-Item "$root\result.json" -Force -ErrorAction SilentlyContinue
        Remove-Item "$root\shots" -Recurse -Force -ErrorAction SilentlyContinue
        $ps = Join-Path $env:WINDIR 'System32\WindowsPowerShell\v1.0\powershell.exe'
        $arg = "-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File $root\stand_driver.ps1 " +
            "-ClientExe $root\client\bred4.exe " +
            "-ApiUrl https://localhost:8443/api/releases " +
            "-ResultPath $root\result.json -ShotsDir $root\shots -Seconds 70"
        $a = New-ScheduledTaskAction -Execute $ps -Argument $arg
        $p = New-ScheduledTaskPrincipal -UserId 'ciadmin' -LogonType Interactive -RunLevel Limited
        Register-ScheduledTask -TaskName 'upd-stand-driver' -Action $a -Principal $p -Force | Out-Null
        Start-ScheduledTask 'upd-stand-driver'
    } | Out-Null

    $resultText = $null
    for ($i = 0; $i -lt 180; $i++) {
        $resultText = Invoke-Command -Session $s -ArgumentList "$guestRoot\result.json" -ScriptBlock {
            param($p)
            if (Test-Path $p) { Get-Content $p -Raw } else { $null }
        }
        if ($resultText) { break }
        Start-Sleep -Seconds 1
    }
    if (-not $resultText) { throw 'driver produced no result' }

    $guestLog = Invoke-Command -Session $s -ScriptBlock {
        $log = Join-Path $env:LOCALAPPDATA 'Bred4\bred4_dbg.log'
        if (Test-Path $log) { Get-Content $log -Tail 80 } else { @() }
    }
    $guestServed = Invoke-Command -Session $s -ScriptBlock {
        Get-Content 'C:\testshare\update_stand\result.json' -Raw
    }

    $outDir = Join-Path $Work ("run-" + $Mode)
    New-Item -ItemType Directory -Path $outDir -Force | Out-Null
    Set-Content -Path (Join-Path $outDir 'result.json') -Value $resultText -Encoding UTF8
    Set-Content -Path (Join-Path $outDir 'app.log') -Value ($guestLog -join "`n") -Encoding UTF8
    "MODE=$Mode"
    $resultText
    "--- app log (update lines) ---"
    $guestLog | Where-Object { $_ -match 'update:' }
} finally {
    Invoke-Command -Session $s -ScriptBlock {
        Stop-ScheduledTask 'upd-stand-server' -ErrorAction SilentlyContinue
        Get-CimInstance Win32_Process |
            Where-Object { $_.CommandLine -like '*guest_server.ps1*' } |
            ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    } -ErrorAction SilentlyContinue | Out-Null
    Remove-PSSession $s -ErrorAction SilentlyContinue
}
