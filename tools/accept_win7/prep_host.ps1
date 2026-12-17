#Requires -Version 5.1
<#
Elevated one-time host prep for the Win7 acceptance lab:
starts the host WinRM service (client side of the bridge), keeps the guest
IP in TrustedHosts, and checks the lab switch and the frozen golden.
#>
param(
    [string]$LabSwitch = 'Win7Lab',
    [string]$GuestIp = '192.168.88.2',
    [string]$GoldenVm = 'golden-win7-sp1-x64',
    [string]$GoldenVhd = 'C:\HyperV\Win7\base\win7-sp1-x64\golden.vhdx',
    [string]$ResultPath = 'C:\HyperV\Win7\projects\bred4print\prep_host.json'
)
$ErrorActionPreference = 'Stop'
$ts = (Get-Date).ToString('s')
New-Item -ItemType Directory -Path (Split-Path -Parent $ResultPath) -Force | Out-Null

function Save-Result([hashtable]$h) {
    $h['at'] = $ts
    $h | ConvertTo-Json -Depth 4 | Set-Content -Path $ResultPath -Encoding UTF8
}

try {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($id)
    if (-not $principal.IsInRole(
            [Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'prep_host requires an elevated shell (Start-Process -Verb RunAs)'
    }

    $svc = Get-Service -Name WinRM -ErrorAction Stop
    if ($svc.StartType -ne 'Automatic') {
        Set-Service -Name WinRM -StartupType Automatic
    }
    if ((Get-Service -Name WinRM).Status -ne 'Running') {
        Start-Service -Name WinRM
    }
    Start-Sleep -Milliseconds 500
    $svc = Get-Service -Name WinRM

    $cur = ''
    try {
        $cur = (Get-Item 'WSMan:\localhost\Client\TrustedHosts').Value
    } catch {
    }
    $items = @()
    if ($cur) {
        $items = $cur -split ',' | ForEach-Object { $_.Trim() } |
            Where-Object { $_ }
    }
    if ($items -notcontains $GuestIp) {
        if ($cur) {
            Set-Item 'WSMan:\localhost\Client\TrustedHosts' -Value $GuestIp `
                -Concatenate
        } else {
            Set-Item 'WSMan:\localhost\Client\TrustedHosts' -Value $GuestIp
        }
    }
    $trusted = (Get-Item 'WSMan:\localhost\Client\TrustedHosts').Value

    $labIp = ''
    try {
        $labIp = Get-NetIPAddress -InterfaceAlias "vEthernet ($LabSwitch)" `
            -AddressFamily IPv4 -ErrorAction Stop |
            Select-Object -First 1 -ExpandProperty IPAddress
    } catch {
    }

    $g = Get-VM -Name $GoldenVm -ErrorAction SilentlyContinue
    $goldenState = if ($g) { [string]$g.State } else { 'Missing' }
    $goldenRo = $false
    if (Test-Path $GoldenVhd) {
        $goldenRo = [bool](Get-Item $GoldenVhd).IsReadOnly
    }

    $trustedOk = ($trusted -split ',' | ForEach-Object { $_.Trim() }) `
        -contains $GuestIp
    $ok = ($svc.Status -eq 'Running') -and $trustedOk `
        -and ($labIp -eq '192.168.88.1') -and ($goldenState -eq 'Off') `
        -and $goldenRo

    Save-Result @{
        ok = $ok
        winrmStatus = [string]$svc.Status
        winrmStartType = [string]$svc.StartType
        trustedHosts = $trusted
        labIp = $labIp
        goldenState = $goldenState
        goldenReadOnly = $goldenRo
    }
    "PREP_HOST_OK=$ok"
    if (-not $ok) { exit 1 }
    exit 0
} catch {
    Save-Result @{ ok = $false; error = $_.Exception.Message }
    "PREP_HOST_ERROR: $($_.Exception.Message)"
    exit 1
}
