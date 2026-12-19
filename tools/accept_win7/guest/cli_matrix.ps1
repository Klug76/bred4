# CLI XPS matrix for the Win7 acceptance (interactive task, guest-side).
# Dot-sources ui.ps1 (not needed for CLI) and printer.ps1.
$ErrorActionPreference = 'Stop'
. 'C:\testlab\apps\printer.ps1'

$printer = 'Microsoft XPS Document Writer'
$exe = 'C:\testlab\apps\bred4.exe'
$files = 'C:\testlab\files'
$outDir = 'C:\testlab\results\cli'
if (Test-Path -LiteralPath $outDir) { Remove-Item -LiteralPath $outDir -Recurse -Force }
New-Item -ItemType Directory -Path $outDir -Force | Out-Null
$logPath = 'C:\testlab\apps\bred4_dbg.log'
Remove-Item -LiteralPath $logPath -Force -ErrorAction SilentlyContinue

$backend = ''
$cfgPath = 'C:\testlab\files\driver.cfg'
if (Test-Path -LiteralPath $cfgPath) {
    foreach ($line in Get-Content -LiteralPath $cfgPath) {
        if ($line -match '^\s*backend=(.*)$') { $backend = $Matches[1].Trim() }
    }
}

$orig = [W7Print]::GetDefaults($printer)
$results = New-Object System.Collections.ArrayList

function Quote([string]$s) { return '"' + $s + '"' }

function Set-Defaults([string]$paper, [string]$orientation, [int]$copies, [string]$color) {
    $p = 0
    switch ($paper) { 'A4' { $p = 9 } 'Letter' { $p = 1 } }
    $o = 0
    switch ($orientation) { 'portrait' { $o = 1 } 'landscape' { $o = 2 } }
    $c = 0
    switch ($color) { 'mono' { $c = 1 } 'color' { $c = 2 } }
    $rc = [W7Print]::SetDefaults($printer, [int16]$p, [int16]$o,
                                 [int16]$copies, [int16]$c)
    if ($rc) { throw "SetDefaults($paper,$orientation,$copies,$color): $rc" }
}

function Run-Case([string]$name, [string]$file, [string[]]$extra) {
    $out = Join-Path $outDir ($name + '.xps')
    $stdout = Join-Path $outDir ($name + '.stdout.txt')
    $stderr = Join-Path $outDir ($name + '.stderr.txt')
    $args = @('--print', (Quote (Join-Path $files $file)),
              '--printer', (Quote $printer), '--out', (Quote $out)) + $extra
    $argLine = $args -join ' '
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $psi.Arguments = $argLine
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.EnvironmentVariables['BRED4_LOG'] = 'info'
    $psi.EnvironmentVariables['BRED4_LOG_FILE'] = $logPath
    if ($backend) { $psi.EnvironmentVariables['BRED4_PRINT_BACKEND'] = $backend }
    $p = New-Object System.Diagnostics.Process
    $p.StartInfo = $psi
    $sw = [Diagnostics.Stopwatch]::StartNew()
    [void]$p.Start()
    $outTask = $p.StandardOutput.ReadToEndAsync()
    $errTask = $p.StandardError.ReadToEndAsync()
    $exited = $p.WaitForExit(120000)
    if (-not $exited) { try { $p.Kill() } catch { } }
    $sw.Stop()
    $so = if ($outTask.Wait(2000)) { $outTask.Result } else { '' }
    $se = if ($errTask.Wait(2000)) { $errTask.Result } else { '' }
    Set-Content -LiteralPath $stdout -Value $so -Encoding UTF8
    Set-Content -LiteralPath $stderr -Value $se -Encoding UTF8
    $code = if ($exited) { $p.ExitCode } else { -1 }
    $size = 0
    if (Test-Path -LiteralPath $out) { $size = (Get-Item -LiteralPath $out).Length }
    $results.Add([pscustomobject]@{
        name = $name; exit = $code;
        ms = [math]::Round($sw.Elapsed.TotalMilliseconds);
        bytes = $size; exists = (Test-Path -LiteralPath $out);
        args = $argLine
    }) | Out-Null
}

try {
    Set-Defaults 'A4' 'portrait' 1 'color'
    Run-Case 'a4' 'plain3.txt' @()
    Run-Case 'a4_range23' 'plain3.txt' @('--pages', '2-3')
    Run-Case 'a4_nonumbers' 'plain3.txt' @('--no-page-numbers')
    Run-Case 'a4_margins0' 'plain3.txt' @('--margin-x-mm', '0', '--margin-y-mm', '0')
    Run-Case 'syntax_color' 'syntax.c' @('--syntax-colors')
    Run-Case 'syntax_mono' 'syntax.c' @('--no-syntax-colors')
    Run-Case 'emoji' 'emoji.txt' @()
    Run-Case 'diacritics' 'diacritics.txt' @()
    Run-Case 'mono' 'mono.txt' @()

    Set-Defaults 'Letter' 'portrait' 1 'color'
    Run-Case 'letter' 'plain3.txt' @()

    Set-Defaults 'A4' 'landscape' 1 'color'
    Run-Case 'landscape' 'plain3.txt' @()

    Set-Defaults 'A4' 'portrait' 2 'color'
    Run-Case 'copies2' 'plain3.txt' @()

    Set-Defaults 'A4' 'portrait' 1 'mono'
    Run-Case 'a4_toner_mono' 'plain3.txt' @()
    Run-Case 'syntax_color_on_mono_default' 'syntax.c' @('--syntax-colors')
} finally {
    [void][W7Print]::SetDefaults($printer, [int16]$orig[0], [int16]$orig[1],
                                 [int16]$orig[2], [int16]$orig[3])
    if (Test-Path -LiteralPath $logPath) {
        Copy-Item -LiteralPath $logPath -Destination (Join-Path $outDir 'bred4_dbg.log') -Force
    }
}

$summary = [ordered]@{
    at = (Get-Date).ToString('o')
    printer = $printer
    original = [pscustomobject]@{ paper = $orig[0]; orientation = $orig[1]; copies = $orig[2]; color = $orig[3] }
    cases = $results
}
$summary | ConvertTo-Json -Depth 6 |
    Set-Content (Join-Path $outDir 'cli_result.json') -Encoding UTF8
'CLI_MATRIX_DONE'
