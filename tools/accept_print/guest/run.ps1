# bred4 manual print acceptance - guest driver (Windows Sandbox).
# ASCII only: the sandbox PowerShell 5.1 reads a BOM-less file as ANSI.
$ErrorActionPreference = 'Stop'

$stage = $PSScriptRoot
$out = 'C:\out'
$exe = Join-Path $stage 'bred4.exe'
$docs = Join-Path $stage 'docs'
$logs = Join-Path $out 'logs'
$pdfs = Join-Path $out 'pdf'
$shots = Join-Path $out 'screens'
$settings = Join-Path $out 'settings'
$recovery = Join-Path $out 'recovery'
$runLog = Join-Path $out 'run.log'

# Early breadcrumbs: they must appear even when a mapped folder or a
# later step fails before run.log exists.
try {
    Set-Content -Path (Join-Path $stage 'guest-start.txt') -Encoding ASCII `
        -Value ('{0:HH:mm:ss} pid={1}' -f (Get-Date), $PID)
} catch { }
try {
    Set-Content -Path (Join-Path $out 'guest-start.txt') -Encoding ASCII `
        -Value ('{0:HH:mm:ss} pid={1}' -f (Get-Date), $PID)
    Start-Transcript -Path (Join-Path $out 'guest-console.log') -Force |
        Out-Null
} catch { }

New-Item -ItemType Directory -Force -Path $logs, $pdfs, $shots, $settings, `
    $recovery | Out-Null

function W([string]$text) {
    Add-Content -Path $runLog -Encoding UTF8 -Value (
        '{0:HH:mm:ss} {1}' -f (Get-Date), $text)
}

function Get-PdfPrinter {
    $printers = @(Get-CimInstance Win32_Printer -ErrorAction SilentlyContinue)
    # Prefer the local PDF printer: the WinRT print UI needs a real local
    # queue, while GDI also accepts the host's redirected printers.
    $pdf = $printers | Where-Object { $_.Name -match 'PDF' } |
        Sort-Object @{ Expression = {
            if ($_.Name -match 'redirected') { 1 } else { 0 } } } |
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

function Initialize-Print {
    $svc = Get-Service Spooler -ErrorAction SilentlyContinue
    if ($svc -and $svc.Status -ne 'Running') {
        try {
            Start-Service Spooler
            W 'spooler started'
        } catch {
            W ('spooler start failed: ' + $_.Exception.Message)
        }
    }
    # The sandbox image may lack the local PDF queue; redirected printers
    # alone are not enough for the WinRT print UI.
    $pdfFeature = 'Printing-PrintToPDFServices-Features'
    try {
        $f = Get-WindowsOptionalFeature -Online -FeatureName $pdfFeature `
            -ErrorAction Stop
        if ($f.State -ne 'Enabled') {
            Enable-WindowsOptionalFeature -Online -FeatureName $pdfFeature `
                -NoRestart -ErrorAction Stop | Out-Null
            W 'pdf feature enabled'
            Restart-Service Spooler -ErrorAction SilentlyContinue
        }
    } catch {
        W ('pdf feature: ' + $_.Exception.Message)
    }
    $localPdf = @(Get-CimInstance Win32_Printer -ErrorAction SilentlyContinue |
        Where-Object {
            $_.Name -match 'PDF' -and $_.Name -notmatch 'redirected'
        })
    if ($localPdf.Count -gt 0) { return }
    try {
        Add-PrinterDriver -Name 'Microsoft Print To PDF' -ErrorAction Stop
        W 'pdf driver added'
    } catch {
        W ('pdf driver: ' + $_.Exception.Message)
    }
    try {
        Add-PrinterPort -Name 'PORTPROMPT:' -ErrorAction Stop
        W 'pdf port added'
    } catch {
        W ('pdf port: ' + $_.Exception.Message)
    }
    try {
        Add-Printer -Name 'Microsoft Print to PDF' `
            -DriverName 'Microsoft Print To PDF' -PortName 'PORTPROMPT:' `
            -ErrorAction Stop
        W 'pdf printer added'
    } catch {
        W ('pdf printer: ' + $_.Exception.Message)
    }
}

function Get-WindowList {
    if (-not ('Bred4WinEnum' -as [type])) {
        Add-Type @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class Bred4WinEnum {
    public delegate bool EnumProc(IntPtr h, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder sb, int n);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder sb, int n);
    public static List<string[]> List() {
        var r = new List<string[]>();
        EnumWindows((h, lp) => {
            if (!IsWindowVisible(h)) return true;
            var c = new StringBuilder(256); GetClassName(h, c, 256);
            var t = new StringBuilder(512); GetWindowText(h, t, 512);
            r.Add(new string[] { h.ToInt64().ToString(), c.ToString(),
                                 t.ToString() });
            return true;
        }, IntPtr.Zero);
        return r;
    }
}
"@
    }
    return [Bred4WinEnum]::List() | ForEach-Object {
        [pscustomobject]@{ Handle = $_[0]; Class = $_[1]; Title = $_[2] }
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
                 '--out', $pdf, '--margin-x-mm', '20', '--margin-y-mm', '15')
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
    $log = Join-Path $stage 'bred4_dbg.log'
    $marginLine = $false
    if (Test-Path $log) {
        $marginLine = Select-String -Path $log -Pattern 'margins x=' -Quiet
    }
    W ('cli margins log={0}' -f $marginLine)
    if (-not $marginLine) { Write-Host 'CLI check: no margins log line' }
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

function Save-Shot([string]$name) {
    Add-Type -AssemblyName System.Windows.Forms
    Add-Type -AssemblyName System.Drawing
    $bounds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $bmp = New-Object System.Drawing.Bitmap($bounds.Width, $bounds.Height)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($bounds.Location, [System.Drawing.Point]::Empty,
        $bounds.Size)
    $path = Join-Path $shots $name
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose()
    $bmp.Dispose()
    W ('shot ' + $path)
}

function Wait-MainWindow($proc, [int]$seconds) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $deadline) {
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { return $true }
        Start-Sleep -Milliseconds 250
    }
    return $false
}

function Invoke-PrintCommand([IntPtr]$hwnd) {
    if (-not ('Bred4MenuCmd' -as [type])) {
        Add-Type @"
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class Bred4MenuCmd {
    [DllImport("user32.dll")] public static extern IntPtr GetMenu(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern IntPtr GetSubMenu(IntPtr hMenu, int nPos);
    [DllImport("user32.dll")] public static extern int GetMenuItemCount(IntPtr hMenu);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)]
    public static extern int GetMenuString(IntPtr hMenu, uint uIDItem,
        StringBuilder lpString, int nMaxCount, uint uFlag);
    [DllImport("user32.dll")] public static extern uint GetMenuItemID(IntPtr hMenu, int nPos);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hWnd,
        uint Msg, IntPtr wParam, IntPtr lParam);
    public static uint FindPrintCommand(IntPtr hwnd) {
        IntPtr menu = GetMenu(hwnd);
        if (menu == IntPtr.Zero) return 0;
        IntPtr file = GetSubMenu(menu, 0);
        if (file == IntPtr.Zero) return 0;
        int n = GetMenuItemCount(file);
        for (int i = 0; i < n; i++) {
            var sb = new StringBuilder(128);
            GetMenuString(file, (uint)i, sb, sb.Capacity, 0x400);
            string text = sb.ToString().Replace("&", "");
            if (text.StartsWith("Print") && !text.Contains("Preview"))
                return GetMenuItemID(file, i);
        }
        return 0;
    }
}
"@
    }
    $id = [Bred4MenuCmd]::FindPrintCommand($hwnd)
    if ($id -eq 0) { return $false }
    return [Bred4MenuCmd]::PostMessage($hwnd, 0x0111, [IntPtr]([int]$id),
        [IntPtr]::Zero)
}

function Invoke-Pass([string]$backend, [string]$label) {
    Set-PrintEnv $backend
    W ('smoke {0} launch' -f $label)
    $p = Start-Process -FilePath $exe `
        -ArgumentList @((Join-Path $docs 'accept.md')) `
        -WorkingDirectory $stage -PassThru
    $shown = Wait-MainWindow $p 20
    W ('smoke {0} window={1}' -f $label, $shown)
    $printUi = $false
    $ws = $null
    if ($shown) {
        try {
            $ws = New-Object -ComObject WScript.Shell
            $hwnd = $p.MainWindowHandle
            $posted = Invoke-PrintCommand $hwnd
            W ('smoke {0} print-cmd={1} hwnd={2}' -f $label, $posted, $hwnd)
            if (-not $posted) {
                [void]$ws.AppActivate($p.Id)
                Start-Sleep -Milliseconds 500
                $ws.SendKeys('^p')
            }
            $deadline = (Get-Date).AddSeconds(10)
            $wins = @()
            while ((Get-Date) -lt $deadline) {
                $wins = @(Get-WindowList)
                $hit = $wins | Where-Object {
                    ($_.Class -eq '#32770' -and $_.Title -match 'Print') -or
                    $_.Class -eq 'Bred4PrintPreview' -or
                    ($_.Class -match 'Windows\.UI|ApplicationFrame' -and
                     $_.Title -match 'Print')
                }
                if ($hit) { $printUi = $true; break }
                Start-Sleep -Milliseconds 500
            }
            if (-not $printUi) {
                # The first Ctrl+P can race a cold shell host on a hidden
                # desktop; retry once after the window has settled.
                Start-Sleep -Seconds 2
                if (-not (Invoke-PrintCommand $p.MainWindowHandle)) {
                    [void]$ws.AppActivate($p.Id)
                    $ws.SendKeys('^p')
                }
                $deadline = (Get-Date).AddSeconds(10)
                while ((Get-Date) -lt $deadline) {
                    $wins = @(Get-WindowList)
                    $hit = $wins | Where-Object {
                        ($_.Class -eq '#32770' -and $_.Title -match 'Print') -or
                        $_.Class -eq 'Bred4PrintPreview' -or
                        ($_.Class -match 'Windows\.UI|ApplicationFrame' -and
                         $_.Title -match 'Print')
                    }
                    if ($hit) { $printUi = $true; break }
                    Start-Sleep -Milliseconds 500
                }
            }
            W ('smoke {0} print-ui={1}' -f $label, $printUi)
            $wins | ForEach-Object {
                W ('  win {0} :: {1}' -f $_.Class, $_.Title)
            }
            $wins | Out-File (Join-Path $shots ('{0}-windows.txt' -f $label)) `
                -Encoding UTF8
            Save-Shot ('{0}-print-ui.png' -f $label)
            if ($printUi) {
                if ($label -eq 'winrt' -and
                    (Test-Path (Join-Path $stage 'hold.txt'))) {
                    Set-Content -Path (Join-Path $out 'print-ready.txt') `
                        -Encoding ASCII -Value $label
                    W ('smoke {0} hold: waiting for finish.txt' -f $label)
                    $cap = Join-Path $stage 'capture_dxgi.exe'
                    $printWin = $wins | Where-Object {
                        $_.Class -eq 'Windows.UI.Core.CoreWindow' -and
                        $_.Title -match 'Print'
                    } | Select-Object -First 1
                    Start-Sleep -Seconds 1
                    if (Test-Path $cap) {
                        $capArgs = @(Join-Path $shots 'dxgi-before.png')
                        if ($printWin) { $capArgs += $printWin.Handle }
                        $old = $ErrorActionPreference
                        try {
                            $ErrorActionPreference = 'Continue'
                            $capOut = & $cap @capArgs 2>&1
                            $capCode = $LASTEXITCODE
                        } finally {
                            $ErrorActionPreference = $old
                        }
                        W ('smoke {0} dxgi-before exit={1} {2}' -f $label,
                            $capCode, ($capOut -join ' '))
                    }
                    $deadline = (Get-Date).AddSeconds(180)
                    while ((Get-Date) -lt $deadline) {
                        if (Test-Path (Join-Path $out 'finish.txt')) {
                            break
                        }
                        Start-Sleep -Milliseconds 500
                    }
                    if (Test-Path $cap) {
                        $capArgs = @(Join-Path $shots 'dxgi-after.png')
                        if ($printWin) { $capArgs += $printWin.Handle }
                        $old = $ErrorActionPreference
                        try {
                            $ErrorActionPreference = 'Continue'
                            $capOut = & $cap @capArgs 2>&1
                            $capCode = $LASTEXITCODE
                        } finally {
                            $ErrorActionPreference = $old
                        }
                        W ('smoke {0} dxgi-after exit={1} {2}' -f $label,
                            $capCode, ($capOut -join ' '))
                    }
                    W ('smoke {0} hold released' -f $label)
                }
                $ws.SendKeys('{ESC}')
                Start-Sleep -Seconds 2
            }
            Save-Shot ('{0}-after-esc.png' -f $label)
        } catch {
            W ('smoke {0} input failed: {1}' -f $label, $_.Exception.Message)
        }
    }
    [void]$p.CloseMainWindow()
    if (-not $p.WaitForExit(15000)) {
        W ('smoke {0} close timeout' -f $label)
        try { Stop-Process -Id $p.Id -Force } catch { }
    }
    W ('smoke {0} exit {1}' -f $label, $p.ExitCode)
    Collect ('smoke-' + $label)
    return [pscustomobject]@{ App = $shown; PrintUi = $printUi }
}

function Invoke-CliSmoke([string]$backend, [string]$label) {
    $printer = Get-PdfPrinter
    if (-not $printer) {
        W ('smoke cli {0} skipped: no printer' -f $label)
        return $false
    }
    $pdf = Join-Path $pdfs ('smoke-{0}.pdf' -f $label)
    Set-PrintEnv $backend
    $cliArgs = @('--print', (Join-Path $docs 'accept.md'),
                 '--printer', ('"' + $printer + '"'), '--out', $pdf)
    $p = Start-Process -FilePath $exe -ArgumentList $cliArgs `
        -WorkingDirectory $stage -PassThru -Wait
    $size = 0
    if (Test-Path $pdf) { $size = (Get-Item $pdf).Length }
    W ('smoke cli {0} exit {1} pdf {2}' -f $label, $p.ExitCode, $size)
    Collect ('smoke-cli-' + $label)
    return ($p.ExitCode -eq 0 -and $size -gt 0)
}

function Invoke-Smoke {
    W 'smoke start'
    # The first pass starts seconds after boot; a cold shell drops
    # AppActivate/SendKeys and the WinRT flyout never opens.
    Start-Sleep -Seconds 10
    $winrt = Invoke-Pass $null 'winrt'
    $gdi = Invoke-Pass 'gdi' 'gdi'
    $cliWinrt = Invoke-CliSmoke $null 'winrt'
    $cliGdi = Invoke-CliSmoke 'gdi' 'gdi'
    $printer = Get-PdfPrinter
    $shotCount = @(Get-ChildItem $shots -File -ErrorAction SilentlyContinue).Count
    $logCount = @(Get-ChildItem $logs -File -ErrorAction SilentlyContinue).Count
    $lines = @(
        'done',
        'mode=smoke',
        ('when=' + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss')),
        ('winrt-app=' + $winrt.App),
        ('winrt-print-ui=' + $winrt.PrintUi),
        ('gdi-app=' + $gdi.App),
        ('gdi-print-ui=' + $gdi.PrintUi),
        ('cli-winrt-ok=' + $cliWinrt),
        ('cli-gdi-ok=' + $cliGdi),
        ('pdf-printer=' + $printer),
        ('screens=' + $shotCount),
        ('logs=' + $logCount)
    )
    Set-Content -Path (Join-Path $out 'result.txt') -Value $lines -Encoding ASCII
    W 'smoke result.txt written'
}

Initialize-Print

if (Test-Path (Join-Path $stage 'smoke.txt')) {
    Invoke-Smoke
    exit 0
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
