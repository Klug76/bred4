# Shared state, WinRM bridge and file transfer for the Win7 acceptance stand.
# Dot-source from the other scripts in this directory.

$script:Win7GuestIp = '192.168.88.2'
$script:Win7VmUser = 'ciadmin'
$script:Win7VmPass = 'C1-Testing-VM'
$script:Win7Root = 'C:\HyperV\Win7'
$script:Win7GoldenVm = 'golden-win7-sp1-x64'
$script:Win7GoldenVhd = 'C:\HyperV\Win7\base\win7-sp1-x64\golden.vhdx'
$script:Win7Project = 'C:\HyperV\Win7\projects\bred4print'
$script:Win7StatePath = Join-Path $script:Win7Project 'vm-state.json'
$script:Win7LockPath = Join-Path $script:Win7Project 'accept.lock'
$script:Win7ResultsRoot = Join-Path $script:Win7Project 'results'

function Get-Win7Credential {
    return New-Object System.Management.Automation.PSCredential(
        $script:Win7VmUser,
        (ConvertTo-SecureString $script:Win7VmPass -AsPlainText -Force))
}

function Invoke-Win7Command {
    param(
        [Parameter(Mandatory = $true)][scriptblock]$ScriptBlock,
        [object[]]$ArgumentList = @()
    )
    $cred = Get-Win7Credential
    return Invoke-Command -ComputerName $script:Win7GuestIp -Credential $cred `
        -Authentication Negotiate -ScriptBlock $ScriptBlock `
        -ArgumentList $ArgumentList -ErrorAction Stop
}

function New-Win7Session {
    $cred = Get-Win7Credential
    return New-PSSession -ComputerName $script:Win7GuestIp -Credential $cred `
        -Authentication Negotiate
}

function Test-Win7Port {
    param([int]$Port = 5985, [int]$TimeoutMs = 1500)
    $c = $null
    try {
        $c = New-Object System.Net.Sockets.TcpClient
        $ar = $c.BeginConnect($script:Win7GuestIp, $Port, $null, $null)
        if ($ar.AsyncWaitHandle.WaitOne($TimeoutMs, $false) -and $c.Connected) {
            $c.EndConnect($ar)
            $c.Close()
            return $true
        }
    } catch {
    } finally {
        if ($c) { $c.Close() }
    }
    return $false
}

function Wait-Win7Ready {
    param([int]$TimeoutSec = 300, [int]$PollMs = 2000)
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $portAt = $null
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        if (Test-Win7Port) { $portAt = $sw.Elapsed.TotalSeconds; break }
        Start-Sleep -Milliseconds $PollMs
    }
    if ($null -eq $portAt) {
        throw "Win7 WinRM port 5985 is not reachable within $TimeoutSec s"
    }
    $sessionAt = $null
    $info = $null
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        try {
            $info = Invoke-Win7Command -ScriptBlock {
                $qa = & qwinsta.exe 2>$null
                $console = [bool]($qa | Select-String `
                    -Pattern '\s*console\s+ciadmin\s+\d+\s+Active' -Quiet)
                $ex = Get-Process explorer -ErrorAction SilentlyContinue |
                    Select-Object -First 1
                [pscustomobject]@{
                    console = $console
                    explorerSession = $(if ($ex) { [int]$ex.SessionId } else { -1 })
                    ps = $PSVersionTable.PSVersion.ToString()
                    qwinsta = ($qa -join ' | ')
                }
            }
            if ($info.console -and $info.explorerSession -eq 1) {
                $sessionAt = $sw.Elapsed.TotalSeconds
                break
            }
        } catch {
        }
        Start-Sleep -Milliseconds $PollMs
    }
    if ($null -eq $sessionAt) {
        throw "Win7 interactive session (console ciadmin Active) not ready within $TimeoutSec s"
    }
    return [pscustomobject]@{
        portReadySec = [math]::Round($portAt, 1)
        consoleReadySec = [math]::Round($sessionAt, 1)
        ps = $info.ps
        qwinsta = $info.qwinsta
    }
}

function Send-Win7File {
    param(
        [Parameter(Mandatory = $true)][string]$LocalPath,
        [Parameter(Mandatory = $true)][string]$RemotePath,
        [int]$ChunkBytes = 131072
    )
    if (-not (Test-Path -LiteralPath $LocalPath)) {
        throw "local file missing: $LocalPath"
    }
    $bytes = [IO.File]::ReadAllBytes($LocalPath)
    $total = $bytes.Length
    $sha = (Get-FileHash -LiteralPath $LocalPath -Algorithm SHA256).Hash
    $session = New-Win7Session
    try {
        $parent = Split-Path -Parent $RemotePath
        Invoke-Command -Session $session -ScriptBlock {
            param($d) New-Item -ItemType Directory -Path $d -Force | Out-Null
        } -ArgumentList $parent | Out-Null
        if ($total -eq 0) {
            Invoke-Command -Session $session -ScriptBlock {
                param($p) [IO.File]::WriteAllBytes($p, [byte[]]@())
            } -ArgumentList $RemotePath | Out-Null
        } else {
            $offset = 0
            $first = $true
            while ($offset -lt $total) {
                $len = [Math]::Min($ChunkBytes, $total - $offset)
                $chunk = New-Object byte[] $len
                [Array]::Copy($bytes, $offset, $chunk, 0, $len)
                $b64 = [Convert]::ToBase64String($chunk)
                Invoke-Command -Session $session -ScriptBlock {
                    param($path, $b64, $first)
                    $data = [Convert]::FromBase64String($b64)
                    if ($first) {
                        [IO.File]::WriteAllBytes($path, $data)
                    } else {
                        $fs = [IO.File]::Open($path, [IO.FileMode]::Append,
                                             [IO.FileAccess]::Write)
                        try { $fs.Write($data, 0, $data.Length) }
                        finally { $fs.Close() }
                    }
                } -ArgumentList $RemotePath, $b64, $first | Out-Null
                $offset += $len
                $first = $false
            }
        }
        $remote = Invoke-Command -Session $session -ScriptBlock {
            param($p)
            [pscustomobject]@{
                len = (Get-Item -LiteralPath $p).Length
                sha = (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash
            }
        } -ArgumentList $RemotePath
        if ($remote.len -ne $total) {
            throw "upload size mismatch: local=$total remote=$($remote.len)"
        }
        if ($remote.sha -ne $sha) {
            throw "upload sha256 mismatch: local=$sha remote=$($remote.sha)"
        }
        return [pscustomobject]@{ path = $RemotePath; bytes = $total;
                                  sha256 = $sha }
    } finally {
        Remove-PSSession $session -ErrorAction SilentlyContinue
    }
}

function Receive-Win7File {
    param(
        [Parameter(Mandatory = $true)][string]$RemotePath,
        [Parameter(Mandatory = $true)][string]$LocalPath,
        [int]$ChunkBytes = 131072
    )
    $session = New-Win7Session
    try {
        $meta = Invoke-Command -Session $session -ScriptBlock {
            param($p)
            if (Test-Path -LiteralPath $p) {
                [pscustomobject]@{
                    len = (Get-Item -LiteralPath $p).Length
                    sha = (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash
                }
            } else { $null }
        } -ArgumentList $RemotePath
        if ($null -eq $meta) { throw "remote file missing: $RemotePath" }
        New-Item -ItemType Directory -Path (Split-Path -Parent $LocalPath) `
            -Force | Out-Null
        if (Test-Path -LiteralPath $LocalPath) {
            Remove-Item -LiteralPath $LocalPath -Force
        }
        if ($meta.len -eq 0) {
            [IO.File]::WriteAllBytes($LocalPath, [byte[]]@())
        }
        $offset = 0
        while ($offset -lt $meta.len) {
            $b64 = Invoke-Command -Session $session -ScriptBlock {
                param($p, $off, $cnt)
                $fs = [IO.File]::OpenRead($p)
                try {
                    [void]$fs.Seek($off, [IO.SeekOrigin]::Begin)
                    $buf = New-Object byte[] $cnt
                    $read = $fs.Read($buf, 0, $cnt)
                    if ($read -le 0) { return '' }
                    if ($read -lt $cnt) { $buf = $buf[0..($read - 1)] }
                    return [Convert]::ToBase64String($buf)
                } finally { $fs.Close() }
            } -ArgumentList $RemotePath, $offset, $ChunkBytes
            if (-not $b64) { throw "empty download chunk at offset $offset" }
            $bytes = [Convert]::FromBase64String($b64)
            $out = [IO.File]::Open($LocalPath, [IO.FileMode]::Append,
                                   [IO.FileAccess]::Write)
            try { $out.Write($bytes, 0, $bytes.Length) }
            finally { $out.Close() }
            $offset += $bytes.Length
        }
        $localSha = (Get-FileHash -LiteralPath $LocalPath `
            -Algorithm SHA256).Hash
        if ($localSha -ne $meta.sha) {
            throw "download sha256 mismatch: remote=$($meta.sha) local=$localSha"
        }
        return [pscustomobject]@{ path = $LocalPath; bytes = $meta.len;
                                  sha256 = $localSha }
    } finally {
        Remove-PSSession $session -ErrorAction SilentlyContinue
    }
}

function Invoke-Win7Interactive {
    param(
        [Parameter(Mandatory = $true)][string]$RemoteScript,
        [Parameter(Mandatory = $true)][string]$RunId,
        [int]$TimeoutMin = 15,
        [string]$TaskName = 'W7_Accept'
    )
    $session = New-Win7Session
    try {
        $remoteDir = "C:\testlab\results\_tasks\$RunId"
        $exitFile = "$remoteDir\task.exit"
        $logFile = "$remoteDir\task.log"
        $vbsPath = 'C:\testlab\run_task.vbs'
        $start = Invoke-Command -Session $session -ScriptBlock {
            param($RemoteScript, $RunId, $TaskName, $vbsPath, $exitFile, $logFile)
            New-Item -ItemType Directory -Path "C:\testlab\results\_tasks\$RunId" `
                -Force | Out-Null
            Remove-Item -LiteralPath $exitFile -Force `
                -ErrorAction SilentlyContinue
            $lines = @(
                'Set sh = CreateObject("WScript.Shell")',
                'q = Chr(34)',
                ('cmd = "cmd.exe /c powershell.exe -NoProfile ' +
                 '-ExecutionPolicy Bypass -File " & q & "' + $RemoteScript +
                 '" & q & " > " & q & "' + $logFile + '" & q & " 2>&1"'),
                'rc = sh.Run(cmd, 0, True)',
                'Set fso = CreateObject("Scripting.FileSystemObject")',
                ('Set f = fso.CreateTextFile("' + $exitFile + '", True)'),
                'f.WriteLine rc',
                'f.Close'
            )
            Set-Content -Path $vbsPath -Value ($lines -join "`r`n") `
                -Encoding ASCII
            $out = @()
            $out += & schtasks.exe /create /TN $TaskName /TR "wscript.exe $vbsPath" `
                /SC ONCE /ST 23:59 /RU 'ciadmin' /RP 'C1-Testing-VM' /IT `
                /RL HIGHEST /F 2>&1 | Out-String
            $out += & schtasks.exe /run /TN $TaskName 2>&1 | Out-String
            return ($out -join "`n")
        } -ArgumentList $RemoteScript, $RunId, $TaskName, $vbsPath, `
            $exitFile, $logFile
        $deadline = (Get-Date).AddMinutes($TimeoutMin)
        $done = $false
        while ((Get-Date) -lt $deadline) {
            Start-Sleep -Milliseconds 2000
            try {
                $done = Invoke-Command -Session $session -ScriptBlock {
                    param($f) Test-Path -LiteralPath $f
                } -ArgumentList $exitFile
                if ($done) { break }
            } catch {
            }
        }
        $result = Invoke-Command -Session $session -ScriptBlock {
            param($TaskName, $vbsPath, $exitFile)
            $rc = $null
            if (Test-Path -LiteralPath $exitFile) {
                $txt = Get-Content -LiteralPath $exitFile -Raw `
                    -ErrorAction SilentlyContinue
                if ($txt -match '(-?\d+)') { $rc = [int]$Matches[1] }
            }
            & schtasks.exe /delete /TN $TaskName /F 2>&1 | Out-Null
            Remove-Item -LiteralPath $vbsPath -Force -ErrorAction SilentlyContinue
            return [pscustomobject]@{ done = (Test-Path -LiteralPath $exitFile);
                                      exit = $rc }
        } -ArgumentList $TaskName, $vbsPath, $exitFile
        if (-not $result.done) {
            throw "interactive task '$TaskName' did not finish within $TimeoutMin min"
        }
        return [pscustomobject]@{ exit = $result.exit; runDir = $remoteDir;
                                  log = $logFile; start = $start }
    } finally {
        Remove-PSSession $session -ErrorAction SilentlyContinue
    }
}

function Write-Win7State {
    param([Parameter(Mandatory = $true)][hashtable]$State)
    $State['updatedAt'] = (Get-Date).ToString('s')
    $State | ConvertTo-Json -Depth 5 |
        Set-Content -Path $script:Win7StatePath -Encoding UTF8
}

function Read-Win7State {
    if (-not (Test-Path -LiteralPath $script:Win7StatePath)) { return $null }
    $obj = Get-Content -LiteralPath $script:Win7StatePath -Raw |
        ConvertFrom-Json
    $h = @{}
    foreach ($p in $obj.PSObject.Properties) { $h[$p.Name] = $p.Value }
    return $h
}
