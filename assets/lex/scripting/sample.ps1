# Bred4 visual sample for the PowerShell grammar.
[CmdletBinding()]
param(
    [string]$Name = "demo",
    [int]$Count = 3,
    [switch]$Verbose
)

function Get-SampleValue {
    param([int]$Index)
    return [math]::Pow($Index, 2)
}

$items = 1..$Count | ForEach-Object { Get-SampleValue -Index $_ }
$map = @{ Name = $Name; Values = $items; Enabled = $true }

if ($Verbose) {
    Write-Verbose "map: $($map.Name)"
} else {
    Write-Output ($items -join ", ")
}

$here = @"
Name: $Name
Count: $Count
"@

Write-Host $here
