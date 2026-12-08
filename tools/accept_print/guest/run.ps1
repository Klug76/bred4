# bred4 manual print acceptance - guest driver (Windows Sandbox).
# ASCII only: the sandbox PowerShell 5.1 reads a BOM-less file as ANSI.
$ErrorActionPreference = 'Stop'

$stage = $PSScriptRoot
$out = 'C:\out'
$exe = Join-Path $stage 'bred4.exe'
$docs = Join-Path $stage 'docs'
$logs = Join-Path $out 'logs'
$pdfs = Join-Path $out 'pdf'
$settings = Join-Path $out 'settings'
$recovery = Join-Path $out 'recovery'
$runLog = Join-Path $out 'run.log'

New-Item -ItemType Directory -Force -Path $logs, $pdfs, $settings, $recovery |
    Out-Null

function W([string]$text) {
    Add-Content -Path $runLog -Encoding UTF8 -Value (
        '{0:HH:mm:ss} {1}' -f (Get-Date), $text)
}

function Get-PdfPrinter {
    $printers = @(Get-CimInstance Win32_Printer -ErrorAction SilentlyContinue)
    $pdf = $printers | Where-Object { $_.Name -match 'PDF' } |
        Select-Object -First 1
    if ($pdf) { return $pdf.Name }
    return $null
}

function List-Printers {
    $names = @(Get-CimInstance Win32_Printer -ErrorAction SilentlyContinue |
        ForEach-Object { $_.Name })
    if ($names.Count -eq 0) {
        Write-Host 'No printers are installed in the sandbox.'
    } else {
        Write-Host 'Printers:'
        $names | ForEach-Object { Write-Host ('  ' + $_) }
    }
}

function Set-PrintEnv([string]$backend) {
    $env:BRED4_SETTINGS_DIR = $settings
    $env:BRED4_RECOVERY_DIR = $recovery
    if ($backend) {
        $env:BRED4_PRINT_BACKEND = $backend
    } else {
        Remove-Item Env:BRED4_PRINT_BACKEND -ErrorAction SilentlyContinue
    }
}

function Collect([string]$name) {
    $stamp = Get-Date -Format 'HHmmss'
    $log = Join-Path $stage 'bred4_dbg.log'
    if (Test-Path $log) {
        $dst = Join-Path $logs ('{0}-{1}.log' -f $name, $stamp)
        Copy-Item $log $dst -Force
        Remove-Item $log -Force
        W ('log ' + $dst)
    } else {
        W ('no bred4_dbg.log after ' + $name)
    }
    $old = Join-Path $stage 'bred4_dbg.old'
    if (Test-Path $old) { Remove-Item $old -Force }
}

function Launch-Gui([string]$doc, [string]$backend, [string]$name) {
    if (-not (Test-Path $doc)) {
        Write-Host ('Missing document: ' + $doc)
        return
    }
    Set-PrintEnv $backend
    W ('launch {0} doc={1} backend={2}' -f $name, $doc, $backend)
    $p = Start-Process -FilePath $exe -ArgumentList @($doc) `
        -WorkingDirectory $stage -PassThru -Wait
    W ('exit {0}' -f $p.ExitCode)
    Collect $name
}

function Run-Cli([string]$backend, [string]$name, [string]$pdfName) {
    $printer = Get-PdfPrinter
    if (-not $printer) {
        Write-Host 'No PDF printer; install/keep Microsoft Print to PDF.'
        W 'cli skipped: no PDF printer'
        return
    }
    $doc = Join-Path $docs 'accept.md'
    $pdf = Join-Path $pdfs $pdfName
    Set-PrintEnv $backend
    $cliArgs = @('--print', $doc, '--printer', ('"' + $printer + '"'),
                 '--out', $pdf)
    W ('cli {0} printer={1} out={2}' -f $name, $printer, $pdf)
    $p = Start-Process -FilePath $exe -ArgumentList $cliArgs `
        -WorkingDirectory $stage -PassThru -Wait
    $size = 0
    if (Test-Path $pdf) { $size = (Get-Item $pdf).Length }
    W ('cli exit {0} pdf bytes {1}' -f $p.ExitCode, $size)
    if ($p.ExitCode -ne 0 -or $size -le 0) {
        Write-Host ('CLI check failed: exit {0}, pdf bytes {1}' -f
            $p.ExitCode, $size)
    } else {
        Write-Host ('CLI ok: ' + $pdf)
    }
    Collect $name
}

function New-Heavy {
    $mb = 200
    $mbFile = Join-Path $stage 'heavy_mb.txt'
    if (Test-Path $mbFile) {
        $parsed = 0
        if ([int]::TryParse((Get-Content $mbFile -Raw).Trim(), [ref]$parsed)) {
            if ($parsed -gt 0) { $mb = $parsed }
        }
    }
    $path = Join-Path $docs 'heavy.txt'
    if (Test-Path $path) {
        $have = [int]((Get-Item $path).Length / 1MB)
        if ($have -ge ($mb - 8)) { return $path }
    }
    Write-Host ("Creating {0} MB document..." -f $mb)
    W ("heavy create {0} MB" -f $mb)
    $sb = New-Object System.Text.StringBuilder
    for ($i = 0; $i -lt 300; $i++) {
        [void]$sb.Append(('{0:D6} ' -f $i) + ('x' * 190) + "`r`n")
    }
    $chunk = $sb.ToString()
    $target = [int64]$mb * 1MB
    $sw = New-Object System.IO.StreamWriter($path, $false,
        (New-Object System.Text.UTF8Encoding($false)))
    $written = [int64]0
    while ($written -lt $target) {
        $sw.Write($chunk)
        $written += $chunk.Length
    }
    $sw.Close()
    W ('heavy bytes ' + (Get-Item $path).Length)
    return $path
}

function Finish {
    W 'finish'
    $checklist = Join-Path $stage 'checklist.md'
    if (Test-Path $checklist) {
        Copy-Item $checklist (Join-Path $out 'checklist.md') -Force
    }
    $printer = Get-PdfPrinter
    $pdfCount = @(Get-ChildItem $pdfs -File -ErrorAction SilentlyContinue).Count
    $lines = @(
        'done',
        ('when=' + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss')),
        ('pdf-printer=' + $printer),
        ('pdf-files=' + $pdfCount),
        ('logs=' + @(Get-ChildItem $logs -File).Count)
    )
    Set-Content -Path (Join-Path $out 'result.txt') -Value $lines -Encoding ASCII
    W 'result.txt written'
    Write-Host ''
    Write-Host ('Artifacts: ' + $out)
    Write-Host 'You can close the sandbox window now.'
}

$done = $false
while (-not $done) {
    Clear-Host
    $printer = Get-PdfPrinter
    if ($printer) {
        Write-Host ('bred4 print acceptance  [printer: {0}]' -f $printer)
    } else {
        Write-Host 'bred4 print acceptance  [NO PDF PRINTER]'
    }
    Write-Host ''
    Write-Host '  1  WinRT flyout, mixed document (S3/S6)'
    Write-Host '  2  GDI window, mixed document (S1/S4/S6)'
    Write-Host '  3  WinRT flyout, 9000-line document (100+ pages)'
    Write-Host '  4  GDI window, 9000-line document'
    Write-Host '  5  WinRT flyout, mixed EOL document (F5)'
    Write-Host '  6  CLI direct, WinRT backend -> out\pdf'
    Write-Host '  7  CLI direct, GDI backend -> out\pdf'
    Write-Host '  8  WinRT flyout, minified mega-line'
    Write-Host '  9  Heavy document (F5), WinRT flyout'
    Write-Host '  L  List printers'
    Write-Host '  K  Open checklist.md'
    Write-Host '  O  Open output folder'
    Write-Host '  C  Clear settings/recovery'
    Write-Host '  F  Finish (collect artifacts, write result.txt)'
    Write-Host '  Q  Quit without result.txt'
    Write-Host ''
    $choice = (Read-Host 'Choice').ToUpper()
    switch ($choice) {
        '1' { Launch-Gui (Join-Path $docs 'accept.md') $null 'winrt-mixed' }
        '2' { Launch-Gui (Join-Path $docs 'accept.md') 'gdi' 'gdi-mixed' }
        '3' { Launch-Gui (Join-Path $docs 'long.txt') $null 'winrt-long' }
        '4' { Launch-Gui (Join-Path $docs 'long.txt') 'gdi' 'gdi-long' }
        '5' { Launch-Gui (Join-Path $docs 'mixed-eol.txt') $null 'winrt-eol' }
        '6' { Run-Cli $null 'cli-winrt' 'direct-winrt.pdf' }
        '7' { Run-Cli 'gdi' 'cli-gdi' 'direct-gdi.pdf' }
        '8' { Launch-Gui (Join-Path $docs 'minified.js') $null 'winrt-minified' }
        '9' {
            $heavy = New-Heavy
            Launch-Gui $heavy $null 'winrt-heavy'
        }
        'L' { List-Printers; Read-Host 'Enter' | Out-Null }
        'K' { Start-Process -FilePath notepad.exe -ArgumentList (Join-Path $stage 'checklist.md') }
        'O' { Start-Process -FilePath explorer.exe -ArgumentList $out }
        'C' {
            Remove-Item (Join-Path $settings '*') -Recurse -Force -ErrorAction SilentlyContinue
            Remove-Item (Join-Path $recovery '*') -Recurse -Force -ErrorAction SilentlyContinue
            W 'settings/recovery cleared'
            Write-Host 'Settings and recovery cleared.'
            Start-Sleep -Seconds 1
        }
        'F' { Finish; $done = $true }
        'Q' { $done = $true }
        default { }
    }
}
