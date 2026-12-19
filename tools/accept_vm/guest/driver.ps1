# bred4 GUI acceptance driver (runs in the guest's interactive session).
# Scenarios: S1 menus, S2 Replace All, S3 print window, S4 settings, S5 exit,
# S6 live system theme switch + toolbar survival, S7 end-session block,
# S8 color emoji fitted into the 2-cell slot.
# ASCII only: PowerShell 5.1 reads a BOM-less file as ANSI.
param(
    [Parameter(Mandatory = $true)][string]$OutDir,
    [string]$AppDir = 'C:\testshare\apps',
    [string]$Scenarios = 'S1,S5'
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
. (Join-Path $PSScriptRoot 'capture.ps1')

$want = @($Scenarios.Split(',') | ForEach-Object { $_.Trim().ToUpper() })
function Want([string]$name) { return ($want -contains $name) }

if (-not ('Bred4Win' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public struct Bred4Rect { public int Left, Top, Right, Bottom; }
public struct Bred4GuiThread {
    public int cbSize; public uint flags;
    public IntPtr hwndActive, hwndFocus, hwndCapture;
    public IntPtr hwndMenuOwner, hwndMoveSize, hwndCaret;
    public Bred4Rect rcCaret;
}
public static class Bred4Win {
    public delegate bool EnumWindowsProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")]
    public static extern bool EnumWindows(EnumWindowsProc cb, IntPtr lp);
    [DllImport("user32.dll")]
    public static extern bool EnumChildWindows(IntPtr h, EnumWindowsProc cb, IntPtr lp);
    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")]
    public static extern bool GetGUIThreadInfo(uint tid,
        ref Bred4GuiThread info);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetClassNameW(IntPtr h, StringBuilder sb, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetWindowTextW(IntPtr h, StringBuilder sb, int n);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetMenu(IntPtr h);
    [DllImport("user32.dll")] public static extern int GetMenuItemCount(IntPtr m);
    [DllImport("user32.dll")] public static extern IntPtr GetSubMenu(IntPtr m, int pos);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetMenuStringW(IntPtr m, uint item,
        StringBuilder sb, int max, uint flags);
    [DllImport("user32.dll")]
    public static extern uint GetMenuState(IntPtr m, uint id, uint flags);
    [DllImport("user32.dll")]
    public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr SendMessageW(IntPtr h, uint msg, IntPtr wp, string lp);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr SendMessageW(IntPtr h, uint msg, IntPtr wp,
        StringBuilder lp);
    [DllImport("user32.dll")]
    public static extern IntPtr SendMessageW(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr h);
    [DllImport("user32.dll")]
    public static extern bool GetWindowRect(IntPtr h, out Bred4Rect r);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr SendMessageTimeoutW(IntPtr h, uint msg,
        IntPtr wp, string lp, uint flags, uint timeout, out IntPtr result);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")]
    public static extern void mouse_event(uint f, uint dx, uint dy, uint d, UIntPtr e);
    [DllImport("user32.dll")] public static extern uint GetGuiResources(IntPtr p, uint flags);
    [DllImport("kernel32.dll")]
    public static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
    [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
}
'@
}

$Exe = Join-Path $AppDir 'bred4.exe'
$Doc = Join-Path $AppDir 'doc.txt'
$Log = Join-Path $AppDir 'bred4_dbg.log'
$Ini = Join-Path $env:LOCALAPPDATA 'Bred4\settings.ini'
$script:s7_ro = 'C:\testshare\ro-recovery'
$script:s7_env = $env:BRED4_RECOVERY_DIR
$script:s7_log_env = $env:BRED4_LOG
$script:s7_log_file_env = $env:BRED4_LOG_FILE
$env:BRED4_LOG = 'info'
$env:BRED4_LOG_FILE = $Log
$script:steps = @()
$script:shots = @()
$script:methods = @()
$script:extra = @{}

function Step([string]$name, [bool]$ok, [string]$detail) {
    $script:steps += [pscustomobject]@{ name = $name; ok = $ok; detail = $detail }
    $verdict = if ($ok) { 'PASS' } else { 'FAIL' }
    Write-Host ("[{0}] {1} - {2}" -f $verdict, $name, $detail)
}
function Shot([string]$name) {
    $file = "{0}.png" -f $name
    Save-Bred4Screen (Join-Path $OutDir $file)
    $script:shots += $file
}
function Get-MenuLabel([IntPtr]$menu, [int]$pos) {
    $sb = New-Object System.Text.StringBuilder 256
    $n = [Bred4Win]::GetMenuStringW($menu, [uint32]$pos, $sb, 256, 0x400)
    if ($n -le 0) { return '' }
    $s = $sb.ToString() -replace '&', ''
    $tab = $s.IndexOf("`t")
    if ($tab -ge 0) { $s = $s.Substring(0, $tab) }
    return $s.Trim()
}
function Get-MenuTree([IntPtr]$menu, [int]$depth) {
    $items = @()
    $count = [Bred4Win]::GetMenuItemCount($menu)
    for ($i = 0; $i -lt $count; $i++) {
        $label = Get-MenuLabel $menu $i
        $sub = [Bred4Win]::GetSubMenu($menu, $i)
        $items += [pscustomobject]@{
            label = $label; depth = $depth
            submenu = ($sub -ne [IntPtr]::Zero)
        }
        if ($sub -ne [IntPtr]::Zero -and $depth -lt 2) {
            $items += Get-MenuTree $sub ($depth + 1)
        }
    }
    return $items
}
function Get-CtlText([IntPtr]$h) {
    if ($h -eq [IntPtr]::Zero) { return '' }
    $sb = New-Object System.Text.StringBuilder 1024
    [void][Bred4Win]::SendMessageW($h, 0x000D, [IntPtr]1024, $sb)
    return $sb.ToString()
}
function Get-ChildById([IntPtr]$parent, [int]$id) {
    return [Bred4Win]::GetDlgItem($parent, $id)
}
function Get-Descendants([IntPtr]$root) {
    $script:desc = @()
    $cb = [Bred4Win+EnumWindowsProc]{
        param($h, $l)
        $cls = New-Object System.Text.StringBuilder 128
        [void][Bred4Win]::GetClassNameW($h, $cls, 128)
        $txt = New-Object System.Text.StringBuilder 256
        [void][Bred4Win]::GetWindowTextW($h, $txt, 256)
        $script:desc += [pscustomobject]@{
            hwnd = $h; cls = $cls.ToString(); text = $txt.ToString()
            id = [Bred4Win]::GetDlgCtrlID($h)
            visible = [Bred4Win]::IsWindowVisible($h)
            enabled = [Bred4Win]::IsWindowEnabled($h)
        }
        return $true
    }
    [void][Bred4Win]::EnumChildWindows($root, $cb, [IntPtr]::Zero)
    return $script:desc
}
function Get-AppWindows([int]$procId, [string]$cls = '') {
    $script:appWindows = @()
    $cb = [Bred4Win+EnumWindowsProc]{
        param($h, $l)
        $wpid = [uint32]0
        [void][Bred4Win]::GetWindowThreadProcessId($h, [ref]$wpid)
        if ($wpid -eq $procId) {
            $c = New-Object System.Text.StringBuilder 128
            [void][Bred4Win]::GetClassNameW($h, $c, 128)
            $txt = New-Object System.Text.StringBuilder 256
            [void][Bred4Win]::GetWindowTextW($h, $txt, 256)
            $script:appWindows += [pscustomobject]@{
                hwnd = $h; cls = $c.ToString(); title = $txt.ToString()
                visible = [Bred4Win]::IsWindowVisible($h)
                enabled = [Bred4Win]::IsWindowEnabled($h)
            }
        }
        return $true
    }
    [void][Bred4Win]::EnumWindows($cb, [IntPtr]::Zero)
    if ($cls -ne '') {
        return @($script:appWindows | Where-Object { $_.cls -eq $cls })
    }
    return $script:appWindows
}
function Wait-AppWindow([int]$procId, [string]$cls, [string]$title,
                        [int]$timeoutMs, [bool]$visible = $true) {
    $deadline = (Get-Date).AddMilliseconds($timeoutMs)
    do {
        foreach ($w in @(Get-AppWindows $procId $cls)) {
            if ($visible -and -not $w.visible) { continue }
            if ($title -ne '' -and $w.title -notmatch $title) { continue }
            return $w.hwnd
        }
        Start-Sleep -Milliseconds 200
    } while ((Get-Date) -lt $deadline)
    return [IntPtr]::Zero
}
function Wait-Gone([int]$procId, [IntPtr]$hwnd, [int]$timeoutMs) {
    $deadline = (Get-Date).AddMilliseconds($timeoutMs)
    do {
        if (-not [Bred4Win]::IsWindow($hwnd)) { return $true }
        if (-not [Bred4Win]::IsWindowVisible($hwnd)) { return $true }
        $found = $false
        foreach ($w in @(Get-AppWindows $procId)) {
            if ($w.hwnd -eq $hwnd) { $found = $true; break }
        }
        if (-not $found) { return $true }
        Start-Sleep -Milliseconds 150
    } while ((Get-Date) -lt $deadline)
    return $false
}
function Click-Window([IntPtr]$hwnd) {
    if ($hwnd -eq [IntPtr]::Zero) { return $false }
    $r = New-Object Bred4Rect
    if (-not [Bred4Win]::GetWindowRect($hwnd, [ref]$r)) { return $false }
    $x = [int](($r.Left + $r.Right) / 2)
    $y = [int](($r.Top + $r.Bottom) / 2)
    [void][Bred4Win]::SetCursorPos($x, $y)
    Start-Sleep -Milliseconds 120
    [Bred4Win]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 60
    [Bred4Win]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)
    return $true
}
function Post-Cmd([IntPtr]$hwnd, [int]$id) {
    return [Bred4Win]::PostMessageW($hwnd, 0x0111, [IntPtr]$id, [IntPtr]::Zero)
}
function Post-CtlCmd([IntPtr]$hwnd, [int]$id, [int]$code) {
    $wp = [IntPtr](($code -shl 16) -bor $id)
    return [Bred4Win]::PostMessageW($hwnd, 0x0111, $wp, [IntPtr]::Zero)
}
function Set-CtlText([IntPtr]$hwnd, [string]$text) {
    [void][Bred4Win]::SendMessageW($hwnd, 0x000C, [IntPtr]::Zero, $text)
    Start-Sleep -Milliseconds 120
    return ((Get-CtlText $hwnd) -eq $text)
}
function Get-FocusOf([IntPtr]$hwnd) {
    $ownerPid = [uint32]0
    $tid = [Bred4Win]::GetWindowThreadProcessId($hwnd, [ref]$ownerPid)
    $gi = New-Object Bred4GuiThread
    $gi.cbSize = [Runtime.InteropServices.Marshal]::SizeOf($gi)
    if ([Bred4Win]::GetGUIThreadInfo($tid, [ref]$gi)) { return $gi.hwndFocus }
    return [IntPtr]::Zero
}
function Get-MenuChecked([IntPtr]$main, [int]$id) {
    $menu = [Bred4Win]::GetMenu($main)
    if ($menu -eq [IntPtr]::Zero) { return $false }
    $state = [Bred4Win]::GetMenuState($menu, [uint32]$id, 0)
    if ($state -eq 0xFFFFFFFF) { return $false }
    return (($state -band 0x8) -ne 0)
}
function Get-GuiCounts([int]$procId) {
    $h = [Bred4Win]::OpenProcess(0x0400, $false, [uint32]$procId)
    if ($h -eq [IntPtr]::Zero) { return @{ gdi = -1; user = -1 } }
    try {
        return @{
            gdi = [int][Bred4Win]::GetGuiResources($h, 0)
            user = [int][Bred4Win]::GetGuiResources($h, 1)
        }
    } finally {
        [void][Bred4Win]::CloseHandle($h)
    }
}
function Read-DocCounts {
    if (-not (Test-Path $Doc)) { return @{ alpha = -1; beta = -1 } }
    $text = [IO.File]::ReadAllText($Doc)
    return @{
        alpha = ([regex]::Matches($text, 'alpha')).Count
        beta = ([regex]::Matches($text, 'beta')).Count
    }
}
function Start-AppEx([string]$path) {
    $p = Start-Process -FilePath $Exe -ArgumentList $path -PassThru
    for ($i = 0; $i -lt 120; $i++) {
        Start-Sleep -Milliseconds 500
        $main = @(Get-AppWindows $p.Id 'Bred4MainWnd') | Select-Object -First 1
        if ($main) { return @{ proc = $p; hwnd = $main.hwnd } }
        if ($p.HasExited) { break }
    }
    return @{ proc = $p; hwnd = [IntPtr]::Zero }
}
function Start-App { return Start-AppEx $Doc }
function Close-App($app) {
    if (-not $app -or -not $app.proc -or $app.proc.HasExited) { return -1 }
    if ($app.hwnd -ne [IntPtr]::Zero) {
        [void][Bred4Win]::PostMessageW($app.hwnd, 0x0010, [IntPtr]::Zero,
                                       [IntPtr]::Zero)
    }
    if ($app.proc.WaitForExit(20000)) { return $app.proc.ExitCode }
    return $null
}
function Save-Result {
    $fail = @($script:steps | Where-Object { -not $_.ok }).Count
    $status = if ($fail -eq 0) { 'PASS' } else { 'FAIL' }
    $result = [ordered]@{
        status = $status
        steps = $script:steps
        screenshots = $script:shots
        methods = $script:methods
        extra = $script:extra
        time = (Get-Date).ToString('o')
    }
    $json = $result | ConvertTo-Json -Depth 8
    [IO.File]::WriteAllText((Join-Path $OutDir 'result.json'), $json,
                            (New-Object System.Text.UTF8Encoding($false)))
    if ($fail -gt 0) { exit 1 }
    exit 0
}

# ---------------------------------------------------------------- S1
function Invoke-S1($app) {
    $hwnd = $app.hwnd
    [void][Bred4Win]::SetForegroundWindow($hwnd)
    $menu = [Bred4Win]::GetMenu($hwnd)
    if ($menu -eq [IntPtr]::Zero) {
        Step 'menu' $false 'GetMenu returned NULL'
        return
    }
    $tree = Get-MenuTree $menu 0
    $top = @($tree | Where-Object { $_.depth -eq 0 -and $_.label -ne '' })
    $names = @($top | ForEach-Object { $_.label })
    $script:extra.menus = @($tree | ForEach-Object {
        @{ label = $_.label; depth = $_.depth; submenu = $_.submenu } })
    $wantTop = @('File', 'Edit', 'Search', 'View', 'Tools', 'Help')
    $missingTop = @($wantTop | Where-Object { $names -notcontains $_ })
    $nullPopups = @($top | Where-Object { -not $_.submenu })
    Step 'menu-top' ($missingTop.Count -eq 0 -and $nullPopups.Count -eq 0) `
        ("top={0} missing={1} null={2}" -f ($names -join ','),
         ($missingTop -join ','), $nullPopups.Count)

    $labels = @($tree | Where-Object { $_.label -ne '' } |
                ForEach-Object { $_.label })
    $required = @('Print...', 'Replace...', 'Show Line Numbers',
                  'About Bred4', 'Reload As', 'Syntax', 'Open Recent')
    $missing = @($required | Where-Object { $labels -notcontains $_ })
    Step 'menu-items' ($missing.Count -eq 0) `
        ("missing=" + ($missing -join ',') + " items=" + $labels.Count)

    $mnemonics = @(
        @{ name = 'File'; key = 'F' }, @{ name = 'Edit'; key = 'E' },
        @{ name = 'Search'; key = 'S' }, @{ name = 'View'; key = 'V' },
        @{ name = 'Tools'; key = 'T' }, @{ name = 'Help'; key = 'H' })
    $opened = @()
    foreach ($m in $mnemonics) {
        $lp = [IntPtr]([int][char]$m.key)
        [void][Bred4Win]::PostMessageW($hwnd, 0x0112, [IntPtr]0xF100, $lp)
        Start-Sleep -Milliseconds 700
        Shot ("menu-" + $m.name)
        [void][Bred4Win]::PostMessageW($hwnd, 0x001F, [IntPtr]::Zero,
                                       [IntPtr]::Zero)
        Start-Sleep -Milliseconds 250
        $app.proc.Refresh()
        $opened += (-not $app.proc.HasExited)
    }
    $script:extra.menu_opened = $opened
    Step 'menu-open' ($opened -notcontains $false) `
        ("alive=" + (($opened | ForEach-Object { [int]$_ }) -join ','))
}

# ---------------------------------------------------------------- S2
function Invoke-S2($app) {
    $hwnd = $app.hwnd
    $procId = $app.proc.Id
    Post-Cmd $hwnd 405 | Out-Null               # IDM_SEARCH_REPLACE
    $script:methods += 's2: open replace via WM_COMMAND 405'
    $popup = Wait-AppWindow $procId 'Bred4FindWnd' '' 6000
    Step 's2-open' ($popup -ne [IntPtr]::Zero) `
        ("popup=0x{0:X}" -f $popup.ToInt64())
    if ($popup -eq [IntPtr]::Zero) { return }

    $comboFind = Get-ChildById $popup 100
    $comboRep = Get-ChildById $popup 101
    $btnAll = Get-ChildById $popup 111
    $okCtl = ($comboFind -ne [IntPtr]::Zero) -and
             ($comboRep -ne [IntPtr]::Zero) -and
             ($btnAll -ne [IntPtr]::Zero)
    Step 's2-controls' $okCtl `
        ("find=0x{0:X} rep=0x{1:X} all=0x{2:X}" -f
         $comboFind.ToInt64(), $comboRep.ToInt64(), $btnAll.ToInt64())
    if (-not $okCtl) { return }

    $typed = (Set-CtlText $comboFind 'alpha') -and
             (Set-CtlText $comboRep 'beta')
    [void][Bred4Win]::SendMessageW($popup, 0x0111,
        [IntPtr]((5 -shl 16) -bor 100), $comboFind)
    Start-Sleep -Milliseconds 200
    $script:methods += 's2: pattern text via WM_SETTEXT + CBN_EDITCHANGE'
    $allEnabled = [Bred4Win]::IsWindowEnabled($btnAll)
    Step 's2-text' ($typed -and $allEnabled) `
        ("find='{0}' rep='{1}' allEnabled={2}" -f (Get-CtlText $comboFind),
         (Get-CtlText $comboRep), $allEnabled)
    if (-not $typed) { return }

    [void][Bred4Win]::SetForegroundWindow($hwnd)
    Start-Sleep -Milliseconds 200
    [void](Click-Window $btnAll)
    $script:methods += 's2: Replace All via real mouse click'
    $dlg = Wait-AppWindow $procId '#32770' '^Bred4$' 5000
    if ($dlg -eq [IntPtr]::Zero) {
        [void](Click-Window $btnAll)
        $dlg = Wait-AppWindow $procId '#32770' '^Bred4$' 5000
    }
    $confirmMethod = 'mouse'
    if ($dlg -eq [IntPtr]::Zero) {
        Post-CtlCmd $popup 111 0 | Out-Null
        $script:methods += 's2: Replace All fallback via WM_COMMAND'
        $confirmMethod = 'post'
        $dlg = Wait-AppWindow $procId '#32770' '^Bred4$' 5000
    }
    Step 's2-confirm' ($dlg -ne [IntPtr]::Zero) `
        ("dialog=0x{0:X} method={1}" -f $dlg.ToInt64(), $confirmMethod)
    if ($dlg -eq [IntPtr]::Zero) { return }
    Shot 's2-confirm'

    $widgetOff = -not [Bred4Win]::IsWindowEnabled($popup)
    Step 's2-confirm-disable' $widgetOff `
        ("widgetEnabled={0}" -f [Bred4Win]::IsWindowEnabled($popup))

    Post-CtlCmd $popup 111 0 | Out-Null
    $script:methods += 's2: reentry while modal via WM_COMMAND (widget disabled)'
    Start-Sleep -Milliseconds 700
    $dialogs = @(Get-AppWindows $procId '#32770' |
                 Where-Object { $_.title -eq 'Bred4' })
    Step 's2-reentry' ($dialogs.Count -eq 1) `
        ("dialogs={0}" -f $dialogs.Count)

    $cancelBtn = Get-ChildById $dlg 2
    if ($cancelBtn -eq [IntPtr]::Zero) {
        $cancelBtn = @(Get-Descendants $dlg |
                       Where-Object { $_.text -eq 'Cancel' } |
                       Select-Object -First 1)
        if ($cancelBtn) { $cancelBtn = $cancelBtn.hwnd }
        else { $cancelBtn = [IntPtr]::Zero }
    }
    if ($cancelBtn -ne [IntPtr]::Zero) {
        [void](Click-Window $cancelBtn)
        $script:methods += 's2: dialog Cancel via real mouse click'
    } else {
        Post-Cmd $dlg 2 | Out-Null
        $script:methods += 's2: dialog Cancel fallback via WM_COMMAND 2'
    }
    $gone = Wait-Gone $procId $dlg 5000
    Start-Sleep -Milliseconds 300
    $widgetOn = [Bred4Win]::IsWindowEnabled($popup)
    Step 's2-cancel' ($gone -and $widgetOn) `
        ("gone={0} widgetEnabled={1}" -f $gone, $widgetOn)

    Post-Cmd $hwnd 202 | Out-Null
    Start-Sleep -Milliseconds 700
    $c = Read-DocCounts
    Step 's2-cancel-content' ($c.alpha -eq 20 -and $c.beta -eq 0) `
        ("alpha={0} beta={1}" -f $c.alpha, $c.beta)

    [void][Bred4Win]::SetForegroundWindow($hwnd)
    Start-Sleep -Milliseconds 200
    [void](Click-Window $btnAll)
    $dlg = Wait-AppWindow $procId '#32770' '^Bred4$' 5000
    if ($dlg -eq [IntPtr]::Zero) {
        [void](Click-Window $btnAll)
        $dlg = Wait-AppWindow $procId '#32770' '^Bred4$' 5000
    }
    if ($dlg -eq [IntPtr]::Zero) {
        Post-CtlCmd $popup 111 0 | Out-Null
        $dlg = Wait-AppWindow $procId '#32770' '^Bred4$' 5000
    }
    if ($dlg -eq [IntPtr]::Zero) {
        Step 's2-replace' $false 'confirm dialog missing'
        return
    }
    $replaceBtn = Get-ChildById $dlg 1
    if ($replaceBtn -eq [IntPtr]::Zero) {
        $replaceBtn = @(Get-Descendants $dlg |
                        Where-Object { $_.text -eq 'Replace' } |
                        Select-Object -First 1)
        if ($replaceBtn) { $replaceBtn = $replaceBtn.hwnd }
        else { $replaceBtn = [IntPtr]::Zero }
    }
    if ($replaceBtn -ne [IntPtr]::Zero) {
        [void](Click-Window $replaceBtn)
        $script:methods += 's2: dialog Replace via real mouse click'
    } else {
        Post-Cmd $dlg 1 | Out-Null
        $script:methods += 's2: dialog Replace fallback via WM_COMMAND 1'
    }
    [void](Wait-Gone $procId $dlg 5000)
    Start-Sleep -Milliseconds 600
    Shot 's2-replaced'
    Post-Cmd $hwnd 202 | Out-Null
    Start-Sleep -Milliseconds 800
    $c = Read-DocCounts
    Step 's2-replace' ($c.alpha -eq 0 -and $c.beta -eq 20) `
        ("alpha={0} beta={1}" -f $c.alpha, $c.beta)

    Post-Cmd $hwnd 600 | Out-Null
    $script:methods += 's2: undo via WM_COMMAND 600'
    Start-Sleep -Milliseconds 400
    Post-Cmd $hwnd 202 | Out-Null
    Start-Sleep -Milliseconds 800
    $c = Read-DocCounts
    Step 's2-undo' ($c.alpha -eq 20 -and $c.beta -eq 0) `
        ("alpha={0} beta={1}" -f $c.alpha, $c.beta)

    Post-CtlCmd $popup 113 0 | Out-Null
    $closed = Wait-Gone $procId $popup 4000
    Step 's2-close' $closed ("closed={0}" -f $closed)
}

function Close-FindWidget([int]$procId) {
    $p = @(Get-AppWindows $procId 'Bred4FindWnd' |
           Where-Object { $_.visible } | Select-Object -First 1)
    if ($p) {
        Post-CtlCmd $p.hwnd 113 0 | Out-Null
        [void](Wait-Gone $procId $p.hwnd 2000)
        $script:methods += 's2: find widget closed after the scenario'
    }
}

# ---------------------------------------------------------------- S3
function Invoke-S3($app) {
    $hwnd = $app.hwnd
    $procId = $app.proc.Id
    $printers = @(Get-Printer -ErrorAction SilentlyContinue)
    $script:extra.printers = @($printers | ForEach-Object { $_.Name })
    Step 's3-preflight' $true `
        ("printers={0} backend=gdi" -f $printers.Count)

    # One unmeasured cycle warms up the preview caches and the nominal
    # A4 measurement; only the steady state is counted.
    Post-Cmd $hwnd 204 | Out-Null
    $dlg = Wait-AppWindow $procId '#32770' '^Print$' 10000
    if ($dlg -eq [IntPtr]::Zero) {
        Step 's3-window' $false 'print window did not open'
        return
    }
    $preview = Get-ChildById $dlg 2181
    $total = Get-CtlText (Get-ChildById $dlg 2184)
    $previewOk = ($preview -ne [IntPtr]::Zero) -and ($total -ne '')
    $script:extra.print_total = $total
    Shot 's3-window'

    # User margins: fields present, commit by focus, Enter, clamp, persist.
    $lrCtl = Get-ChildById $dlg 2194
    $tbCtl = Get-ChildById $dlg 2195
    $pageCtl = Get-ChildById $dlg 2183
    $defLr = Get-CtlText $lrCtl
    $defTb = Get-CtlText $tbCtl
    Step 's3-margins-fields' (($lrCtl -ne [IntPtr]::Zero) -and
        ($tbCtl -ne [IntPtr]::Zero) -and ($defLr -match '^\d+$') -and
        ($defTb -match '^\d+$')) ("L/R='{0}' T/B='{1}'" -f $defLr, $defTb)

    # The first click in a headless session is consumed by activation and
    # does not focus the edit: activate on the preview, then click the field.
    [void][Bred4Win]::SetForegroundWindow($dlg)
    [void](Click-Window (Get-ChildById $dlg 2181))
    Start-Sleep -Milliseconds 200
    [void](Click-Window $lrCtl)
    Start-Sleep -Milliseconds 200
    $focusLr = Get-FocusOf $dlg
    $setLr = Set-CtlText $lrCtl '40'
    $setTb = Set-CtlText $tbCtl '30'
    $afterSet = Get-CtlText $lrCtl
    [void](Click-Window $pageCtl)
    Start-Sleep -Milliseconds 1200
    $focusPage = Get-FocusOf $dlg
    $afterLr = Get-CtlText $lrCtl
    $afterTb = Get-CtlText $tbCtl
    $logNow = ''
    if (Test-Path $Log) { $logNow = Get-Content $Log -Raw }
    $committed = ($afterLr -eq '40') -and ($afterTb -eq '30') -and
                 ($setLr) -and ($setTb)
    $marginRelayout = $logNow -match 'relayout for the chosen printer'
    $marginLogged = $logNow -match 'margins x=40 y=30'
    $commitDetail = ("set=$setLr/$setTb afterSet='$afterSet' " +
        "now='$afterLr/$afterTb' relayout=$marginRelayout " +
        "log=$marginLogged")
    Step 's3-margins-commit' ($committed -and $marginLogged) $commitDetail
    Shot 's3-margins'
    Step 's3-margins-focus' (($focusLr -eq $lrCtl) -and
        ($focusPage -eq $pageCtl)) ("focusLr=$($focusLr.ToString('X')) " +
        "wantLr=$($lrCtl.ToString('X')) " +
        "focusPage=$($focusPage.ToString('X')) " +
        "wantPage=$($pageCtl.ToString('X'))")

    $marginLog = $false
    if (Test-Path $Log) {
        $marginLog = [bool](Select-String -Path $Log `
            -Pattern 'print: gdi: margins x=40 y=30' -Quiet)
    }
    Step 's3-margins-log' $marginLog 'margins line in bred4_dbg.log'

    # Home/PgDn in a margin edit must keep the edit, not page the preview.
    $pageBefore = Get-CtlText $pageCtl
    [void](Click-Window $lrCtl)
    Start-Sleep -Milliseconds 150
    [void][Bred4Win]::PostMessageW($lrCtl, 0x0100, [IntPtr]0x22,
                                   [IntPtr]::Zero)
    Start-Sleep -Milliseconds 300
    Step 's3-margins-keys' ((Get-CtlText $pageCtl) -eq $pageBefore) `
        ("page stayed '{0}'" -f $pageBefore)

    # Enter commits instead of opening the classic print dialog.
    [void](Click-Window $lrCtl)
    Start-Sleep -Milliseconds 150
    [void](Set-CtlText $lrCtl '35')
    [void](Set-CtlText $tbCtl '25')
    [void][Bred4Win]::PostMessageW($lrCtl, 0x0100, [IntPtr]0x0D,
                                   [IntPtr]::Zero)
    Start-Sleep -Milliseconds 900
    Step 's3-margins-enter' (((Get-CtlText $lrCtl) -eq '35') -and
        ((Get-CtlText $tbCtl) -eq '25') -and ([Bred4Win]::IsWindow($dlg))) `
        'Enter committed 35/25, print window alive'

    # Out of range clamps to 50 and the value lands in settings.ini.
    [void](Click-Window $lrCtl)
    Start-Sleep -Milliseconds 150
    [void](Set-CtlText $lrCtl '99')
    [void](Click-Window $pageCtl)
    Start-Sleep -Milliseconds 900
    $clamped = (Get-CtlText $lrCtl) -eq '50'
    $iniNow = ''
    if (Test-Path $Ini) { $iniNow = Get-Content $Ini -Raw }
    $persisted = ($iniNow -match 'print_margin_x_mm=50') -and
                 ($iniNow -match 'print_margin_y_mm=25')
    Step 's3-margins-clamp-persist' ($clamped -and $persisted) `
        ("clamp={0} persisted={1}" -f $clamped, $persisted)

    # Back to the defaults for the rest of the run.
    [void](Click-Window $lrCtl)
    Start-Sleep -Milliseconds 150
    [void](Set-CtlText $lrCtl '20')
    [void](Set-CtlText $tbCtl '15')
    [void](Click-Window $pageCtl)
    Start-Sleep -Milliseconds 700
    if ($printers.Count -eq 0) {
        $syntax = Get-ChildById $dlg 2186
        [void](Click-Window $syntax)
        $script:methods += 's3: Syntax colors checkbox via real click'
        Start-Sleep -Milliseconds 300
    }
    [void](Click-Window (Get-ChildById $dlg 2))
    if (-not (Wait-Gone $procId $dlg 6000)) {
        Step 's3-close' $false 'warm-up close timeout'
        return
    }
    Start-Sleep -Milliseconds 300

    $before = Get-GuiCounts $procId
    $handlesBefore = (Get-Process -Id $procId).HandleCount
    $opened = 0
    $cycleCounts = @()
    for ($i = 1; $i -le 5; $i++) {
        Post-Cmd $hwnd 204 | Out-Null
        $dlg = Wait-AppWindow $procId '#32770' '^Print$' 10000
        if ($dlg -eq [IntPtr]::Zero) { break }
        $opened++
        [void](Click-Window (Get-ChildById $dlg 2))
        if (-not (Wait-Gone $procId $dlg 6000)) {
            Step 's3-close' $false ("cycle={0} close timeout" -f $i)
            return
        }
        Start-Sleep -Milliseconds 250
        $c = Get-GuiCounts $procId
        $cycleCounts += @{ cycle = $i
                           handles = (Get-Process -Id $procId).HandleCount
                           gdi = $c.gdi }
    }
    Step 's3-window' ($opened -eq 5 -and $previewOk) `
        ("cycles={0} preview={1} total='{2}'" -f $opened, $previewOk,
         $script:extra.print_total)

    $handlesAfter = (Get-Process -Id $procId).HandleCount
    $after = Get-GuiCounts $procId
    $dH = $handlesAfter - $handlesBefore
    $dG = $after.gdi - $before.gdi
    $script:extra.print_counts = @{ handles_before = $handlesBefore
                                    handles_after = $handlesAfter
                                    gdi_before = $before.gdi
                                    gdi_after = $after.gdi
                                    cycles = $cycleCounts }
    Step 's3-leak' ($dH -le 4 -and $dG -le 4) `
        ("dHandle={0} dGdi={1}" -f $dH, $dG)

    if ($printers.Count -eq 0) {
        Step 's3-job' $true 'skipped: no printer in the golden image'
        $script:extra.s3_job = 'skipped: no printer'
    } else {
        $name = $printers[0].Name
        $pdf = Join-Path $OutDir 's3-job.pdf'
        Remove-Item $pdf -Force -ErrorAction SilentlyContinue
        $output = & $Exe --print $Doc --printer $name --out $pdf 2>&1 |
                  Out-String
        $code = $LASTEXITCODE
        $size = if (Test-Path $pdf) { (Get-Item $pdf).Length } else { 0 }
        Step 's3-job' ($code -eq 0 -and $size -gt 0) `
            ("printer='{0}' exit={1} pdf={2}" -f $name, $code, $size)
        $script:extra.s3_job = @{ printer = $name; exit = $code
                                  pdf_bytes = $size
                                  output = $output.Trim() }
    }
}

# ---------------------------------------------------------------- S4
function Invoke-S4($app) {
    $hwnd = $app.hwnd
    $before = Get-MenuChecked $hwnd 503
    Post-Cmd $hwnd 503 | Out-Null
    $script:methods += 's4: View/Line Numbers via WM_COMMAND 503'
    Start-Sleep -Milliseconds 1000
    $after = Get-MenuChecked $hwnd 503
    $toggled = ($after -ne $before)
    $iniText = if (Test-Path $Ini) { [IO.File]::ReadAllText($Ini) } else { '' }
    $hasKeys = ($iniText -match 'print_syntax_colors') -and
               ($iniText -match 'print_page_numbers')
    $linesKey = $iniText -match 'show_line_numbers\s*=\s*(\d)'
    $savedValue = if ($linesKey) { $matches[1] } else { '?' }
    $wantValue = if ($after) { '1' } else { '0' }
    Step 's4-settings' ($toggled -and $hasKeys -and ($savedValue -eq $wantValue)) `
        ("checked={0}->{1} iniLines={2} printKeys={3}" -f
         $before, $after, $savedValue, $hasKeys)

    $code = Close-App $app
    Step 's4-close1' ($code -eq 0) ("exit={0}" -f $code)

    $app2 = Start-App
    Step 's4-restart' ($app2.hwnd -ne [IntPtr]::Zero) `
        ("hwnd=0x{0:X}" -f $app2.hwnd.ToInt64())
    if ($app2.hwnd -eq [IntPtr]::Zero) { return $app2 }
    $persisted = (Get-MenuChecked $app2.hwnd 503) -eq $after
    Step 's4-persist' $persisted `
        ("checked={0} expected={1}" -f
         (Get-MenuChecked $app2.hwnd 503), $after)
    Shot 's4-restart'
    return $app2
}

# ---------------------------------------------------------------- S6
function Get-ToolbarState([IntPtr]$main) {
    $tb = @(Get-Descendants $main |
            Where-Object { $_.cls -eq 'ToolbarWindow32' }) |
          Select-Object -First 1
    if (-not $tb) { return $null }
    $r = New-Object Bred4Rect
    $ok = [Bred4Win]::GetWindowRect($tb.hwnd, [ref]$r)
    $count = [Bred4Win]::SendMessageW($tb.hwnd, 0x0418, [IntPtr]::Zero,
                                      [IntPtr]::Zero)
    return [pscustomobject]@{
        hwnd = $tb.hwnd
        visible = $tb.visible
        enabled = $tb.enabled
        rect = ('{0},{1},{2},{3}' -f $r.Left, $r.Top, $r.Right, $r.Bottom)
        width = ($r.Right - $r.Left)
        height = ($r.Bottom - $r.Top)
        buttons = [int]$count
    }
}
function Set-SystemTheme([bool]$dark) {
    $key = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize'
    if (-not (Test-Path $key)) { New-Item -Path $key -Force | Out-Null }
    $light = if ($dark) { 0 } else { 1 }
    Set-ItemProperty -Path $key -Name 'AppsUseLightTheme' -Value $light `
        -Type DWord
    Set-ItemProperty -Path $key -Name 'SystemUsesLightTheme' -Value $light `
        -Type DWord
    $res = [IntPtr]::Zero
    [void][Bred4Win]::SendMessageTimeoutW([IntPtr]0xFFFF, 0x001A,
        [IntPtr]::Zero, 'ImmersiveColorSet', 2, 5000, [ref]$res)
}
function Invoke-S6($app) {
    $hwnd = $app.hwnd
    [void][Bred4Win]::SetForegroundWindow($hwnd)
    Start-Sleep -Milliseconds 800
    $before = Get-ToolbarState $hwnd
    $script:extra.s6_before = $before
    Shot 's6-before-light'
    $okBefore = $before -and $before.visible -and $before.width -gt 0 -and
                $before.height -gt 0 -and $before.buttons -gt 0
    Step 's6-before' $okBefore ("toolbar={0} size={1}x{2} buttons={3}" -f
         $before.hwnd, $before.width, $before.height, $before.buttons)

    Set-SystemTheme $true
    Start-Sleep -Milliseconds 2000
    $dark = Get-ToolbarState $hwnd
    $script:extra.s6_dark = $dark
    Shot 's6-after-dark'
    $okDark = $dark -and $dark.visible -and $dark.width -gt 0 -and
              $dark.height -gt 0 -and ($dark.hwnd -eq $before.hwnd) -and
              ($dark.buttons -eq $before.buttons) -and
              [Bred4Win]::IsWindow($hwnd)
    Step 's6-dark' $okDark ("hwnd={0} same={1} size={2}x{3} buttons={4}" -f
         $dark.hwnd, ($dark.hwnd -eq $before.hwnd), $dark.width, $dark.height,
         $dark.buttons)

    Set-SystemTheme $false
    Start-Sleep -Milliseconds 2000
    $light = Get-ToolbarState $hwnd
    $script:extra.s6_light = $light
    Shot 's6-after-light'
    $okLight = $light -and $light.visible -and $light.width -gt 0 -and
               $light.height -gt 0 -and ($light.hwnd -eq $before.hwnd) -and
               ($light.buttons -eq $before.buttons) -and
               [Bred4Win]::IsWindow($hwnd)
    Step 's6-light' $okLight ("hwnd={0} same={1} size={2}x{3} buttons={4}" -f
         $light.hwnd, ($light.hwnd -eq $before.hwnd), $light.width,
         $light.height, $light.buttons)
}

# ---------------------------------------------------------------- S7
function Invoke-S7($app) {
    $hwnd = $app.hwnd
    [void][Bred4Win]::SetForegroundWindow($hwnd)
    $pane = @(Get-Descendants $hwnd | Where-Object {
        $_.cls -eq 'Bred4EditCtrl' -and $_.visible }) |
        Select-Object -First 1
    Step 's7-pane' ($pane -ne $null) ("pane={0}" -f $(
        if ($pane) { $pane.hwnd } else { 'none' }))
    if (-not $pane) { return }

    [void][Bred4Win]::PostMessageW($pane.hwnd, 0x0102, [IntPtr]0x78,
                                   [IntPtr]1)
    $w = $null
    $dirty = $false
    for ($i = 0; $i -lt 30 -and -not $dirty; $i++) {
        Start-Sleep -Milliseconds 100
        $w = @(Get-AppWindows $app.proc.Id 'Bred4MainWnd') |
             Select-Object -First 1
        if ($w) { $dirty = $w.title.Contains('*') }
    }
    Step 's7-dirty' $dirty ("title={0}" -f $(
        if ($w) { $w.title } else { '' }))

    $q1 = [int][Bred4Win]::SendMessageW($hwnd, 0x0011, [IntPtr]::Zero,
                                        [IntPtr]::Zero)
    Step 's7-query-blocked' ($q1 -eq 0) ("query={0}" -f $q1)

    $blocked = $false
    for ($i = 0; $i -lt 20 -and -not $blocked; $i++) {
        Start-Sleep -Milliseconds 100
        if (Test-Path $Log) {
            $blocked = (Get-Content $Log -Raw) -match 'endsession: blocked'
        }
    }
    Step 's7-log-blocked' $blocked 'endsession: blocked'

    Post-Cmd $hwnd 202 | Out-Null
    $w2 = $null
    $clean = $false
    for ($i = 0; $i -lt 30 -and -not $clean; $i++) {
        Start-Sleep -Milliseconds 100
        $w2 = @(Get-AppWindows $app.proc.Id 'Bred4MainWnd') |
              Select-Object -First 1
        if ($w2) { $clean = -not $w2.title.Contains('*') }
    }
    Step 's7-saved' $clean ("title={0}" -f $(
        if ($w2) { $w2.title } else { '' }))

    $q2 = [int][Bred4Win]::SendMessageW($hwnd, 0x0011, [IntPtr]::Zero,
                                        [IntPtr]::Zero)
    Step 's7-query-allowed' ($q2 -eq 1) ("query={0}" -f $q2)
    Shot 's7-after-save'
}

# ---------------------------------------------------------------- S8
# Color emoji must stay inside their 2-cell slots: the renderer logs the
# fit transform, the screenshot shows whole glyphs (no flat right edge).
function Invoke-S8($app) {
    $emoji = Join-Path $AppDir 'emoji.txt'
    $foo3 = Join-Path $AppDir 'foo3.txt'
    $missing = @(@($emoji, $foo3) | Where-Object { -not (Test-Path $_) })
    if ($missing.Count -gt 0) {
        Step 's8-files' $false ($missing -join ', ')
        return $app
    }
    if ($app -and $app.proc -and -not $app.proc.HasExited) {
        $code = Close-App $app
        Step 's8-close-smoke' ($code -eq 0) ("exit={0}" -f $code)
        Start-Sleep -Milliseconds 800
    }
    Remove-Item $Log -Force -ErrorAction SilentlyContinue

    $app = Start-AppEx $emoji
    if ($app.hwnd -eq [IntPtr]::Zero) {
        Step 's8-open-emoji' $false 'main window not found'
        Shot 's8-emoji-fail'
        return $app
    }
    Step 's8-open-emoji' $true ("hwnd=0x{0:X}" -f $app.hwnd.ToInt64())
    [void][Bred4Win]::SetForegroundWindow($app.hwnd)
    Start-Sleep -Milliseconds 700
    Shot 's8-emoji'

    # The running app keeps its log open: close it before reading.
    $code = Close-App $app
    Step 's8-close-emoji' ($code -eq 0) ("exit={0}" -f $code)
    Start-Sleep -Milliseconds 800

    $logText = if (Test-Path $Log) { Get-Content $Log -Raw } else { '' }
    Step 's8-target-d3d' ($logText -match 'render: target=d3d') 'D3D color target'
    Step 's8-emoji-font' ($logText -match "font slot 3: 'Segoe UI Emoji'") `
        'emoji slot font'
    Step 's8-fit-log' ($logText -match 'color: run [\d.]+ -> [\d.]+ px \(scale [\d.]+\)') `
        'fit transform logged'

    $app = Start-AppEx $foo3
    if ($app.hwnd -eq [IntPtr]::Zero) {
        Step 's8-open-foo3' $false 'main window not found'
        return $app
    }
    Step 's8-open-foo3' $true ("hwnd=0x{0:X}" -f $app.hwnd.ToInt64())
    [void][Bred4Win]::SetForegroundWindow($app.hwnd)
    Start-Sleep -Milliseconds 700
    Shot 's8-foo3'

    # The monochrome target (HwndRT/Win7-like) must fit the same way through
    # the plain glyph run: force renderer=d2d in settings and repeat. Segoe
    # UI Symbol lacks U+1FAE0, so that cluster falls back to a 1.37 em font
    # and the mono fit has to scale it (logged).
    $code = Close-App $app
    Step 's8-close-foo3' ($code -eq 0) ("exit={0}" -f $code)
    Start-Sleep -Milliseconds 800
    New-Item -ItemType Directory -Path (Split-Path $Ini -Parent) -Force |
        Out-Null
    Set-Content -Path $Ini -Encoding ASCII `
        -Value "version=1`r`n[settings]`r`nrenderer=d2d"
    Remove-Item $Log -Force -ErrorAction SilentlyContinue
    $monoDoc = Join-Path $AppDir 'emoji_mono.txt'
    [IO.File]::WriteAllBytes($monoDoc, [byte[]]@(
        0xF0, 0x9F, 0xAB, 0xA0, 0x0D, 0x0A))

    $app = Start-AppEx $monoDoc
    if ($app.hwnd -eq [IntPtr]::Zero) {
        Step 's8-open-mono' $false 'main window not found'
        Remove-Item $Ini -Force -ErrorAction SilentlyContinue
        return $app
    }
    Step 's8-open-mono' $true ("hwnd=0x{0:X}" -f $app.hwnd.ToInt64())
    [void][Bred4Win]::SetForegroundWindow($app.hwnd)
    Start-Sleep -Milliseconds 700
    Shot 's8-emoji-mono'

    $code = Close-App $app
    Step 's8-close-mono' ($code -eq 0) ("exit={0}" -f $code)
    Start-Sleep -Milliseconds 800
    $logText = if (Test-Path $Log) { Get-Content $Log -Raw } else { '' }
    Step 's8-mono-target' ($logText -match 'render: target=d2d') `
        'D2D mono target'
    Step 's8-mono-font' ($logText -match "font slot 3: 'Segoe UI Symbol'") `
        'mono emoji font'
    Step 's8-mono-fit-log' ($logText -match 'color: run [\d.]+ -> [\d.]+ px \(scale [\d.]+\)') `
        'mono fit logged'
    Remove-Item $Ini -Force -ErrorAction SilentlyContinue

    # Default target again: the main close/log checks run on this instance.
    Remove-Item $Log -Force -ErrorAction SilentlyContinue
    $app = Start-AppEx $emoji
    if ($app.hwnd -eq [IntPtr]::Zero) {
        Step 's8-reopen' $false 'main window not found'
        return $app
    }
    Step 's8-reopen' $true ("hwnd=0x{0:X}" -f $app.hwnd.ToInt64())
    return $app
}

# ---------------------------------------------------------------- main
$app = $null
try {
    Step 'exe' (Test-Path $Exe) $Exe
    if (-not (Test-Path $Exe)) { Save-Result }

    if (Want 'S3') {
        $env:BRED4_PRINT_BACKEND = 'gdi'
        $env:BRED4_LOG = 'info'
        $script:methods += 's3: BRED4_PRINT_BACKEND=gdi for the process'
    }
    if (Want 'S7') {
        New-Item -ItemType Directory -Path $script:s7_ro -Force | Out-Null
        icacls $script:s7_ro /deny "$($env:USERNAME):(W)" | Out-Null
        $env:BRED4_RECOVERY_DIR = $script:s7_ro
        $env:BRED4_LOG = 'info'
    }
    Remove-Item $Log -Force -ErrorAction SilentlyContinue
    $app = Start-App
    if ($app.hwnd -eq [IntPtr]::Zero) {
        $wins = @(Get-AppWindows $app.proc.Id)
        $script:extra.windows = @($wins | ForEach-Object {
            @{ cls = $_.cls; title = $_.title; visible = $_.visible } })
        Step 'start' $false 'main window not found'
        Shot 'start-fail'
        Save-Result
    }
    $script:extra.pid = $app.proc.Id
    $script:extra.hwnd = ('0x{0:X}' -f $app.hwnd.ToInt64())
    Step 'start' $true ("pid={0} hwnd={1}" -f $app.proc.Id, $script:extra.hwnd)
    Shot 'start'

    if (Want 'S1') { Invoke-S1 $app }
    if (Want 'S2') {
        Invoke-S2 $app
        Close-FindWidget $app.proc.Id
    }
    if (Want 'S3') { Invoke-S3 $app }

    if (Want 'S4') {
        $app = Invoke-S4 $app
    }
    if (Want 'S6') { Invoke-S6 $app }
    if (Want 'S7') { Invoke-S7 $app }
    if (Want 'S8') { $app = Invoke-S8 $app }

    $code = Close-App $app
    Step 'close' ($code -eq 0) ("exit={0}" -f $code)
    Start-Sleep -Milliseconds 800

    $logText = if (Test-Path $Log) { Get-Content $Log -Raw } else { '' }
    $flo = $logText -match 'flo exit: 0'
    $leak = $logText -match 'LEAK'
    $script:extra.log = @{ path = $Log; flo_exit = $flo; leak = $leak }
    Step 'log-flo' $flo 'flo exit: 0'
    Step 'log-leak' (-not $leak) 'no LEAK'
    Save-Result
} catch {
    Step 'driver' $false $_.Exception.Message
    Save-Result
} finally {
    if ($app -and $app.proc -and -not $app.proc.HasExited) {
        if ($app.hwnd -ne [IntPtr]::Zero) {
            [void][Bred4Win]::PostMessageW($app.hwnd, 0x0010, [IntPtr]::Zero,
                                           [IntPtr]::Zero)
            [void]$app.proc.WaitForExit(5000)
        }
        if (-not $app.proc.HasExited) {
            Stop-Process -Id $app.proc.Id -Force -ErrorAction SilentlyContinue
        }
    }
    if (Want 'S7') {
        if ($script:s7_env) { $env:BRED4_RECOVERY_DIR = $script:s7_env }
        else {
            Remove-Item Env:\BRED4_RECOVERY_DIR -ErrorAction SilentlyContinue
        }
        if (Test-Path $script:s7_ro) {
            icacls $script:s7_ro /remove:d "$($env:USERNAME)" | Out-Null
            Remove-Item $script:s7_ro -Recurse -Force `
                -ErrorAction SilentlyContinue
        }
    }
    if ($script:s7_log_env) { $env:BRED4_LOG = $script:s7_log_env }
    else { Remove-Item Env:\BRED4_LOG -ErrorAction SilentlyContinue }
    if ($script:s7_log_file_env) { $env:BRED4_LOG_FILE = $script:s7_log_file_env }
    else { Remove-Item Env:\BRED4_LOG_FILE -ErrorAction SilentlyContinue }
}
