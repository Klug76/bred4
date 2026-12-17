# Opens the produced .xps files in XPS Viewer (interactive session) and
# captures a screenshot of the first page for each.
$ErrorActionPreference = 'Stop'
. 'C:\testlab\apps\ui.ps1'

$outDir = 'C:\testlab\results\viewer'
if (Test-Path -LiteralPath $outDir) { Remove-Item -LiteralPath $outDir -Recurse -Force }
New-Item -ItemType Directory -Path $outDir -Force | Out-Null
$xps = 'C:\Windows\System32\xpsrchvw.exe'
if (-not (Test-Path -LiteralPath $xps)) { $xps = 'C:\Windows\SysWOW64\xpsrchvw.exe' }

$targets = @(
    @{ name = 'a4'; path = 'C:\testlab\results\cli\a4.xps'; wait = 2500 },
    @{ name = 'letter'; path = 'C:\testlab\results\cli\letter.xps'; wait = 2500 },
    @{ name = 'landscape'; path = 'C:\testlab\results\cli\landscape.xps'; wait = 2500 },
    @{ name = 'range23'; path = 'C:\testlab\results\gui\range23.xps'; wait = 2500 },
    @{ name = 'syntax_color'; path = 'C:\testlab\results\cli\syntax_color.xps'; wait = 2500 },
    @{ name = 'syntax_mono'; path = 'C:\testlab\results\cli\syntax_mono.xps'; wait = 2500 },
    @{ name = 'emoji'; path = 'C:\testlab\results\cli\emoji.xps'; wait = 2500 },
    @{ name = 'diacritics'; path = 'C:\testlab\results\cli\diacritics.xps'; wait = 2500 },
    @{ name = 'long1000'; path = 'C:\testlab\results\gui\long1000.xps'; wait = 5000 }
)
$res = New-Object System.Collections.ArrayList
foreach ($t in $targets) {
    $entry = [ordered]@{ name = $t.name; path = $t.path; found = $false }
    if (-not (Test-Path -LiteralPath $t.path)) {
        $entry['error'] = 'missing'
        [void]$res.Add($entry)
        continue
    }
    Get-Process xpsrchvw -ErrorAction SilentlyContinue | ForEach-Object { try { $_.Kill() } catch { } }
    Start-Sleep -Milliseconds 300
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $p = Start-Process -FilePath $xps -ArgumentList ('"' + $t.path + '"') -PassThru
    $entry['pid'] = $p.Id
    $hwnd = [IntPtr]::Zero
    try {
        $hwnd = Wait-W7TopWindow -ProcessId ([uint32]$p.Id) -TitleLike 'XPS Viewer' -TimeoutSec 25
    } catch {
        try {
            $hwnd = Wait-W7TopWindow -ProcessId ([uint32]$p.Id) -TimeoutSec 5
        } catch { }
    }
    if ($hwnd -ne [IntPtr]::Zero) {
        $entry['found'] = $true
        $entry['title'] = [W7Ui]::TextOf($hwnd)
        $plain = @(Get-W7Children -Parent $hwnd | Where-Object { $_.cls -eq 'Static' -or $_.cls -eq 'Edit' } |
            ForEach-Object { $_.title } | Where-Object { $_ })
        $entry['texts'] = $plain
        [W7Ui]::Foreground($hwnd) | Out-Null
        Start-Sleep -Milliseconds $t.wait
        $png = Join-Path $outDir ($t.name + '.png')
        Save-W7Screenshot -Path $png
        $entry['png'] = $png
        $entry['ms'] = [math]::Round($sw.Elapsed.TotalMilliseconds)
        [void][W7Ui]::PostMessageW($hwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
        if (-not $p.WaitForExit(5000)) { try { $p.Kill() } catch { } }
    } else {
        $entry['ms'] = [math]::Round($sw.Elapsed.TotalMilliseconds)
        try { $p.Kill() } catch { }
    }
    [void]$res.Add($entry)
}
Get-Process xpsrchvw -ErrorAction SilentlyContinue | ForEach-Object { try { $_.Kill() } catch { } }
$res | ConvertTo-Json -Depth 5 | Set-Content (Join-Path $outDir 'viewer_result.json') -Encoding UTF8
'VIEWER_DONE'
