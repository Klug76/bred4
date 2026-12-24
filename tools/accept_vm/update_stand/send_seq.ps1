param(
    [Parameter(Mandatory = $true)][string]$Vm,
    [Parameter(Mandatory = $true)][string[]]$Sequence
)
$ErrorActionPreference = 'Stop'
$vmObj = Get-VM -Name $Vm
$kb = Get-CimInstance -Namespace root\virtualization\v2 -ClassName Msvm_Keyboard |
    Where-Object { [string]$_.SystemName -eq [string]$vmObj.Id }
if (-not $kb) { throw "Msvm_Keyboard for $Vm not found" }

function Vk([string]$name)
{
    switch ($name) {
        'Alt' { return 0x12 }
        'Enter' { return 0x0D }
        'Esc' { return 0x1B }
        'Tab' { return 0x09 }
        'H' { return 0x48 }
        'U' { return 0x55 }
        'Y' { return 0x59 }
        'N' { return 0x4E }
        'Space' { return 0x20 }
        default { throw "unknown key $name" }
    }
}
function Down([int]$vk)
{
    $r = Invoke-CimMethod -InputObject $kb -MethodName PressKey -Arguments @{ keyCode = [uint32]$vk }
    if ($r.ReturnValue -ne 0) { throw "press $vk failed: $($r.ReturnValue)" }
    Start-Sleep -Milliseconds 90
}
function Up([int]$vk)
{
    $r = Invoke-CimMethod -InputObject $kb -MethodName ReleaseKey -Arguments @{ keyCode = [uint32]$vk }
    if ($r.ReturnValue -ne 0) { throw "release $vk failed: $($r.ReturnValue)" }
    Start-Sleep -Milliseconds 90
}

foreach ($item in $Sequence) {
    $parts = $item.Split('+')
    $held = @()
    foreach ($p in $parts) { Down (Vk $p); $held += (Vk $p) }
    for ($i = $held.Count - 1; $i -ge 0; $i--) { Up $held[$i] }
    "sent $item"
    Start-Sleep -Milliseconds 250
}
