# GUI print acceptance driver for the Win7 stand (interactive session).
# Config: C:\testlab\files\driver.cfg (backend=, optional); outputs to
# C:\testlab\results\gui\ plus result.json. All input is real (SendInput).
$ErrorActionPreference = 'Stop'
. 'C:\testlab\apps\ui.ps1'
. 'C:\testlab\apps\printer.ps1'

Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class W7Proc {
    [DllImport("user32.dll")] public static extern uint GetGuiResources(IntPtr hProcess, uint flags);
}
"@

$cfg = @{ backend = '' }
$cfgPath = 'C:\testlab\files\driver.cfg'
if (Test-Path -LiteralPath $cfgPath) {
    foreach ($line in Get-Content -LiteralPath $cfgPath) {
        if ($line -match '^\s*([^=]+)=(.*)$') { $cfg[$Matches[1].Trim()] = $Matches[2].Trim() }
    }
}
$exe = 'C:\testlab\apps\bred4.exe'
$files = 'C:\testlab\files'
$outDir = 'C:\testlab\results\gui'
if (Test-Path -LiteralPath $outDir) { Remove-Item -LiteralPath $outDir -Recurse -Force }
New-Item -ItemType Directory -Path $outDir -Force | Out-Null
$logPath = 'C:\testlab\apps\bred4_dbg.log'
Remove-Item -LiteralPath $logPath -Force -ErrorAction SilentlyContinue
$printer = 'Microsoft XPS Document Writer'
$script:checks = New-Object System.Collections.ArrayList
$script:shots = 0

function Check([string]$name, [bool]$ok, [string]$detail = '') {
    [void]$script:checks.Add([pscustomobject]@{ name = $name; ok = $ok; detail = $detail })
    if (-not $ok) { Write-Host "CHECK_FAIL $name $detail" }
}
function Shot([string]$name) {
    $script:shots++
    $p = Join-Path $outDir ("{0:d2}_{1}.png" -f $script:shots, $name)
    Save-W7Screenshot -Path $p
    return $p
}
function Dlg-Children([IntPtr]$h) {
    return @(Get-W7Children -Parent $h)
}
function Find-PrintWindow([uint32]$procId, [int]$timeout = 10) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $timeout) {
        foreach ($w in [W7Ui]::TopWindows($procId)) {
            if (-not $w.visible -or $w.cls -ne '#32770') { continue }
            $prev = [W7Ui]::FindChild([IntPtr]$w.hwnd, '', 2181, '')
            if ($prev -ne [IntPtr]::Zero) { return [IntPtr]$w.hwnd }
        }
        Start-Sleep -Milliseconds 120
    }
    return [IntPtr]::Zero
}
function Find-OtherDialog([uint32]$procId, [IntPtr]$known, [int]$timeout = 10) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $timeout) {
        foreach ($w in [W7Ui]::TopWindows($procId)) {
            if (-not $w.visible -or $w.cls -ne '#32770') { continue }
            if ([IntPtr]$w.hwnd -eq $known) { continue }
            return [IntPtr]$w.hwnd
        }
        Start-Sleep -Milliseconds 120
    }
    return [IntPtr]::Zero
}
function Find-SaveDialog([uint32]$procId, [int]$timeout = 10) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $timeout) {
        foreach ($w in [W7Ui]::TopWindows($procId)) {
            if ($w.visible -and $w.cls -eq '#32770' -and $w.title -like '*Save*') {
                return [IntPtr]$w.hwnd
            }
        }
        Start-Sleep -Milliseconds 120
    }
    return [IntPtr]::Zero
}
function Ctl([IntPtr]$dlg, [int]$id) { return [W7Ui]::FindChild($dlg, '', $id, '') }
function CtlText([IntPtr]$h) { return [W7Ui]::ControlText($h) }
function CheckState([IntPtr]$h) {
    return [int][W7Ui]::SendMessageW($h, 0xF0, [IntPtr]::Zero, [IntPtr]::Zero)
}
function RealClick([IntPtr]$h) {
    $pt = Get-W7WindowCenter -Hwnd $h
    [W7Ui]::ClickAt([int]$pt[0], [int]$pt[1], $false)
    Start-Sleep -Milliseconds 250
}
function Set-Text([IntPtr]$h, [string]$s) {
    [void][W7Ui]::SetText($h, $s)
    Start-Sleep -Milliseconds 150
}
function Wait-IdokText([IntPtr]$dlg, [string]$text, [int]$timeout) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $timeout) {
        $ok = Ctl $dlg 1
        if ($ok -ne [IntPtr]::Zero -and (CtlText $ok) -eq $text) { return $true }
        Start-Sleep -Milliseconds 120
    }
    return $false
}
function Wait-WindowGone([IntPtr]$dlg, [int]$timeout) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $timeout) {
        if (-not [W7Ui]::IsWindowVisible($dlg)) { return $true }
        Start-Sleep -Milliseconds 150
    }
    return $false
}
function Start-Bred4([string]$file) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $psi.Arguments = '"' + (Join-Path $files $file) + '"'
    $psi.UseShellExecute = $false
    $psi.EnvironmentVariables['BRED4_LOG'] = 'info'
    $psi.EnvironmentVariables['BRED4_LOG_FILE'] = $logPath
    if ($cfg.backend) { $psi.EnvironmentVariables['BRED4_PRINT_BACKEND'] = $cfg.backend }
    return [System.Diagnostics.Process]::Start($psi)
}
function Open-PrintWindow([uint32]$procId, [IntPtr]$main) {
    [W7Ui]::Foreground($main) | Out-Null
    Start-Sleep -Milliseconds 300
    Send-W7Key 'ctrl+p'
    $dlg = Find-PrintWindow $procId 12
    if ($dlg -ne [IntPtr]::Zero) {
        [W7Ui]::Foreground($dlg) | Out-Null
        Start-Sleep -Milliseconds 500
    }
    return $dlg
}
function Open-PrintDlg([IntPtr]$printWin, [uint32]$procId) {
    $ok = Ctl $printWin 1
    if ($ok -eq [IntPtr]::Zero) { return [IntPtr]::Zero }
    RealClick $ok
    $pd = Find-OtherDialog $procId $printWin 12
    if ($pd -ne [IntPtr]::Zero) {
        [W7Ui]::Foreground($pd) | Out-Null
        Start-Sleep -Milliseconds 500
    }
    return $pd
}
function Handle-SaveDialog([uint32]$procId, [string]$target) {
    $sd = Find-SaveDialog $procId 12
    if ($sd -eq [IntPtr]::Zero) { return $false }
    [W7Ui]::Foreground($sd) | Out-Null
    Start-Sleep -Milliseconds 300
    $edit = [W7Ui]::FindChild($sd, 'Edit', 1001, '')
    if ($edit -eq [IntPtr]::Zero) { $edit = [W7Ui]::FindChild($sd, 'Edit', 0, '') }
    $save = [W7Ui]::FindChild($sd, 'Button', 1, '')
    if ($save -eq [IntPtr]::Zero) { $save = [W7Ui]::FindChild($sd, 'Button', 0, 'Save') }
    if ($edit -eq [IntPtr]::Zero -or $save -eq [IntPtr]::Zero) { return $false }
    [void][W7Ui]::SetText($edit, $target)
    Start-Sleep -Milliseconds 250
    [W7Ui]::ClickButton($save)
    return $true
}
function Read-LogLines {
    if (-not (Test-Path -LiteralPath $logPath)) { return @() }
    return @(Get-Content -LiteralPath $logPath -ErrorAction SilentlyContinue)
}
function Wait-LogMatch([string]$pattern, [int]$timeout) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $timeout) {
        $m = Read-LogLines | Where-Object { $_ -match $pattern } | Select-Object -Last 1
        if ($m) { return $m }
        Start-Sleep -Milliseconds 250
    }
    return $null
}
function Get-SpoolBytes {
    $d = 'C:\Windows\System32\spool\PRINTERS'
    $s = 0
    if (Test-Path -LiteralPath $d) {
        Get-ChildItem -LiteralPath $d -File -ErrorAction SilentlyContinue |
            ForEach-Object { $s += $_.Length }
    }
    return $s
}

$orig = [W7Print]::GetDefaults($printer)
$result = [ordered]@{ at = (Get-Date).ToString('o'); backend = $cfg.backend; checks = $script:checks }

try {
    [void][W7Print]::SetDefaultPrinter($printer)
    Set-W7PrinterDefaults -Paper 'A4' -Orientation 'portrait' -Copies 1 -Color 'color'

    # ── A. main + print window + checkboxes (plain3, A4 -> 3 pages) ──
    $p = Start-Bred4 'plain3.txt'
    $pidA = [uint32]$p.Id
    $main = Wait-W7TopWindow -ProcessId $pidA -Class 'Bred4MainWnd' -TimeoutSec 20
    [W7Ui]::Foreground($main) | Out-Null
    Start-Sleep -Milliseconds 700
    $t = [W7Ui]::TextOf($main)
    Check 'main_window' ($t -like '*plain3.txt*') $t
    [void](Shot 'main')

    $pw = Open-PrintWindow $pidA $main
    Check 'print_window_found' ($pw -ne [IntPtr]::Zero)
    if ($pw -ne [IntPtr]::Zero) {
        $page = Ctl $pw 2183
        $total = Ctl $pw 2184
        $syntax = Ctl $pw 2186
        $nums = Ctl $pw 2187
        $mlr = Ctl $pw 2194
        $mtb = Ctl $pw 2195
        $first = Ctl $pw 2188
        $next = Ctl $pw 2185
        $last = Ctl $pw 2189
        $prev = Ctl $pw 2182
        Check 'pw_page_1' ((CtlText $page) -eq '1') (CtlText $page)
        Check 'pw_total_3' ((CtlText $total) -eq 'of 3') (CtlText $total)
        Check 'pw_syntax_unchecked' ((CheckState $syntax) -eq 0)
        Check 'pw_nums_checked' ((CheckState $nums) -eq 1)
        Check 'pw_margins_20_15' ((CtlText $mlr) -eq '20' -and (CtlText $mtb) -eq '15') ((CtlText $mlr) + '/' + (CtlText $mtb))
        $firstKid = Dlg-Children $pw | Where-Object { $_.id -eq 2188 } | Select-Object -First 1
        Check 'pw_first_disabled_at_1' ($null -ne $firstKid -and -not $firstKid.enabled)
        [void](Shot 'print_window')

        RealClick $next
        Check 'pw_next_to_2' ((CtlText $page) -eq '2') (CtlText $page)
        RealClick $last
        Check 'pw_last_to_3' ((CtlText $page) -eq '3') (CtlText $page)
        RealClick $first
        Check 'pw_first_to_1' ((CtlText $page) -eq '1') (CtlText $page)
        [void](Shot 'print_window_nav')

        RealClick $syntax
        Check 'pw_syntax_click_on' ((CheckState $syntax) -eq 1)
        [void](Shot 'syntax_checked')
        RealClick $syntax
        Check 'pw_syntax_click_off' ((CheckState $syntax) -eq 0)

        RealClick $nums
        Check 'pw_nums_click_off' ((CheckState $nums) -eq 0)
        [void](Shot 'nums_off')
        RealClick $nums
        Check 'pw_nums_click_on' ((CheckState $nums) -eq 1)

        $close = Ctl $pw 2
        RealClick $close
        Start-Sleep -Milliseconds 400
                $gone = -not [W7Ui]::IsWindowVisible($pw)
        Check 'print_window_closed' $gone

        $ini = Join-Path $env:LOCALAPPDATA 'Bred4\settings.ini'
        if (Test-Path -LiteralPath $ini) {
            $txt = Get-Content -LiteralPath $ini -Raw
            Check 'ini_syntax_off_persisted' ($txt -match 'print_syntax_colors=0')
            Check 'ini_nums_on_persisted' ($txt -match 'print_page_numbers=1')
        } else { Check 'ini_exists' $false $ini }

        # ── B. Print dialog: cancel path ──
        $pw = Open-PrintWindow $pidA $main
        Check 'pw_reopen' ($pw -ne [IntPtr]::Zero)
        if ($pw -ne [IntPtr]::Zero) {
            $pd = Open-PrintDlg $pw $pidA
            Check 'printdlg_found' ($pd -ne [IntPtr]::Zero)
            if ($pd -ne [IntPtr]::Zero) {
                [void](Shot 'printdlg')
                $all = [W7Ui]::FindChild($pd, 'Button', 1056, '')
                $copies = [W7Ui]::FindChild($pd, 'Edit', 1153, '')
                $pbtn = [W7Ui]::FindChild($pd, 'Button', 1, '')
                Check 'printdlg_title' (([W7Ui]::TextOf($pd)) -eq 'Print') ([W7Ui]::TextOf($pd))
                Check 'printdlg_all_radio' ($all -ne [IntPtr]::Zero -and (CheckState $all) -eq 1)
                Check 'printdlg_copies_1' ($copies -ne [IntPtr]::Zero -and (CtlText $copies) -eq '1') (CtlText $copies)
                Check 'printdlg_print_button' ($pbtn -ne [IntPtr]::Zero -and (CtlText $pbtn) -like '*Print*') (CtlText $pbtn)
                $cancel = [W7Ui]::FindChild($pd, 'Button', 2, '')
                [W7Ui]::ClickButton($cancel)
                Start-Sleep -Milliseconds 700
                Check 'printdlg_cancel_returns' ((Find-OtherDialog $pidA $pw 1) -eq [IntPtr]::Zero)
                Check 'pw_alive_after_cancel' ([W7Ui]::IsWindowVisible($pw))
                [void](Shot 'after_printdlg_cancel')

                # ── C. Range 2-3 through the dialog ──
                $pd = Open-PrintDlg $pw $pidA
                if ($pd -ne [IntPtr]::Zero) {
                    $rng = [W7Ui]::FindChild($pd, 'Button', 1059, '')
                    if ($rng -ne [IntPtr]::Zero) { [W7Ui]::ClickButton($rng); Start-Sleep -Milliseconds 300 }
                    $edit = [W7Ui]::FindChild($pd, 'Edit', 1152, '')
                    if ($edit -ne [IntPtr]::Zero) { [void][W7Ui]::SetText($edit, '2-3'); Start-Sleep -Milliseconds 200 }
                    [void](Shot 'printdlg_range')
                    $pbtn = [W7Ui]::FindChild($pd, 'Button', 1, '')
                    [W7Ui]::ClickButton($pbtn)
                    $saved = Handle-SaveDialog $pidA (Join-Path $outDir 'range23.xps')
                    Check 'range_save_dialog_handled' $saved
                    $busy = Wait-IdokText $pw 'Cancel' 10
                    Check 'range_job_started' $busy
                    [void](Shot 'range_printing')
                    $done = Wait-WindowGone $pw 90
                    Check 'range_job_done' ($done -and (Test-Path -LiteralPath (Join-Path $outDir 'range23.xps')))
                    [void](Shot 'range_done')
                } else { Check 'range_printdlg_found' $false }

                # ── D. copies capability probe (XPS writer max 1) ──
                $pw = Open-PrintWindow $pidA $main
                if ($pw -ne [IntPtr]::Zero) {
                    $pd = Open-PrintDlg $pw $pidA
                    if ($pd -ne [IntPtr]::Zero) {
                        $copies = [W7Ui]::FindChild($pd, 'Edit', 1153, '')
                        if ($copies -ne [IntPtr]::Zero) { [void][W7Ui]::SetText($copies, '2'); Start-Sleep -Milliseconds 200 }
                        [void](Shot 'printdlg_copies2')
                        $pbtn = [W7Ui]::FindChild($pd, 'Button', 1, '')
                        [W7Ui]::ClickButton($pbtn)
                        $msg = [IntPtr]::Zero
                        $sw = [Diagnostics.Stopwatch]::StartNew()
                        while ($sw.Elapsed.TotalSeconds -lt 6 -and $msg -eq [IntPtr]::Zero) {
                            foreach ($w in [W7Ui]::TopWindows($pidA)) {
                                if (-not $w.visible -or $w.cls -ne '#32770') { continue }
                                if ([IntPtr]$w.hwnd -eq $pd -or [IntPtr]$w.hwnd -eq $pw) { continue }
                                $st = @(Get-W7Children -Parent ([IntPtr]$w.hwnd) | Where-Object { $_.cls -eq 'Static' -and $_.title -like '*copies*' })
                                if ($st.Count -gt 0) { $msg = [IntPtr]$w.hwnd; break }
                            }
                            if ($msg -eq [IntPtr]::Zero -and (Find-SaveDialog $pidA 1) -ne [IntPtr]::Zero) { break }
                            Start-Sleep -Milliseconds 150
                        }
                        if ($msg -ne [IntPtr]::Zero) {
                            [void](Shot 'copies_warning')
                            $msgText = (@(Get-W7Children -Parent $msg | Where-Object { $_.cls -eq 'Static' } | ForEach-Object { $_.title }) -join ' ')
                            Check 'copies_driver_limit_reported' ($msgText -like '*copies*') $msgText
                            $okb = [W7Ui]::FindChild($msg, 'Button', 1, '')
                            if ($okb -eq [IntPtr]::Zero) { $okb = [W7Ui]::FindChild($msg, 'Button', 0, 'OK') }
                            if ($okb -ne [IntPtr]::Zero) { [W7Ui]::ClickButton($okb); Start-Sleep -Milliseconds 500 }
                            $copiesNow = CtlText ([W7Ui]::FindChild($pd, 'Edit', 1153, ''))
                            Check 'copies_reset_to_1' ($copiesNow -eq '1') $copiesNow
                            $cancel = [W7Ui]::FindChild($pd, 'Button', 2, '')
                            if ($cancel -ne [IntPtr]::Zero) { [W7Ui]::ClickButton($cancel); Start-Sleep -Milliseconds 500 }
                        } else {
                            $saved = Handle-SaveDialog $pidA (Join-Path $outDir 'copies2.xps')
                            Check 'copies_supported_save_dialog' $saved
                            if ($saved) {
                                $busy = Wait-IdokText $pw 'Cancel' 10
                                $done = Wait-WindowGone $pw 90
                                Check 'copies_job_done' ($done -and (Test-Path -LiteralPath (Join-Path $outDir 'copies2.xps')))
                                [void](Shot 'copies_done')
                            } else {
                                [void](Shot 'copies_unknown')
                            }
                        }
                    } else { Check 'copies_printdlg_found' $false }
                    if ([W7Ui]::IsWindowVisible($pw)) {
                        $close = Ctl $pw 2
                        if ($close -ne [IntPtr]::Zero) { RealClick $close; Start-Sleep -Milliseconds 300 }
                    }
                }
            }
        }
    }
    [void][W7Ui]::PostMessageW($main, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    $exited = $p.WaitForExit(15000)
    Check 'appA_exit' ($exited -and $p.ExitCode -eq 0) ("exited=$exited code=$(if ($exited) { $p.ExitCode } else { 'n/a' })")
    if (-not $exited) { try { $p.Kill() } catch { } }

    # ── E. long1000: full run with sampling, then cancel ──
    $p = Start-Bred4 'long1000.txt'
    $pidB = [uint32]$p.Id
    $main = Wait-W7TopWindow -ProcessId $pidB -Class 'Bred4MainWnd' -TimeoutSec 30
    [W7Ui]::Foreground($main) | Out-Null
    Start-Sleep -Milliseconds 800
    $pw = Open-PrintWindow $pidB $main
    Check 'long_print_window' ($pw -ne [IntPtr]::Zero)
    if ($pw -ne [IntPtr]::Zero) {
        $total = CtlText (Ctl $pw 2184)
        Check 'long_total_1000' ($total -eq 'of 1000') $total
        [void](Shot 'long_print_window')
        $pd = Open-PrintDlg $pw $pidB
        if ($pd -ne [IntPtr]::Zero) {
            $pbtn = [W7Ui]::FindChild($pd, 'Button', 1, '')
            [W7Ui]::ClickButton($pbtn)
            $saved = Handle-SaveDialog $pidB (Join-Path $outDir 'long1000.xps')
            Check 'long_save_dialog_handled' $saved
            $busy = Wait-IdokText $pw 'Cancel' 10
            Check 'long_job_started' $busy
            [void](Shot 'long_printing')
            # sample until the print window closes (job done)
            $samples = New-Object System.Collections.ArrayList
            $sw = [Diagnostics.Stopwatch]::StartNew()
            $longDone = $false
            while ($sw.Elapsed.TotalSeconds -lt 420) {
                $alive = [W7Ui]::IsWindowVisible($pw)
                $proc = Get-Process -Id $pidB -ErrorAction SilentlyContinue
                if (-not $proc) { $longDone = $false; break }
                $gdi = 0; $usr = 0
                try {
                    $gdi = [int][W7Proc]::GetGuiResources($proc.Handle, 0)
                    $usr = [int][W7Proc]::GetGuiResources($proc.Handle, 1)
                } catch { }
                $pageTxt = ''
                if ($alive) {
                    $pg = Ctl $pw 2183
                    if ($pg -ne [IntPtr]::Zero) { $pageTxt = CtlText $pg }
                }
                [void]$samples.Add([pscustomobject]@{
                    ms = [math]::Round($sw.Elapsed.TotalMilliseconds)
                    ws_mb = [math]::Round($proc.WorkingSet64 / 1MB, 1)
                    priv_mb = [math]::Round($proc.PrivateMemorySize64 / 1MB, 1)
                    handles = $proc.HandleCount
                    gdi = $gdi; user = $usr
                    spool = (Get-SpoolBytes)
                    page = $pageTxt
                    alive = $alive
                })
                if (-not $alive) { $longDone = $true; break }
                Start-Sleep -Milliseconds 250
            }
            Check 'long_job_done' ($longDone -and (Test-Path -LiteralPath (Join-Path $outDir 'long1000.xps')))
            $result['long'] = [ordered]@{
                elapsed_ms = [math]::Round($sw.Elapsed.TotalMilliseconds)
                samples = $samples
                bytes = $(if (Test-Path (Join-Path $outDir 'long1000.xps')) { (Get-Item (Join-Path $outDir 'long1000.xps')).Length } else { 0 })
            }
            [void](Shot 'long_done')

            # ── F. cancel during a long job ──
            $pw = Open-PrintWindow $pidB $main
            if ($pw -ne [IntPtr]::Zero) {
                $pd = Open-PrintDlg $pw $pidB
                if ($pd -ne [IntPtr]::Zero) {
                    $pbtn = [W7Ui]::FindChild($pd, 'Button', 1, '')
                    [W7Ui]::ClickButton($pbtn)
                    $saved = Handle-SaveDialog $pidB (Join-Path $outDir 'cancel_long.xps')
                    Check 'cancel_save_dialog_handled' $saved
                    $busy = Wait-IdokText $pw 'Cancel' 10
                    Check 'cancel_job_started' $busy
                    Start-Sleep -Milliseconds 1200
                    [void](Shot 'cancel_before')
                    [W7Ui]::Foreground($pw) | Out-Null
                    Start-Sleep -Milliseconds 200
                    $ok = Ctl $pw 1
                    RealClick $ok
                    $idle = Wait-IdokText $pw 'Print...' 30
                    Check 'cancel_job_stopped' $idle
                    Check 'cancel_window_alive' ([W7Ui]::IsWindowVisible($pw))
                    [void](Shot 'cancel_after')
                    $cancelLog = Wait-LogMatch 'result=canceled' 30
                    Check 'cancel_logged' ($null -ne $cancelLog) ($cancelLog)
                    $close = Ctl $pw 2
                    RealClick $close
                    Start-Sleep -Milliseconds 400
                } else { Check 'cancel_printdlg_found' $false }
            } else { Check 'cancel_print_window' $false }
        } else { Check 'long_printdlg_found' $false }
    }
    [void][W7Ui]::PostMessageW($main, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    $exited = $p.WaitForExit(15000)
    Check 'appB_exit' ($exited -and $p.ExitCode -eq 0) ("exited=$exited code=$(if ($exited) { $p.ExitCode } else { 'n/a' })")
    if (-not $exited) { try { $p.Kill() } catch { } }

    # ── E. editor with the emoji fixture: Win7 has no D3D color target,
    #       so the emoji clusters go through the mono fit on HwndRT ──
    $pe = Start-Bred4 'emoji.txt'
    $mainE = Wait-W7TopWindow -ProcessId ([uint32]$pe.Id) -Class 'Bred4MainWnd' -TimeoutSec 20
    $okE = $mainE -ne [IntPtr]::Zero
    Check 'main_emoji_window' $okE ("hwnd=$mainE")
    if ($okE) {
        [W7Ui]::Foreground($mainE) | Out-Null
        Start-Sleep -Milliseconds 900
        $tE = [W7Ui]::TextOf($mainE)
        Check 'main_emoji_title' ($tE -like '*emoji.txt*') $tE
        [void](Shot 'editor-emoji')
        [void][W7Ui]::PostMessageW($mainE, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
        $exitedE = $pe.WaitForExit(15000)
        Check 'emoji_app_exit' ($exitedE -and $pe.ExitCode -eq 0) ("exited=$exitedE code=$(if ($exitedE) { $pe.ExitCode } else { 'n/a' })")
        if (-not $exitedE) { try { $pe.Kill() } catch { } }
        $logText = if (Test-Path -LiteralPath $logPath) { Get-Content -LiteralPath $logPath -Raw } else { '' }
        Check 'editor_target_d2d' ($logText -match 'render: target=d2d') 'Win7 HwndRT (d2d)'
        Check 'editor_mono_font' ($logText -match "font slot 3: 'Segoe UI Symbol'") 'mono emoji slot'
    } else {
        try { $pe.Kill() } catch { }
    }
} catch {
    Check 'driver_exception' $false $_.Exception.Message
} finally {
    [void][W7Print]::SetDefaults($printer, [int16]$orig[0], [int16]$orig[1],
                                 [int16]$orig[2], [int16]$orig[3])
    if (Test-Path -LiteralPath $logPath) {
        Copy-Item -LiteralPath $logPath -Destination (Join-Path $outDir 'bred4_dbg.log') -Force
    }
    $result['checks'] = $script:checks
    $result['failed'] = @($script:checks | Where-Object { -not $_.ok }).Count
    $result | ConvertTo-Json -Depth 6 |
        Set-Content (Join-Path $outDir 'result.json') -Encoding UTF8
}
if ($result['failed'] -gt 0) { exit 1 }
'DRIVER_DONE'
