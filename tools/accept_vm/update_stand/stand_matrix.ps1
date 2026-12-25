param(
    [Parameter(Mandatory = $true)][string]$Vm,
    [string]$Work = 'C:\HyperV\WinRT\projects\updatestand',
    [string]$User = 'ciadmin',
    [string]$Password = 'C1-Testing-VM',
    [string[]]$Only = @()
)
$ErrorActionPreference = 'Stop'
$cred = New-Object System.Management.Automation.PSCredential(
    $User, (ConvertTo-SecureString $Password -AsPlainText -Force))
$guestRoot = 'C:\testshare\update_stand'
$s = New-PSSession -VMName $Vm -Credential $cred
$sendSeq = Join-Path $PSScriptRoot 'send_seq.ps1'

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
    if ([uint64]$len -ne [uint64]$bytes.Length) { throw "transfer mismatch: $remote" }
}

function Invoke-Guest([scriptblock]$sb, $arg = $null)
{
    if ($null -ne $arg) {
        Invoke-Command -Session $s -ArgumentList $arg -ScriptBlock $sb
    } else {
        Invoke-Command -Session $s -ScriptBlock $sb
    }
}

function Set-Root([string]$variant)
{
    Invoke-Guest {
        $root = 'C:\testshare\update_stand\root'
        Copy-Item "$root\good\releases.json" "$root\releases.json" -Force
        Copy-Item "$root\good\sig" "$root\dist\v0.3.4\bred4-win64.manifest.sig" -Force
        Copy-Item "$root\good\exe" "$root\dist\v0.3.4\bred4-0.3.4-windows-x64.exe" -Force
    } | Out-Null
    switch ($variant) {
        'badhash' {
            Invoke-Guest {
                $p = 'C:\testshare\update_stand\root\dist\v0.3.4\bred4-0.3.4-windows-x64.exe'
                $b = [IO.File]::ReadAllBytes($p)
                $b[0x2000] = $b[0x2000] -bxor 0xFF
                [IO.File]::WriteAllBytes($p, $b)
            } | Out-Null
        }
        'missing-exe' {
            Invoke-Guest {
                Move-Item 'C:\testshare\update_stand\root\dist\v0.3.4\bred4-0.3.4-windows-x64.exe' `
                    'C:\testshare\update_stand\root\dist\v0.3.4\bred4.exe.missing' -Force
            } | Out-Null
        }
        'downgrade' {
            Invoke-Guest {
                $json = '[{"tag_name":"v0.3.2","draft":false,"assets":[]}]'
                [IO.File]::WriteAllText('C:\testshare\update_stand\root\releases.json',
                    $json, [Text.UTF8Encoding]::new($false))
            } | Out-Null
        }
    }
}

function Reset-Client([string]$dir)
{
    Invoke-Guest -arg $dir {
        param($dir)
        Stop-Process -Name bred4 -Force -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 400
        New-Item -ItemType Directory -Path $dir -Force | Out-Null
        Copy-Item 'C:\testshare\update_stand\base\bred4.exe' "$dir\bred4.exe" -Force
    } | Out-Null
}

function Run-Scenario([string]$name, [string]$dir, [string]$variant, [string]$keys)
{
    "=== $name ==="
    Set-Root $variant
    Reset-Client $dir
    Invoke-Guest -arg "$guestRoot\result.json" {
        param($p) Remove-Item $p -Force -ErrorAction SilentlyContinue
    } | Out-Null

    $driver = "$guestRoot\stand_driver.ps1"
    Invoke-Guest -arg @($dir, $driver) {
        param($dir, $driver)
        $ps = Join-Path $env:WINDIR 'System32\WindowsPowerShell\v1.0\powershell.exe'
        $arg = "-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File $driver " +
            "-ClientExe `"$dir\bred4.exe`" -ApiUrl https://localhost:8443/api/releases " +
            "-ResultPath C:\testshare\update_stand\result.json " +
            "-ShotsDir C:\testshare\update_stand\shots -Seconds 45"
        $a = New-ScheduledTaskAction -Execute $ps -Argument $arg
        $p = New-ScheduledTaskPrincipal -UserId 'ciadmin' -LogonType Interactive -RunLevel Limited
        Register-ScheduledTask -TaskName 'upd-scenario' -Action $a -Principal $p -Force | Out-Null
        Start-ScheduledTask 'upd-scenario'
    } | Out-Null

    if ($keys) {
        Start-Sleep -Seconds 4
        foreach ($k in $keys.Split(';')) {
            & $sendSeq -Vm $Vm -Sequence $k.Split(',')
            Start-Sleep -Seconds 2
        }
    }

    $resultText = $null
    for ($i = 0; $i -lt 120; $i++) {
        $resultText = Invoke-Guest -arg "$guestRoot\result.json" {
            param($p) if (Test-Path $p) { Get-Content $p -Raw } else { $null }
        }
        if ($resultText) { break }
        Start-Sleep -Seconds 1
    }

    $report = Invoke-Guest -arg $dir {
        param($dir)
        $vi = [Diagnostics.FileVersionInfo]::GetVersionInfo("$dir\bred4.exe")
        $old = @(Get-ChildItem $dir -Filter '*.old-*' | ForEach-Object { $_.Name })
        $log = Join-Path $env:LOCALAPPDATA 'Bred4\bred4_dbg.log'
        $lines = @()
        if (Test-Path $log) {
            $lines = @(Get-Content $log -Tail 40 | Where-Object { $_ -match 'update:' })
        }
        [pscustomobject]@{ version = $vi.FileVersion; old = $old; log = $lines }
    }
    "version=$($report.version) old=$($report.old -join ',')"
    $report.log | ForEach-Object { "  $_" }
    if ($resultText) {
        $r = $resultText | ConvertFrom-Json
        "dialogs=" + (($r.windows | Where-Object { $_ -like 'dialog*' -or $_ -like 'clicked*' }) -join ' | ')
    }
}

try {
    Invoke-Guest {
        Stop-Process -Name bred4 -Force -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 500
    } | Out-Null

    Send-File (Join-Path $Work 'cert\stand.pfx') "$guestRoot\cert\stand.pfx"
    Send-File (Join-Path $Work 'cert\stand.cer') "$guestRoot\cert\stand.cer"
    Send-File (Join-Path $Work 'root\releases.json') "$guestRoot\root\good\releases.json"
    Send-File (Join-Path $Work 'root\dist\v0.3.4\bred4-win64.manifest') "$guestRoot\root\dist\v0.3.4\bred4-win64.manifest"
    Send-File (Join-Path $Work 'root\dist\v0.3.4\bred4-win64.manifest.sig') "$guestRoot\root\good\sig"
    Send-File (Join-Path $Work 'root\dist\v0.3.4\bred4-0.3.4-windows-x64.exe') "$guestRoot\root\good\exe"
    Send-File (Join-Path $Work 'client-0.3.3.exe') "$guestRoot\base\bred4.exe"
    Send-File (Join-Path $PSScriptRoot 'guest_server.ps1') "$guestRoot\guest_server.ps1"
    Send-File (Join-Path $PSScriptRoot 'stand_driver.ps1') "$guestRoot\stand_driver.ps1"

    Invoke-Guest {
        Copy-Item 'C:\testshare\update_stand\root\good\releases.json' `
            'C:\testshare\update_stand\root\releases.json' -Force
    } | Out-Null
    # The clone's clock can lag the host by hours; the stand certificate would
    # look "not yet valid". Align the guest with the host before TLS starts.
    Invoke-Guest -arg (Get-Date) {
        param($t)
        Set-Date -Date $t | Out-Null
    } | Out-Null

    Invoke-Guest {
        $a = New-ScheduledTaskAction -Execute 'cmd.exe' -Argument (
            '/c powershell -NoProfile -ExecutionPolicy Bypass ' +
            '-File C:\testshare\update_stand\guest_server.ps1 ' +
            '-PfxPassword standtest > C:\testshare\update_stand\server.out 2>&1')
        $p = New-ScheduledTaskPrincipal -UserId 'ciadmin' `
            -LogonType Interactive -RunLevel Highest
        Register-ScheduledTask -TaskName 'upd-stand-server' -Action $a `
            -Principal $p -Force | Out-Null
        Start-ScheduledTask 'upd-stand-server'
    } | Out-Null

    $ready = $false
    for ($i = 0; $i -lt 40; $i++) {
        $listening = Invoke-Guest {
            [bool](Get-NetTCPConnection -LocalPort 8443 -State Listen `
                -ErrorAction SilentlyContinue)
        }
        if ($listening) { $ready = $true; break }
        Start-Sleep -Milliseconds 500
    }
    "server_ready=$ready"
    if (-not $ready) { throw 'stand server did not become ready' }

    $scenarios = @(
        @{ Name = 'uac-approve'; Dir = 'C:\Program Files\Bred4'; Variant = 'good'; Keys = 'Alt+Y;Alt+Y;Alt+Y;Alt+Y;Alt+Y' },
        @{ Name = 'uac-cancel'; Dir = 'C:\Program Files\Bred4'; Variant = 'good'; Keys = 'Esc;Esc' },
        @{ Name = 'badhash'; Dir = "$guestRoot\client"; Variant = 'badhash'; Keys = '' },
        @{ Name = 'missing-exe'; Dir = "$guestRoot\client"; Variant = 'missing-exe'; Keys = '' },
        @{ Name = 'downgrade'; Dir = "$guestRoot\client"; Variant = 'downgrade'; Keys = '' }
    )
    foreach ($sc in $scenarios) {
        if ($Only.Count -gt 0 -and ($Only -notcontains $sc.Name)) { continue }
        Run-Scenario $sc.Name $sc.Dir $sc.Variant $sc.Keys
    }
} finally {
    Invoke-Guest {
        Stop-ScheduledTask 'upd-stand-server' -ErrorAction SilentlyContinue
        Stop-Process -Name bred4 -Force -ErrorAction SilentlyContinue
    } -ErrorAction SilentlyContinue | Out-Null
    Remove-PSSession $s -ErrorAction SilentlyContinue
}
