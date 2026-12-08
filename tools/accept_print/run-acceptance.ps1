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
    [switch]$KeepOut
)

$ErrorActionPreference = 'Stop'

$here = $PSScriptRoot
$root = Split-Path (Split-Path $here -Parent) -Parent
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

if (-not $KeepOut) {
    Remove-Item $out -Recurse -Force -ErrorAction SilentlyContinue
}
Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $stage, (Join-Path $stage 'docs'), `
    (Join-Path $out 'logs'), (Join-Path $out 'pdf'), `
    (Join-Path $out 'settings'), (Join-Path $out 'recovery') | Out-Null

Copy-Item $exe (Join-Path $stage 'bred4.exe')
Get-ChildItem (Split-Path $exe -Parent) -Filter '*.dll' -File `
    -ErrorAction SilentlyContinue | Copy-Item -Destination $stage
Copy-Item (Join-Path $here 'guest\run.ps1') $stage
Copy-Item (Join-Path $here 'guest\checklist.md') $stage
Set-Content (Join-Path $stage 'config.txt') `
    ("config={0}`nbuilt={1}" -f $Config, (Get-Item $exe).LastWriteTime) `
    -Encoding ASCII
Set-Content (Join-Path $stage 'heavy_mb.txt') $HeavyMB -Encoding ASCII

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
$cfg = @"
<?xml version="1.0" encoding="utf-8"?>
<Configuration>
  <MemoryInMB>$MemoryMB</MemoryInMB>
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
    <Command>powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\stage\run.ps1</Command>
  </LogonCommand>
</Configuration>
"@
[System.IO.File]::WriteAllText($wsb, $cfg,
    (New-Object System.Text.UTF8Encoding($false)))

Write-Host "Config : $Config ($exe)"
Write-Host "Stage  : $stage"
Write-Host "Out    : $out"
Write-Host "WSB    : $wsb"
if ($PrepareOnly) {
    Write-Host ''
    Write-Host 'PrepareOnly: launch manually with:'
    Write-Host ('  "{0}" "{1}"' -f $sandbox, $wsb)
    exit 0
}

Start-Process -FilePath $sandbox -ArgumentList ('"' + $wsb + '"')
Write-Host 'Sandbox launched. Follow the guest menu; press F there to finish.'

$result = Join-Path $out 'result.txt'
$deadline = (Get-Date).AddMinutes($TimeoutMin)
while (-not (Test-Path $result)) {
    if ((Get-Date) -gt $deadline) {
        Write-Warning "No result.txt after $TimeoutMin min. The sandbox is still open; close it manually."
        exit 2
    }
    Start-Sleep -Seconds 2
}

Write-Host ''
Write-Host '-- result.txt --'
Get-Content $result
Write-Host ''
Write-Host '-- artifacts --'
Get-ChildItem $out -Recurse -File |
    ForEach-Object { Write-Host ("{0}  {1} bytes" -f $_.FullName, $_.Length) }
Write-Host ''
Write-Host 'Close the sandbox window when you are done inspecting it.'
