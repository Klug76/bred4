# bred4 GUI acceptance driver (runs in the guest's interactive session).
# Scenarios: S1 menus, S2 Replace All, S3 print window, S4 settings, S5 exit,
# S6 live system theme switch + toolbar survival, S7 end-session block,
# S8 color emoji fitted into the 2-cell slot, S9 elevated save,
# S10 periodic recovery (crash restore, undo-to-clean, Don't Save,
# second instance), S11 word delete (Ctrl+Del after indentation,
# Ctrl+Backspace after punctuation), S12 find highlight overlay
# (light/dark fills, combo text visibility across live theme switches,
# counter, clearing on close).
# S9/S10 run alone (-Scenarios S9|S10).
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
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr h, uint cmd);
    [DllImport("user32.dll")] public static extern int GetWindowLong(IntPtr h, int idx);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")]
    public static extern void mouse_event(uint f, uint dx, uint dy, uint d, UIntPtr e);
    [DllImport("user32.dll")]
    public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern uint GetGuiResources(IntPtr p, uint flags);
    [DllImport("kernel32.dll")]
    public static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
    [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
    [StructLayout(LayoutKind.Sequential)]
    public struct Bred4ComboInfo {
        public int cbSize; public Bred4Rect rcItem; public Bred4Rect rcButton;
        public int stateButton; public IntPtr hwndCombo, hwndItem, hwndList;
    }
    [DllImport("user32.dll")]
    public static extern bool GetComboBoxInfo(IntPtr h,
        ref Bred4ComboInfo info);
}
'@
}

if (-not ('Bred4Pixel' -as [type])) {
    Add-Type -ReferencedAssemblies 'System.Drawing' -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public static class Bred4Pixel {
    // Counts pixels within +-tol of RGB inside a screen-space rectangle.
    public static int Count(string path, int x0, int y0, int x1, int y1,
                            int r, int g, int b, int tol) {
        using (var src = new Bitmap(path)) {
            var all = new Rectangle(0, 0, src.Width, src.Height);
            using (var bmp = src.Clone(all, PixelFormat.Format32bppArgb)) {
                var data = bmp.LockBits(all, ImageLockMode.ReadOnly,
                                        PixelFormat.Format32bppArgb);
                try {
                    int stride = data.Stride;
                    byte[] buf = new byte[stride * data.Height];
                    Marshal.Copy(data.Scan0, buf, 0, buf.Length);
                    int lx = Math.Max(0, x0);
                    int hx = Math.Min(bmp.Width - 1, x1);
                    int ly = Math.Max(0, y0);
                    int hy = Math.Min(bmp.Height - 1, y1);
                    int n = 0;
                    for (int y = ly; y <= hy; y++) {
                        int row = y * stride;
                        for (int x = lx; x <= hx; x++) {
                            int i = row + x * 4;
                            if (Math.Abs(buf[i] - b) <= tol &&
                                Math.Abs(buf[i + 1] - g) <= tol &&
                                Math.Abs(buf[i + 2] - r) <= tol) n++;
                        }
                    }
                    return n;
                } finally {
                    bmp.UnlockBits(data);
                }
            }
        }
    }

    // Counts pixels that differ from the region's dominant luminance by more
    // than delta: text ink against a flat control background.
    public static int Contrast(string path, int x0, int y0, int x1, int y1,
                               int delta) {
        using (var src = new Bitmap(path)) {
            var all = new Rectangle(0, 0, src.Width, src.Height);
            using (var bmp = src.Clone(all, PixelFormat.Format32bppArgb)) {
                var data = bmp.LockBits(all, ImageLockMode.ReadOnly,
                                        PixelFormat.Format32bppArgb);
                try {
                    int stride = data.Stride;
                    byte[] buf = new byte[stride * data.Height];
                    Marshal.Copy(data.Scan0, buf, 0, buf.Length);
                    int lx = Math.Max(0, x0);
                    int hx = Math.Min(bmp.Width - 1, x1);
                    int ly = Math.Max(0, y0);
                    int hy = Math.Min(bmp.Height - 1, y1);
                    int w = hx - lx + 1;
                    int h = hy - ly + 1;
                    if (w <= 0 || h <= 0) return 0;
                    int[] lum = new int[w * h];
                    int[] hist = new int[256];
                    int k = 0;
                    for (int y = ly; y <= hy; y++) {
                        int row = y * stride;
                        for (int x = lx; x <= hx; x++) {
                            int i = row + x * 4;
                            int L = (buf[i + 2] * 299 + buf[i + 1] * 587 +
                                     buf[i] * 114) / 1000;
                            lum[k++] = L;
                            hist[L]++;
                        }
                    }
                    int mode = 0;
                    for (int i = 1; i < 256; i++) {
                        if (hist[i] > hist[mode]) mode = i;
                    }
                    int n = 0;
                    for (k = 0; k < lum.Length; k++) {
                        if (Math.Abs(lum[k] - mode) > delta) n++;
                    }
                    return n;
                } finally {
                    bmp.UnlockBits(data);
                }
            }
        }
    }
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
# Real key events: modifiers are read via GetKeyState, so posted
# WM_KEYDOWN would look like a bare key.
function Send-Key([int]$vk) {
    [Bred4Win]::keybd_event([byte]$vk, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 40
    [Bred4Win]::keybd_event([byte]$vk, 0, 2, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 120
}
function Send-CtrlKey([int]$vk) {
    [Bred4Win]::keybd_event(0x11, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 60
    [Bred4Win]::keybd_event([byte]$vk, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 40
    [Bred4Win]::keybd_event([byte]$vk, 0, 2, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 60
    [Bred4Win]::keybd_event(0x11, 0, 2, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 150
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

# ---------------------------------------------------------------- S9
function Get-AllTopWindows {
    $script:topWins = @()
    $cb = [Bred4Win+EnumWindowsProc]{
        param($h, $l)
        $wpid = [uint32]0
        [void][Bred4Win]::GetWindowThreadProcessId($h, [ref]$wpid)
        $c = New-Object System.Text.StringBuilder 128
        [void][Bred4Win]::GetClassNameW($h, $c, 128)
        $txt = New-Object System.Text.StringBuilder 512
        [void][Bred4Win]::GetWindowTextW($h, $txt, 512)
        $script:topWins += [pscustomobject]@{
            hwnd = $h; pid = [int]$wpid; cls = $c.ToString()
            title = $txt.ToString()
            visible = [Bred4Win]::IsWindowVisible($h)
            enabled = [Bred4Win]::IsWindowEnabled($h)
        }
        return $true
    }
    [void][Bred4Win]::EnumWindows($cb, [IntPtr]::Zero)
    return $script:topWins
}
function Get-DialogInfo([IntPtr]$dlg) {
    $names = @()
    $buttons = @()
    $focusedNames = @()
    $uiaOk = $false
    $uiaErr = ''
    try {
        if (-not ('System.Windows.Automation.AutomationElement' -as [type])) {
            Add-Type -AssemblyName UIAutomationClient
            Add-Type -AssemblyName UIAutomationTypes
        }
        $root = [System.Windows.Automation.AutomationElement]::FromHandle($dlg)
        if ($root) {
            $all = $root.FindAll(
                [System.Windows.Automation.TreeScope]::Descendants,
                [System.Windows.Automation.Condition]::TrueCondition)
            for ($i = 0; $i -lt $all.Count; $i++) {
                $e = $all.Item($i)
                $n = [string]$e.Current.Name
                if ($n -ne '') {
                    $names += $n
                    if ([bool]$e.Current.HasKeyboardFocus) {
                        $focusedNames += $n
                    }
                }
            }
            $uiaOk = $true
        }
    } catch { $uiaErr = $_.Exception.Message }
    foreach ($d in @(Get-Descendants $dlg)) {
        if ($d.text -ne '' -and ($names -notcontains $d.text)) {
            $names += $d.text
        }
        if ($d.cls -eq 'Button' -and $d.text -ne '') {
            $r = New-Object Bred4Rect
            $hasRect = [Bred4Win]::GetWindowRect($d.hwnd, [ref]$r)
            $buttons += [pscustomobject]@{
                name = $d.text
                hwnd = $d.hwnd
                cx = if ($hasRect) { [int](($r.Left + $r.Right) / 2) } else { 0 }
                cy = if ($hasRect) { [int](($r.Top + $r.Bottom) / 2) } else { 0 }
                left = if ($hasRect) { $r.Left } else { 0 }
                top = if ($hasRect) { $r.Top } else { 0 }
                right = if ($hasRect) { $r.Right } else { 0 }
                bottom = if ($hasRect) { $r.Bottom } else { 0 }
                enabled = [bool]$d.enabled
                visible = [bool]$d.visible
                focused = ($focusedNames -contains $d.text)
            }
        }
    }
    return [pscustomobject]@{
        names = $names; buttons = $buttons; uia = $uiaOk; error = $uiaErr
        text = ($names -join "`n")
    }
}
function Get-Bred4Pids {
    return @(Get-Process -Name bred4 -ErrorAction SilentlyContinue |
             ForEach-Object { $_.Id })
}
function Get-TopSnapshot {
    $list = @()
    foreach ($w in @(Get-AllTopWindows)) {
        $list += ("{0}:{1}:{2}:{3}:{4}" -f $w.pid, $w.cls, $w.title,
                  $w.visible, ('0x{0:X}' -f $w.hwnd.ToInt64()))
    }
    return $list
}
function Click-TaskButton([IntPtr]$dlg, [string]$label, [int]$fallbackId) {
    $info = Get-DialogInfo $dlg
    $btn = @($info.buttons | Where-Object { $_.name -eq $label }) |
           Select-Object -First 1
    if (-not $btn) {
        $btn = @($info.buttons | Where-Object { $_.name -like "*$label*" }) |
               Select-Object -First 1
    }
    $cx = 0
    $cy = 0
    if ($btn -and $btn.cx -gt 0 -and $btn.cy -gt 0) {
        $cx = $btn.cx
        $cy = $btn.cy
    } else {
        $native = @(Get-Descendants $dlg | Where-Object {
            $_.cls -eq 'Button' -and $_.text -eq $label }) |
            Select-Object -First 1
        if ($native) {
            $r = New-Object Bred4Rect
            if ([Bred4Win]::GetWindowRect($native.hwnd, [ref]$r)) {
                $cx = [int](($r.Left + $r.Right) / 2)
                $cy = [int](($r.Top + $r.Bottom) / 2)
            }
        }
    }
    if ($cx -gt 0 -and $cy -gt 0) {
        for ($i = 0; $i -lt 3; $i++) {
            [void][Bred4Win]::SetForegroundWindow($dlg)
            Start-Sleep -Milliseconds 150
            [void][Bred4Win]::SetCursorPos($cx, $cy)
            Start-Sleep -Milliseconds 80
            [Bred4Win]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
            Start-Sleep -Milliseconds 60
            [Bred4Win]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)
            Start-Sleep -Milliseconds 350
            if (-not [Bred4Win]::IsWindow($dlg) -or
                -not [Bred4Win]::IsWindowVisible($dlg)) {
                return ("mouse@{0},{1}" -f $cx, $cy)
            }
        }
    }
    [void][Bred4Win]::SendMessageW($dlg, 0x0466, [IntPtr]$fallbackId,
                                   [IntPtr]::Zero)
    Start-Sleep -Milliseconds 250
    return ("tdm@{0},{1}" -f $cx, $cy)
}
function Wait-AppDialog([int]$procId, [int]$timeoutMs) {
    $deadline = (Get-Date).AddMilliseconds($timeoutMs)
    do {
        foreach ($w in @(Get-AllTopWindows)) {
            if ($w.pid -eq $procId -and $w.cls -eq '#32770' -and
                $w.title -eq 'Bred4' -and $w.visible) { return $w }
        }
        Start-Sleep -Milliseconds 100
    } while ((Get-Date) -lt $deadline)
    return $null
}
function Wait-SaveDialog([int]$parentPid, [int]$timeoutMs) {
    $deadline = (Get-Date).AddMilliseconds($timeoutMs)
    do {
        foreach ($w in @(Get-AllTopWindows)) {
            if ($w.cls -eq '#32770' -and $w.title -eq 'Bred4' -and $w.visible) {
                if ($w.pid -eq $parentPid) {
                    if ([Bred4Win]::GetDlgItem($w.hwnd, 1001) -ne
                        [IntPtr]::Zero) { continue }
                    return [pscustomobject]@{ kind = 'first'; win = $w }
                }
                $p = Get-Process -Id $w.pid -ErrorAction SilentlyContinue
                if ($p -and $p.ProcessName -eq 'bred4') {
                    return [pscustomobject]@{ kind = 'child'; win = $w }
                }
            }
        }
        Start-Sleep -Milliseconds 100
    } while ((Get-Date) -lt $deadline)
    return [pscustomobject]@{ kind = ''; win = $null }
}
function Wait-WindowClosed([IntPtr]$hwnd, [int]$timeoutMs) {
    $deadline = (Get-Date).AddMilliseconds($timeoutMs)
    do {
        if (-not [Bred4Win]::IsWindow($hwnd)) { return $true }
        if (-not [Bred4Win]::IsWindowVisible($hwnd)) { return $true }
        Start-Sleep -Milliseconds 100
    } while ((Get-Date) -lt $deadline)
    return $false
}
function Wait-OnlyBred4Pid([int]$keepPid, [int]$timeoutMs) {
    $deadline = (Get-Date).AddMilliseconds($timeoutMs)
    do {
        $others = @(Get-Process -Name bred4 -ErrorAction SilentlyContinue |
                    Where-Object { $_.Id -ne $keepPid })
        if ($others.Count -eq 0) { return $true }
        Start-Sleep -Milliseconds 100
    } while ((Get-Date) -lt $deadline)
    return $false
}
function Wait-NoBred4([int]$timeoutMs) {
    $deadline = (Get-Date).AddMilliseconds($timeoutMs)
    do {
        $ps = @(Get-Process -Name bred4 -ErrorAction SilentlyContinue)
        if ($ps.Count -eq 0) { return $true }
        Start-Sleep -Milliseconds 100
    } while ((Get-Date) -lt $deadline)
    return $false
}
function Wait-DirtyState([int]$procId, [bool]$dirty, [int]$timeoutMs) {
    $deadline = (Get-Date).AddMilliseconds($timeoutMs)
    do {
        $w = @(Get-AppWindows $procId 'Bred4MainWnd') | Select-Object -First 1
        if ($w -and ($w.title.Contains('*') -eq $dirty)) { return $true }
        Start-Sleep -Milliseconds 100
    } while ((Get-Date) -lt $deadline)
    return $false
}
function Get-MainTitle([int]$procId) {
    $w = @(Get-AppWindows $procId 'Bred4MainWnd') | Select-Object -First 1
    if ($w) { return $w.title }
    return ''
}
function Wait-NewMainWindow([int[]]$oldPids, [int]$timeoutMs) {
    $deadline = (Get-Date).AddMilliseconds($timeoutMs)
    do {
        foreach ($w in @(Get-AllTopWindows)) {
            if ($w.cls -eq 'Bred4MainWnd' -and $w.visible -and
                ($oldPids -notcontains $w.pid)) { return $w }
        }
        Start-Sleep -Milliseconds 150
    } while ((Get-Date) -lt $deadline)
    return $null
}
function Get-EditPane([IntPtr]$hwnd) {
    return @(Get-Descendants $hwnd | Where-Object {
        $_.cls -eq 'Bred4EditCtrl' -and $_.visible }) | Select-Object -First 1
}
function Test-BytesEqual([byte[]]$a, [byte[]]$b) {
    if ($a.Length -ne $b.Length) { return $false }
    for ($i = 0; $i -lt $a.Length; $i++) {
        if ($a[$i] -ne $b[$i]) { return $false }
    }
    return $true
}
function Start-LimitedBred4([string]$target, [string]$logFile,
                            [string]$launcher, [string]$taskName) {
    $oldPids = @(Get-Process -Name bred4 -ErrorAction SilentlyContinue |
                  ForEach-Object { $_.Id })
    Unregister-ScheduledTask -TaskName $taskName -Confirm:$false `
        -ErrorAction SilentlyContinue
    $arg = ('-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass ' +
            '-File "{0}" -Target "{1}" -LogFile "{2}"') -f
           $launcher, $target, $logFile
    $action = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument $arg
    $principal = New-ScheduledTaskPrincipal -UserId $env:USERNAME `
        -LogonType Interactive -RunLevel Limited
    Register-ScheduledTask -TaskName $taskName -Action $action `
        -Principal $principal -Force | Out-Null
    Start-ScheduledTask -TaskName $taskName
    return (Wait-NewMainWindow -oldPids $oldPids -timeoutMs 15000)
}
function Close-S9App([int]$procId, [IntPtr]$hwnd, [string]$discardLabel) {
    [void][Bred4Win]::PostMessageW($hwnd, 0x0010, [IntPtr]::Zero,
                                   [IntPtr]::Zero)
    Start-Sleep -Milliseconds 400
    if (-not (Get-Process -Id $procId -ErrorAction SilentlyContinue)) {
        return $true
    }
    $dlg = Wait-AppDialog $procId 2500
    if ($dlg) {
        [void](Click-TaskButton -dlg $dlg.hwnd -label $discardLabel `
              -fallbackId 105)
        [void](Wait-WindowClosed $dlg.hwnd 3000)
    }
    $deadline = (Get-Date).AddSeconds(8)
    while ((Get-Date) -lt $deadline) {
        if (-not (Get-Process -Id $procId -ErrorAction SilentlyContinue)) {
            return $true
        }
        Start-Sleep -Milliseconds 150
    }
    return $false
}
function Invoke-S9 {
    $protDir = 'C:\Program Files\Bred4ElevTest'
    $target = Join-Path $protDir 'target.txt'
    $launcher = Join-Path $AppDir 's9_launch.ps1'
    $taskName = 'Bred4ElevS9'
    $log = $Log
    $initial = [Text.Encoding]::ASCII.GetBytes("base line`r`n")
    $policyPath = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System'
    $p0 = Get-ItemProperty $policyPath
    $policyBefore = ("{0}|{1}|{2}|{3}" -f $p0.EnableLUA,
        $p0.ConsentPromptBehaviorAdmin, $p0.ConsentPromptBehaviorUser,
        $p0.PromptOnSecureDesktop)
    $script:extra.s9 = @{ policy_before = $policyBefore }
    $parentPid = 0
    $parentHwnd = [IntPtr]::Zero
    $bgProc = $null
    $bgScript = Join-Path $AppDir 's9_bg_win.ps1'
    try {
        Step 's9-policy-before' ($policyBefore -eq '1|5|3|1') $policyBefore
        if (Test-Path $protDir) {
            Remove-Item $protDir -Recurse -Force -ErrorAction SilentlyContinue
        }
        New-Item -ItemType Directory -Path $protDir -Force | Out-Null
        [IO.File]::WriteAllBytes($target, $initial)
        Remove-Item $log -Force -ErrorAction SilentlyContinue
        $wrapText = @'
param([string]$Target, [string]$LogFile)
$env:BRED4_LOG = 'info'
$env:BRED4_LOG_FILE = $LogFile
Start-Process -FilePath (Join-Path $PSScriptRoot 'bred4.exe') -ArgumentList ('"' + $Target + '"') -WorkingDirectory $PSScriptRoot
'@
        [IO.File]::WriteAllText($launcher, $wrapText,
            (New-Object Text.UTF8Encoding($false)))

        Set-ItemProperty -Path $policyPath -Name ConsentPromptBehaviorAdmin `
            -Value 0 -Type DWord
        $script:extra.s9.policy_set = (Get-ItemProperty $policyPath).ConsentPromptBehaviorAdmin
        $bgText = @'
Add-Type -AssemblyName System.Windows.Forms
$f = New-Object System.Windows.Forms.Form
$f.Text = 'Bred4BgWindow'
$f.Width = 220
$f.Height = 120
[System.Windows.Forms.Application]::Run($f)
'@
        [IO.File]::WriteAllText($bgScript, $bgText,
            (New-Object Text.UTF8Encoding($false)))
        $bgProc = Start-Process -FilePath 'powershell.exe' -ArgumentList @(
            '-NoProfile', '-WindowStyle', 'Hidden', '-ExecutionPolicy', 'Bypass',
            '-File', $bgScript) -PassThru
        $bgDeadline = (Get-Date).AddSeconds(6)
        $bgWin = $null
        do {
            $bgWin = @(Get-AllTopWindows | Where-Object {
                $_.title -eq 'Bred4BgWindow' -and $_.visible }) |
                Select-Object -First 1
            if ($bgWin) { break }
            Start-Sleep -Milliseconds 150
        } while ((Get-Date) -lt $bgDeadline)
        Step 's9-bg-window' ($null -ne $bgWin) ("pid={0}" -f $(
            if ($bgWin) { $bgWin.pid } else { 0 }))
        $mw = Start-LimitedBred4 -target $target -logFile $log `
            -launcher $launcher -taskName $taskName
        $startDetail = if ($mw) { "pid=$($mw.pid)" } else { 'no window' }
        Step 's9-start' ($null -ne $mw) $startDetail
        if (-not $mw) { return }
        $parentPid = $mw.pid
        $parentHwnd = $mw.hwnd
        [void][Bred4Win]::SetForegroundWindow($parentHwnd)
        Start-Sleep -Milliseconds 600
        Shot 's9-start'
        $pane = Get-EditPane $parentHwnd
        $paneDetail = if ($pane) { ('0x{0:X}' -f $pane.hwnd.ToInt64()) } else { 'none' }
        Step 's9-pane' ($null -ne $pane) $paneDetail
        if (-not $pane) { return }

        # A: first save, elevated-child Cancel
        [void][Bred4Win]::PostMessageW($pane.hwnd, 0x0102, [IntPtr]0x41,
                                       [IntPtr]1)
        $dirtyA = Wait-DirtyState $parentPid $true 3000
        Step 's9-dirty-a' $dirtyA (Get-MainTitle $parentPid)
        Post-Cmd $parentHwnd 202 | Out-Null
        $first = Wait-AppDialog $parentPid 8000
        Step 's9-first-dialog' ($null -ne $first) 'access denied dialog'
        if (-not $first) { return }
        $script:extra.s9.first_snapshot = Get-TopSnapshot
        [void][Bred4Win]::SetForegroundWindow($first.hwnd)
        Start-Sleep -Milliseconds 250
        Shot 's9-first-dialog'
        $fi = Get-DialogInfo $first.hwnd
        $ftext = $fi.text
        $script:extra.s9.first_dialog = $ftext
        $script:extra.s9.first_buttons = @($fi.buttons | ForEach-Object {
            ("{0}@{1},{2}-{3},{4} vis={5} en={6} foc={7}" -f
             $_.name, $_.left, $_.top, $_.right, $_.bottom, $_.visible,
             $_.enabled, $_.focused) })
        $hasElev = @($fi.buttons | Where-Object {
            $_.name -eq 'Save with administrator rights' }).Count -gt 0
        $hasSaveAs = @($fi.buttons | Where-Object {
            $_.name -eq 'Save As...' }).Count -gt 0
        $hasCancel = @($fi.buttons | Where-Object {
            $_.name -eq 'Cancel' }).Count -gt 0
        $fContentOk = ($ftext -match 'access is denied') -and
            ($ftext.IndexOf($target, [StringComparison]::OrdinalIgnoreCase) -ge 0)
        Step 's9-first-content' ($fContentOk -and $hasElev -and $hasSaveAs -and
             $hasCancel) ("content={0} elev={1} saveAs={2} cancel={3}" -f
             $fContentOk, $hasElev, $hasSaveAs, $hasCancel)
        $m1 = Click-TaskButton -dlg $first.hwnd `
            -label 'Save with administrator rights' -fallbackId 107
        $gone1 = Wait-WindowClosed $first.hwnd 4000
        Step 's9-first-click' $gone1 ("method={0}" -f $m1)
        if (-not $gone1) { return }
        Start-Sleep -Milliseconds 800
        $script:extra.s9.after_click_pids = Get-Bred4Pids
        $script:extra.s9.after_click_snapshot = Get-TopSnapshot

        $ch = Wait-SaveDialog $parentPid 15000
        Step 's9-child-dialog' ($ch.kind -eq 'child') ("kind={0}" -f $ch.kind)
        $script:extra.s9.child_wait_pids = Get-Bred4Pids
        $script:extra.s9.child_wait_snapshot = Get-TopSnapshot
        if ($ch.kind -ne 'child') { return }
        $child = $ch.win
        $script:extra.s9.child_pid = $child.pid
        Shot 's9-child-dialog'
        $ci = Get-DialogInfo $child.hwnd
        $ctext = $ci.text
        $script:extra.s9.child_text = $ctext
        $cPath = $ctext.IndexOf($target,
            [StringComparison]::OrdinalIgnoreCase) -ge 0
        $cSize = $ctext -match 'Size:\s*\d+\s+bytes'
        $cAct = $ctext -match 'replacing existing file'
        $cInstr = $ctext -match 'will save this file with administrator rights'
        Step 's9-child-content' ($cPath -and $cSize -and $cAct -and $cInstr) `
            ("path={0} size={1} action={2} instr={3}" -f
             $cPath, $cSize, $cAct, $cInstr)
        $cancelBtn = @($ci.buttons | Where-Object { $_.name -eq 'Cancel' }) |
                     Select-Object -First 1
        $focus = Get-FocusOf $child.hwnd
        $focusedCancel = $false
        if ($cancelBtn) {
            $focusedCancel = [bool]$cancelBtn.focused -or
                ($cancelBtn.hwnd -ne [IntPtr]::Zero -and
                 $focus -eq $cancelBtn.hwnd)
        }
        $script:extra.s9.cancel_focused = $focusedCancel
        Step 's9-child-default-cancel' $focusedCancel `
            ("cancelFocused={0} focus=0x{1:X}" -f $focusedCancel,
             $focus.ToInt64())
        $waitWin = @(Get-AllTopWindows | Where-Object {
            $_.pid -eq $parentPid -and $_.cls -eq '#32770' -and
            $_.title -eq 'Bred4' -and $_.visible }) | Select-Object -First 1
        $waitOwnerOk = $false
        $waitTextOk = $false
        if ($waitWin) {
            $ownerWnd = [Bred4Win]::GetWindow($waitWin.hwnd, 4)
            $waitOwnerOk = ($ownerWnd -eq $parentHwnd)
            $st = [Bred4Win]::GetDlgItem($waitWin.hwnd, 1001)
            $wtxt = Get-CtlText $st
            $script:extra.s9.wait_text = $wtxt
            $waitTextOk = ($wtxt -match 'Waiting for administrator')
        }
        Step 's9-wait-dialog' (($null -ne $waitWin) -and $waitOwnerOk -and
             $waitTextOk) ("found={0} owner={1} text={2}" -f
             ($null -ne $waitWin), $waitOwnerOk, $waitTextOk)
        if ($waitWin) {
            $wbtn = [Bred4Win]::GetDlgItem($waitWin.hwnd, 2)
            $wbtnOk = ($wbtn -ne [IntPtr]::Zero) -and
                      [Bred4Win]::IsWindowVisible($wbtn)
            Step 's9-wait-cancel-button' $wbtnOk `
                ("btn=0x{0:X}" -f $wbtn.ToInt64())
            [void][Bred4Win]::PostMessageW($waitWin.hwnd, 0x0010,
                                           [IntPtr]::Zero, [IntPtr]::Zero)
            [void][Bred4Win]::PostMessageW($waitWin.hwnd, 0x0111,
                                           [IntPtr]1, [IntPtr]::Zero)
            [void][Bred4Win]::PostMessageW($waitWin.hwnd, 0x0112,
                                           [IntPtr]0xF060, [IntPtr]::Zero)
            Start-Sleep -Milliseconds 250
            $waitStill = [Bred4Win]::IsWindow($waitWin.hwnd) -and
                         [Bred4Win]::IsWindowVisible($waitWin.hwnd)
            Step 's9-wait-close-blocked' $waitStill `
                ("still={0}" -f $waitStill)
        }
        $childEx = [Bred4Win]::GetWindowLong($child.hwnd, -20)
        $childTopmost = (($childEx -band 0x8) -ne 0)
        Step 's9-child-topmost' $childTopmost `
            ("ex=0x{0:X}" -f $childEx)
        $mr = New-Object Bred4Rect
        if ([Bred4Win]::GetWindowRect($parentHwnd, [ref]$mr)) {
            $cx = $mr.Left + 80
            $cy = $mr.Bottom - 140
            [void][Bred4Win]::SetCursorPos($cx, $cy)
            Start-Sleep -Milliseconds 80
            [Bred4Win]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
            Start-Sleep -Milliseconds 60
            [Bred4Win]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)
            Start-Sleep -Milliseconds 250
        }
        $fgAfterClick = [Bred4Win]::GetForegroundWindow()
        $fgPid = [uint32]0
        if ($fgAfterClick -ne [IntPtr]::Zero) {
            [void][Bred4Win]::GetWindowThreadProcessId($fgAfterClick, [ref]$fgPid)
        }
        $childEx2 = [Bred4Win]::GetWindowLong($child.hwnd, -20)
        $childStillTop = [Bred4Win]::IsWindowVisible($child.hwnd) -and
            (($childEx2 -band 0x8) -ne 0)
        $fgOk = ($fgAfterClick -eq $child.hwnd) -or
                ($fgPid -eq $parentPid)
        Step 's9-child-click-main' ($childStillTop -and $fgOk) `
            ("fg=0x{0:X} pid={1} child=0x{2:X} top={3}" -f
             $fgAfterClick.ToInt64(), $fgPid, $child.hwnd.ToInt64(),
             $childStillTop)
        $mc = Click-TaskButton -dlg $child.hwnd -label 'Cancel' `
            -fallbackId 2
        $goneC = Wait-WindowClosed $child.hwnd 4000
        $childGoneC = Wait-OnlyBred4Pid $parentPid 5000
        $bytesC = [IO.File]::ReadAllBytes($target)
        $sameC = Test-BytesEqual $bytesC $initial
        $dirtyC = (Get-MainTitle $parentPid).Contains('*')
        $enabledC = [Bred4Win]::IsWindowEnabled($parentHwnd)
        Step 's9-child-cancel' ($goneC -and $childGoneC -and $sameC -and
             $dirtyC -and $enabledC) `
            ("method={0} gone={1} childGone={2} same={3} dirty={4} enabled={5}" `
             -f $mc, $goneC, $childGoneC, $sameC, $dirtyC, $enabledC)
        Start-Sleep -Milliseconds 250
        $fgCancel = [Bred4Win]::GetForegroundWindow()
        $focusCancel = Get-FocusOf $parentHwnd
        Step 's9-cancel-fg-focus' (($fgCancel -eq $parentHwnd) -and
            ($focusCancel -eq $pane.hwnd)) `
            ("fg=0x{0:X} focus=0x{1:X} want=0x{2:X}" -f
             $fgCancel.ToInt64(), $focusCancel.ToInt64(), $pane.hwnd.ToInt64())
        Shot 's9-after-cancel'
        if (-not ($goneC -and $childGoneC -and $sameC -and $dirtyC -and
                  $enabledC)) { return }

        # A2: cancel from the parent wait dialog while the child dialog is up
        Start-Sleep -Milliseconds 300
        Post-Cmd $parentHwnd 202 | Out-Null
        $firstA2 = Wait-AppDialog $parentPid 8000
        Step 's9-a2-first-dialog' ($null -ne $firstA2) 'access denied dialog'
        if ($firstA2) {
            $mA2 = Click-TaskButton -dlg $firstA2.hwnd `
                -label 'Save with administrator rights' -fallbackId 107
            $goneA20 = Wait-WindowClosed $firstA2.hwnd 4000
            $chA2 = Wait-SaveDialog $parentPid 15000
            Step 's9-a2-child-dialog' ($goneA20 -and $chA2.kind -eq 'child') `
                ("kind={0} method={1}" -f $chA2.kind, $mA2)
            if ($chA2.kind -eq 'child') {
                $waitA2 = $null
                $wdl = (Get-Date).AddMilliseconds(4000)
                do {
                    $waitA2 = @(Get-AllTopWindows | Where-Object {
                        $_.pid -eq $parentPid -and $_.cls -eq '#32770' -and
                        $_.title -eq 'Bred4' -and $_.visible }) |
                        Select-Object -First 1
                    if ($waitA2) { break }
                    Start-Sleep -Milliseconds 100
                } while ((Get-Date) -lt $wdl)
                Step 's9-a2-wait-dialog' ($null -ne $waitA2) 'wait dialog'
                if ($waitA2) {
                    $wbtnA2 = [Bred4Win]::GetDlgItem($waitA2.hwnd, 2)
                    $wbtnA2Ok = ($wbtnA2 -ne [IntPtr]::Zero) -and
                                [Bred4Win]::IsWindowVisible($wbtnA2)
                    Step 's9-a2-wait-cancel-button' $wbtnA2Ok `
                        ("btn=0x{0:X}" -f $wbtnA2.ToInt64())
                    Shot 's9-a2-before-wait-cancel'
                    [void][Bred4Win]::PostMessageW($waitA2.hwnd, 0x0111,
                                                   [IntPtr]2, [IntPtr]::Zero)
                    $waitGoneA2 = Wait-WindowClosed $waitA2.hwnd 5000
                    $childGoneA2 = Wait-OnlyBred4Pid $parentPid 8000
                    Start-Sleep -Milliseconds 400
                    $bytesA2 = [IO.File]::ReadAllBytes($target)
                    $sameA2 = Test-BytesEqual $bytesA2 $initial
                    $dirtyA2 = (Get-MainTitle $parentPid).Contains('*')
                    $enabledA2 = [Bred4Win]::IsWindowEnabled($parentHwnd)
                    $fgA2 = [Bred4Win]::GetForegroundWindow()
                    $focusA2 = Get-FocusOf $parentHwnd
                    Shot 's9-after-wait-cancel'
                    Step 's9-wait-cancel' ($waitGoneA2 -and $childGoneA2 -and
                        $sameA2 -and $dirtyA2 -and $enabledA2) `
                        ("waitGone={0} childGone={1} same={2} dirty={3} enabled={4}" `
                         -f $waitGoneA2, $childGoneA2, $sameA2, $dirtyA2,
                         $enabledA2)
                    Step 's9-wait-cancel-fg-focus' (($fgA2 -eq $parentHwnd) -and
                        ($focusA2 -eq $pane.hwnd)) `
                        ("fg=0x{0:X} focus=0x{1:X} want=0x{2:X}" -f
                         $fgA2.ToInt64(), $focusA2.ToInt64(),
                         $pane.hwnd.ToInt64())
                    if (-not ($waitGoneA2 -and $childGoneA2 -and $sameA2 -and
                              $dirtyA2 -and $enabledA2)) { return }
                }
            }
        }

        # B: first save, elevated-child Continue
        Start-Sleep -Milliseconds 300
        Post-Cmd $parentHwnd 202 | Out-Null
        $firstB = Wait-AppDialog $parentPid 8000
        Step 's9-first-dialog-again' ($null -ne $firstB) 'seen not set on cancel'
        if (-not $firstB) { return }
        $mB = Click-TaskButton -dlg $firstB.hwnd `
            -label 'Save with administrator rights' -fallbackId 107
        $goneB0 = Wait-WindowClosed $firstB.hwnd 4000
        $chB = Wait-SaveDialog $parentPid 15000
        Step 's9-child-dialog-b' ($chB.kind -eq 'child') `
            ("kind={0} gone={1} method={2}" -f $chB.kind, $goneB0, $mB)
        if ($chB.kind -ne 'child') { return }
        $childB = $chB.win
        $mB2 = Click-TaskButton -dlg $childB.hwnd -label 'Continue' `
            -fallbackId 100
        $goneB = Wait-WindowClosed $childB.hwnd 4000
        $childGoneB = Wait-OnlyBred4Pid $parentPid 5000
        $cleanB = Wait-DirtyState $parentPid $false 5000
        $bytesB = [IO.File]::ReadAllBytes($target)
        $textB = [Text.Encoding]::ASCII.GetString($bytesB)
        $contentB = ($bytesB.Length -eq ($initial.Length + 1)) -and
                    $textB.Contains('A')
        $tempsB = @(Get-ChildItem $protDir -Force |
                    Where-Object { $_.Name -ne 'target.txt' })
        $script:extra.s9.first_saved = $textB
        Step 's9-save-first' ($goneB -and $childGoneB -and $cleanB -and
             $contentB -and ($tempsB.Count -eq 0)) `
            ("method={0} gone={1} childGone={2} clean={3} len={4} hasA={5} temps={6}" `
             -f $mB2, $goneB, $childGoneB, $cleanB, $bytesB.Length,
             $textB.Contains('A'), $tempsB.Count)
        Shot 's9-after-first-save'
        Start-Sleep -Milliseconds 300
        $fg = [Bred4Win]::GetForegroundWindow()
        $fgPid = [uint32]0
        if ($fg -ne [IntPtr]::Zero) {
            [void][Bred4Win]::GetWindowThreadProcessId($fg, [ref]$fgPid)
        }
        $focusNow = Get-FocusOf $parentHwnd
        $script:extra.s9.after_save_fg = ('0x{0:X}:{1}' -f $fg.ToInt64(), $fgPid)
        $script:extra.s9.after_save_focus = ('0x{0:X}' -f $focusNow.ToInt64())
        Step 's9-foreground' ($fg -eq $parentHwnd) `
            ("fg=0x{0:X} pid={1} want=0x{2:X}" -f $fg.ToInt64(), $fgPid,
             $parentHwnd.ToInt64())
        Step 's9-focus' ($focusNow -eq $pane.hwnd) `
            ("focus=0x{0:X} want=0x{1:X}" -f $focusNow.ToInt64(),
             $pane.hwnd.ToInt64())
        if (-not ($goneB -and $childGoneB -and $cleanB -and $contentB)) {
            return
        }

        # C: second save, seen skip (no first-time dialog)
        [void][Bred4Win]::PostMessageW($pane.hwnd, 0x0102, [IntPtr]0x42,
                                       [IntPtr]1)
        $dirtyB2 = Wait-DirtyState $parentPid $true 3000
        Step 's9-dirty-b' $dirtyB2 (Get-MainTitle $parentPid)
        Post-Cmd $parentHwnd 202 | Out-Null
        $kindC = Wait-SaveDialog $parentPid 8000
        Step 's9-seen-skip' ($kindC.kind -eq 'child') `
            ("kind={0}" -f $kindC.kind)
        if ($kindC.kind -eq 'first') {
            [void](Click-TaskButton -dlg $kindC.win.hwnd `
                  -label 'Save with administrator rights' -fallbackId 107)
            [void](Wait-WindowClosed $kindC.win.hwnd 4000)
            $kindC = Wait-SaveDialog $parentPid 15000
        }
        if ($kindC.kind -ne 'child') { return }
        $childC = $kindC.win
        $mC = Click-TaskButton -dlg $childC.hwnd -label 'Continue' `
            -fallbackId 100
        $goneC2 = Wait-WindowClosed $childC.hwnd 4000
        $childGoneC2 = Wait-OnlyBred4Pid $parentPid 5000
        $cleanC = Wait-DirtyState $parentPid $false 5000
        $bytesC2 = [IO.File]::ReadAllBytes($target)
        $textC2 = [Text.Encoding]::ASCII.GetString($bytesC2)
        $contentC = ($bytesC2.Length -eq ($initial.Length + 2)) -and
                    $textC2.Contains('A') -and $textC2.Contains('B')
        $tempsC = @(Get-ChildItem $protDir -Force |
                    Where-Object { $_.Name -ne 'target.txt' })
        $script:extra.s9.second_saved = $textC2
        Step 's9-save-second' ($goneC2 -and $childGoneC2 -and $cleanC -and
             $contentC -and ($tempsC.Count -eq 0)) `
            ("method={0} gone={1} childGone={2} clean={3} len={4} hasAB={5}/{6} temps={7}" `
             -f $mC, $goneC2, $childGoneC2, $cleanC, $bytesC2.Length,
             $textC2.Contains('A'), $textC2.Contains('B'), $tempsC.Count)
        if (-not ($goneC2 -and $childGoneC2 -and $cleanC -and $contentC)) {
            return
        }

        # D: read-only target -> Save As offer, Cancel keeps dirty
        [IO.File]::SetAttributes($target, [IO.FileAttributes]::ReadOnly)
        [void][Bred4Win]::PostMessageW($pane.hwnd, 0x0102, [IntPtr]0x43,
                                       [IntPtr]1)
        [void](Wait-DirtyState $parentPid $true 3000)
        Post-Cmd $parentHwnd 202 | Out-Null
        $roDlg = Wait-AppDialog $parentPid 8000
        Step 's9-readonly-dialog' ($null -ne $roDlg) 'Save As offer'
        if ($roDlg) {
            $ri = Get-DialogInfo $roDlg.hwnd
            $script:extra.s9.readonly_text = $ri.text
            $roCancel = @($ri.buttons | Where-Object {
                $_.name -eq 'Cancel' }).Count -gt 0
            $roSaveAs = @($ri.buttons | Where-Object {
                $_.name -eq 'Save As...' }).Count -gt 0
            $roContent = ($ri.text -match 'read-only') -and $roCancel -and
                         $roSaveAs
            Step 's9-readonly-content' $roContent `
                ("readonly={0} cancel={1} saveAs={2}" -f
                 ($ri.text -match 'read-only'), $roCancel, $roSaveAs)
            Shot 's9-readonly-dialog'
            $mRO = Click-TaskButton -dlg $roDlg.hwnd -label 'Cancel' `
                -fallbackId 2
            $goneD = Wait-WindowClosed $roDlg.hwnd 4000
            $bytesD = [IO.File]::ReadAllBytes($target)
            $sameD = Test-BytesEqual $bytesD $bytesC2
            $dirtyD = (Get-MainTitle $parentPid).Contains('*')
            $enabledD = [Bred4Win]::IsWindowEnabled($parentHwnd)
            $childNone = Wait-OnlyBred4Pid $parentPid 1000
            Step 's9-readonly' ($goneD -and $sameD -and $dirtyD -and
                 $enabledD -and $childNone) `
                ("method={0} gone={1} same={2} dirty={3} enabled={4} noChild={5}" `
                 -f $mRO, $goneD, $sameD, $dirtyD, $enabledD, $childNone)
            Shot 's9-after-readonly-cancel'
        }
        [IO.File]::SetAttributes($target, [IO.FileAttributes]::Normal)

        # E: target changed while child dialog is open -> changed, no write
        [void][Bred4Win]::PostMessageW($pane.hwnd, 0x0102, [IntPtr]0x44,
                                       [IntPtr]1)
        [void](Wait-DirtyState $parentPid $true 3000)
        Post-Cmd $parentHwnd 202 | Out-Null
        $kindE = Wait-SaveDialog $parentPid 8000
        if ($kindE.kind -eq 'first') {
            Step 's9-changed-no-first' $false 'first dialog repeated'
            [void](Click-TaskButton -dlg $kindE.win.hwnd `
                  -label 'Save with administrator rights' -fallbackId 107)
            [void](Wait-WindowClosed $kindE.win.hwnd 4000)
            $kindE = Wait-SaveDialog $parentPid 15000
        } else {
            Step 's9-changed-no-first' ($kindE.kind -eq 'child') `
                ("kind={0}" -f $kindE.kind)
        }
        if ($kindE.kind -ne 'child') { return }
        $childE = $kindE.win
        $external = [Text.Encoding]::ASCII.GetBytes("external change`r`n")
        [IO.File]::WriteAllBytes($target, $external)
        Start-Sleep -Milliseconds 400
        $mE = Click-TaskButton -dlg $childE.hwnd -label 'Continue' `
            -fallbackId 100
        $goneE = Wait-WindowClosed $childE.hwnd 4000
        $childGoneE = Wait-OnlyBred4Pid $parentPid 5000
        Start-Sleep -Milliseconds 400
        $bytesE = [IO.File]::ReadAllBytes($target)
        $extPreserved = Test-BytesEqual $bytesE $external
        $dirtyE = (Get-MainTitle $parentPid).Contains('*')
        $enabledE = [Bred4Win]::IsWindowEnabled($parentHwnd)
        $toast = @(Get-AllTopWindows | Where-Object {
            $_.cls -eq 'Bred4ToastWnd' -and $_.pid -eq $parentPid -and
            $_.visible })
        $toastVisible = $toast.Count -gt 0
        Shot 's9-changed-toast'
        Step 's9-changed' ($goneE -and $childGoneE -and $extPreserved -and
             $dirtyE -and $enabledE) `
            ("method={0} gone={1} childGone={2} ext={3} dirty={4} enabled={5}" `
             -f $mE, $goneE, $childGoneE, $extPreserved, $dirtyE, $enabledE)
        Step 's9-changed-toast' $toastVisible `
            ("toastVisible={0}" -f $toastVisible)
        $fgChanged = [Bred4Win]::GetForegroundWindow()
        $focusChanged = Get-FocusOf $parentHwnd
        Step 's9-changed-fg-focus' (($fgChanged -eq $parentHwnd) -and
            ($focusChanged -eq $pane.hwnd)) `
            ("fg=0x{0:X} focus=0x{1:X} want=0x{2:X}" -f
             $fgChanged.ToInt64(), $focusChanged.ToInt64(),
             $pane.hwnd.ToInt64())

        $closed = Close-S9App -procId $parentPid -hwnd $parentHwnd `
            -discardLabel "Don't Save"
        Step 's9-close' $closed ("closed={0}" -f $closed)
        Start-Sleep -Milliseconds 500
        $logText = ''
        if (Test-Path $log) { $logText = Get-Content $log -Raw }
        $okCount = ([regex]::Matches($logText, 'saved elevated ok:')).Count
        $roLog = $logText -match 'read-only target'
        $floOk = $logText -match 'flo exit: 0'
        $leak = $logText -match 'LEAK'
        $script:extra.s9.log_elevated_ok = $okCount
        Step 's9-log' ($okCount -eq 2 -and $roLog -and $floOk -and (-not $leak)) `
            ("elevated_ok={0} readonly={1} flo={2} leak={3}" -f
             $okCount, $roLog, $floOk, $leak)

        # F: parent killed while child confirmation dialog is open
        $mw2 = Start-LimitedBred4 -target $target -logFile $log `
            -launcher $launcher -taskName $taskName
        $s2detail = if ($mw2) { "pid=$($mw2.pid)" } else { 'no window' }
        Step 's9-start2' ($null -ne $mw2) $s2detail
        if ($mw2) {
            $pid2 = $mw2.pid
            $hwnd2 = $mw2.hwnd
            [void][Bred4Win]::SetForegroundWindow($hwnd2)
            Start-Sleep -Milliseconds 600
            $pane2 = Get-EditPane $hwnd2
            if ($pane2) {
                [void][Bred4Win]::PostMessageW($pane2.hwnd, 0x0102,
                                               [IntPtr]0x45, [IntPtr]1)
                [void](Wait-DirtyState $pid2 $true 3000)
                Post-Cmd $hwnd2 202 | Out-Null
                $first2 = Wait-AppDialog $pid2 8000
                if ($first2) {
                    [void](Click-TaskButton -dlg $first2.hwnd `
                          -label 'Save with administrator rights' `
                          -fallbackId 107)
                    [void](Wait-WindowClosed $first2.hwnd 4000)
                    $ch2 = Wait-SaveDialog $pid2 15000
                    if ($ch2.kind -eq 'child') {
                        $script:extra.s9.kill_child_pid = $ch2.win.pid
                        Stop-Process -Id $pid2 -Force `
                            -ErrorAction SilentlyContinue
                        $goneDlg2 = Wait-WindowClosed $ch2.win.hwnd 8000
                        $childGone2 = Wait-NoBred4 8000
                        $bytesF = [IO.File]::ReadAllBytes($target)
                        $extStill = Test-BytesEqual $bytesF $external
                        Step 's9-parent-kill' ($goneDlg2 -and $childGone2 -and
                             $extStill) `
                            ("dialogGone={0} childGone={1} ext={2}" `
                             -f $goneDlg2, $childGone2, $extStill)
                    } else {
                        Step 's9-parent-kill' $false `
                            ("child dialog kind={0}" -f $ch2.kind)
                    }
                } else {
                    Step 's9-parent-kill' $false 'first dialog missing'
                }
            } else {
                Step 's9-parent-kill' $false 'pane missing'
            }
        }
    } finally {
        try {
            Unregister-ScheduledTask -TaskName $taskName -Confirm:$false `
                -ErrorAction SilentlyContinue
        } catch { }
        try {
            Get-Process -Name bred4 -ErrorAction SilentlyContinue |
                ForEach-Object {
                    Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue
                }
        } catch { }
        try {
            if ($bgProc -and -not $bgProc.HasExited) {
                Stop-Process -Id $bgProc.Id -Force -ErrorAction SilentlyContinue
            }
        } catch { }
        try { Remove-Item $bgScript -Force -ErrorAction SilentlyContinue } catch { }
        try {
            Set-ItemProperty -Path $policyPath -Name ConsentPromptBehaviorAdmin `
                -Value $p0.ConsentPromptBehaviorAdmin -Type DWord
        } catch { }
        try {
            if (Test-Path $protDir) {
                Get-ChildItem $protDir -Force -ErrorAction SilentlyContinue |
                    ForEach-Object {
                        try {
                            $_.Attributes = [IO.FileAttributes]::Normal
                        } catch { }
                    }
                Remove-Item $protDir -Recurse -Force `
                    -ErrorAction SilentlyContinue
            }
            Remove-Item $launcher -Force -ErrorAction SilentlyContinue
        } catch { }
        $p1 = Get-ItemProperty $policyPath
        $policyAfter = ("{0}|{1}|{2}|{3}" -f $p1.EnableLUA,
            $p1.ConsentPromptBehaviorAdmin, $p1.ConsentPromptBehaviorUser,
            $p1.PromptOnSecureDesktop)
        $script:extra.s9.policy_after = $policyAfter
        Step 's9-policy-restored' ($policyAfter -eq $policyBefore) $policyAfter
    }
}

# ---------------------------------------------------------------- S10
# Periodic recovery: container appears without a save, survives a hard
# kill, restores with the (recovered) marker, drops on undo-to-clean, is
# not resurrected by Don't Save, and a live container is not claimed by a
# second instance.
function Get-S10Main([int]$procId) {
    return @(Get-AppWindows $procId 'Bred4MainWnd') |
           Select-Object -First 1
}
function Get-S10Rec([string]$dir) {
    return @(Get-ChildItem -Path $dir -Filter 'rec-*.brd' `
            -ErrorAction SilentlyContinue)
}
function Send-S10Char([IntPtr]$pane, [int]$code) {
    [void][Bred4Win]::PostMessageW($pane, 0x0102, [IntPtr]$code, [IntPtr]1)
}
function Wait-S10Title([int]$procId, [string]$needle, [bool]$present,
                       [int]$timeoutMs) {
    $deadline = (Get-Date).AddMilliseconds($timeoutMs)
    do {
        $w = Get-S10Main $procId
        if ($w) {
            $has = $w.title.Contains($needle)
            if ($has -eq $present) { return $w }
        }
        Start-Sleep -Milliseconds 150
    } while ((Get-Date) -lt $deadline)
    return $null
}
function Start-S10NoArgs {
    $p = Start-Process -FilePath $Exe -PassThru
    for ($i = 0; $i -lt 60; $i++) {
        Start-Sleep -Milliseconds 250
        $main = @(Get-AppWindows $p.Id 'Bred4MainWnd') |
                Select-Object -First 1
        if ($main) { return @{ proc = $p; hwnd = $main.hwnd } }
        if ($p.HasExited) { break }
    }
    return @{ proc = $p; hwnd = [IntPtr]::Zero }
}
function Invoke-S10 {
    $recDir = 'C:\testshare\s10-rec'
    $doc = Join-Path $AppDir 's10.txt'
    $script:extra.s10 = @{}
    $script:methods += "s10: BRED4_RECOVERY_DIR=$recDir"
    $oldRec = $env:BRED4_RECOVERY_DIR
    $env:BRED4_RECOVERY_DIR = $recDir
    $env:BRED4_LOG = 'info'
    $env:BRED4_LOG_FILE = $Log
    $apps = @()
    try {
        if (Test-Path $recDir) { Remove-Item $recDir -Recurse -Force }
        New-Item -ItemType Directory -Path $recDir -Force | Out-Null
        Remove-Item $Log -Force -ErrorAction SilentlyContinue

        # A: periodic snapshot, hard kill, restore, save, marker cleared.
        [IO.File]::WriteAllText($doc, "base line`r`n")
        $a = Start-AppEx $doc
        $apps += $a
        Step 's10a-start' ($a.hwnd -ne [IntPtr]::Zero) `
            ("pid={0}" -f $a.proc.Id)
        [void][Bred4Win]::SetForegroundWindow($a.hwnd)
        $pane = Get-EditPane $a.hwnd
        Step 's10a-pane' ($pane -ne $null) 'edit pane'
        if (-not $pane) { throw 'edit pane missing' }
        Send-S10Char $pane.hwnd 0x78
        $dirty = Wait-S10Title $a.proc.Id '*' $true 5000
        Step 's10a-dirty' ($dirty -ne $null) 'dirty title'
        $recs = @()
        for ($i = 0; $i -lt 40 -and $recs.Count -eq 0; $i++) {
            Start-Sleep -Milliseconds 250
            $recs = Get-S10Rec $recDir
        }
        Step 's10a-container' ($recs.Count -ge 1) `
            ("files={0}" -f $recs.Count)
        Shot 's10a-container'

        Stop-Process -Id $a.proc.Id -Force -ErrorAction SilentlyContinue
        [void]$a.proc.WaitForExit(5000)

        $b = Start-AppEx $doc
        $apps += $b
        $restored = Wait-S10Title $b.proc.Id '(recovered)' $true 10000
        Step 's10a-restored' ($restored -ne $null) `
            ("title={0}" -f $(if ($restored) { $restored.title } else { '' }))
        $logText = if (Test-Path $Log) { Get-Content $Log -Raw } else { '' }
        Step 's10a-log-restored' ($logText -match 'recovery: restored') `
            'recovery: restored'
        Shot 's10a-restored'

        Post-Cmd $b.hwnd 202 | Out-Null
        $saved = Wait-S10Title $b.proc.Id '(recovered)' $false 5000
        Step 's10a-saved' ($saved -ne $null) `
            ("title={0}" -f $(if ($saved) { $saved.title } else { '' }))
        $text = if (Test-Path $doc) { [IO.File]::ReadAllText($doc) } else { '' }
        Step 's10a-text' ($text.Contains('x')) $text.Trim()
        $code = Close-App $b
        Step 's10a-close' ($code -eq 0) ("exit={0}" -f $code)

        # B: undo back to the saved baseline drops the container.
        [IO.File]::WriteAllText($doc, "undo base`r`n")
        $c = Start-AppEx $doc
        $apps += $c
        [void][Bred4Win]::SetForegroundWindow($c.hwnd)
        $pane = Get-EditPane $c.hwnd
        Step 's10b-start' ($pane -ne $null) 'edit pane'
        if (-not $pane) { throw 'edit pane missing' }
        Send-S10Char $pane.hwnd 0x79
        [void](Wait-S10Title $c.proc.Id '*' $true 5000)
        $recs = @()
        for ($i = 0; $i -lt 40 -and $recs.Count -eq 0; $i++) {
            Start-Sleep -Milliseconds 250
            $recs = Get-S10Rec $recDir
        }
        Step 's10b-container' ($recs.Count -ge 1) `
            ("files={0}" -f $recs.Count)
        Post-Cmd $c.hwnd 600 | Out-Null
        $clean = Wait-S10Title $c.proc.Id '*' $false 5000
        Step 's10b-clean' ($clean -ne $null) 'clean title'
        $recs = @(Get-S10Rec $recDir)
        for ($i = 0; $i -lt 30 -and $recs.Count -gt 0; $i++) {
            Start-Sleep -Milliseconds 250
            $recs = @(Get-S10Rec $recDir)
        }
        Step 's10b-dropped' ($recs.Count -eq 0) `
            ("files={0}" -f $recs.Count)
        Stop-Process -Id $c.proc.Id -Force -ErrorAction SilentlyContinue
        [void]$c.proc.WaitForExit(5000)

        $d = Start-AppEx $doc
        $apps += $d
        Start-Sleep -Milliseconds 1500
        $dTitle = Get-S10Main $d.proc.Id
        Step 's10b-no-restore' ($dTitle -and
             -not $dTitle.title.Contains('(recovered)')) `
            ("title={0}" -f $(if ($dTitle) { $dTitle.title } else { '' }))
        [void](Close-App $d)

        # C: Don't Save without a container must not resurrect the text.
        [IO.File]::WriteAllText($doc, "discard base`r`n")
        $e = Start-AppEx $doc
        $apps += $e
        [void][Bred4Win]::SetForegroundWindow($e.hwnd)
        $pane = Get-EditPane $e.hwnd
        Step 's10c-start' ($pane -ne $null) 'edit pane'
        if (-not $pane) { throw 'edit pane missing' }
        Send-S10Char $pane.hwnd 0x7A
        $closed = Close-S9App -procId $e.proc.Id -hwnd $e.hwnd `
                  -discardLabel "Don't Save"
        Step 's10c-discarded' $closed 'closed via Don''t Save'
        Start-Sleep -Seconds 2
        $recs = @(Get-S10Rec $recDir)
        Step 's10c-no-container' ($recs.Count -eq 0) `
            ("files={0}" -f $recs.Count)
        $f = Start-AppEx $doc
        $apps += $f
        Start-Sleep -Milliseconds 1500
        $fTitle = Get-S10Main $f.proc.Id
        Step 's10c-no-restore' ($fTitle -and
             -not $fTitle.title.Contains('(recovered)')) `
            ("title={0}" -f $(if ($fTitle) { $fTitle.title } else { '' }))
        [void](Close-App $f)

        # D: a live container is skipped by a second instance.
        [IO.File]::WriteAllText($doc, "live base`r`n")
        $g = Start-AppEx $doc
        $apps += $g
        [void][Bred4Win]::SetForegroundWindow($g.hwnd)
        $pane = Get-EditPane $g.hwnd
        Step 's10d-start' ($pane -ne $null) 'edit pane'
        if (-not $pane) { throw 'edit pane missing' }
        Send-S10Char $pane.hwnd 0x71
        $recs = @()
        for ($i = 0; $i -lt 40 -and $recs.Count -eq 0; $i++) {
            Start-Sleep -Milliseconds 250
            $recs = Get-S10Rec $recDir
        }
        Step 's10d-container' ($recs.Count -ge 1) `
            ("files={0}" -f $recs.Count)
        if ($recs.Count -eq 0) { throw 'no live container' }
        $before = (Get-Item $recs[0].FullName).LastWriteTimeUtc

        $h = Start-S10NoArgs
        $apps += $h
        Start-Sleep -Seconds 2
        $hTitle = Get-S10Main $h.proc.Id
        Step 's10d-b-start' ($hTitle -and
             -not $hTitle.title.Contains('(recovered)')) `
            ("title={0}" -f $(if ($hTitle) { $hTitle.title } else { '' }))
        $logText = if (Test-Path $Log) { Get-Content $Log -Raw } else { '' }
        Step 's10d-log-skip' ($logText -match 'skipped live container') `
            'skipped live container'

        [void][Bred4Win]::SetForegroundWindow($g.hwnd)
        $pane = Get-EditPane $g.hwnd
        Send-S10Char $pane.hwnd 0x72
        Start-Sleep -Seconds 5
        $recs = @(Get-S10Rec $recDir)
        $after = if ($recs.Count -gt 0) {
            (Get-Item $recs[0].FullName).LastWriteTimeUtc
        } else { $before }
        Step 's10d-a-writes' ($after -gt $before) `
            ("before={0} after={1}" -f $before, $after)
        Shot 's10d-two-instances'

        [void](Close-App $h)
        Stop-Process -Id $g.proc.Id -Force -ErrorAction SilentlyContinue
        [void]$g.proc.WaitForExit(5000)
    } finally {
        foreach ($p in $apps) {
            if ($p -and $p.proc -and -not $p.proc.HasExited) {
                Stop-Process -Id $p.proc.Id -Force -ErrorAction SilentlyContinue
            }
        }
        if ($oldRec) { $env:BRED4_RECOVERY_DIR = $oldRec }
        else { Remove-Item Env:\BRED4_RECOVERY_DIR -ErrorAction SilentlyContinue }
        if (Test-Path $recDir) {
            Remove-Item $recDir -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}

# ---------------------------------------------------------------- S11
function Get-GuestText([string]$path) {
    try {
        $bytes = [IO.File]::ReadAllBytes($path)
        return [Text.Encoding]::UTF8.GetString($bytes)
    } catch {
        return $null
    }
}
function Wait-GuestText([string]$path, [string]$expect) {
    $text = $null
    for ($i = 0; $i -lt 20 -and $text -ne $expect; $i++) {
        Start-Sleep -Milliseconds 200
        $text = Get-GuestText $path
    }
    return $text
}
function Test-S11Focus([IntPtr]$hwnd, [string]$tag) {
    [void][Bred4Win]::SetForegroundWindow($hwnd)
    Start-Sleep -Milliseconds 400
    $pane = Get-EditPane $hwnd
    $focus = Get-FocusOf $hwnd
    $ok = ($pane -and $focus -eq $pane.hwnd)
    Step ($tag + '-focus') $ok ("pane={0} focus=0x{1:X}" -f
         $(if ($pane) { 'ok' } else { 'none' }), $focus.ToInt64())
    return @($ok, $pane)
}
function Invoke-S11 {
    $dir = Join-Path $AppDir 's11'
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    $word = Join-Path $dir 'worddel.txt'
    $back = Join-Path $dir 'wordback.txt'
    $utf8 = New-Object System.Text.UTF8Encoding($false)
    $nl = "`r`n"
    $script:extra.s11 = @{}

    [IO.File]::WriteAllText($word, ("`t`t`t`t`t" + '$r=2' + $nl), $utf8)
    $a = Start-AppEx $word
    try {
        Step 's11-word-start' ($a.hwnd -ne [IntPtr]::Zero) $word
        if ($a.hwnd -eq [IntPtr]::Zero) { throw 'main window missing' }
        $focus = Test-S11Focus $a.hwnd 's11-word'
        if (-not $focus[0]) { throw 'edit pane is not focused' }
        Send-Key 0x24                       # Home
        Send-CtrlKey 0x2E                   # Ctrl+Del
        Send-CtrlKey 0x53                   # Ctrl+S
        $expect = '$r=2' + $nl
        $text = Wait-GuestText $word $expect
        $script:extra.s11.forward = $text
        Step 's11-word-forward' ($text -eq $expect) `
            ("text={0}" -f ($text -replace "`t", '<TAB>'))
        Shot 's11-word-forward'
        $code = Close-App $a
        Step 's11-word-close' ($code -eq 0) ("exit={0}" -f $code)
        $a = $null
    } finally {
        if ($a) { [void](Close-App $a) }
    }

    [IO.File]::WriteAllText($back, ('foo;  ' + $nl), $utf8)
    $b = Start-AppEx $back
    try {
        Step 's11-back-start' ($b.hwnd -ne [IntPtr]::Zero) $back
        if ($b.hwnd -eq [IntPtr]::Zero) { throw 'main window missing' }
        $focus = Test-S11Focus $b.hwnd 's11-back'
        if (-not $focus[0]) { throw 'edit pane is not focused' }
        Send-Key 0x23                       # End
        Send-CtrlKey 0x08                   # Ctrl+Backspace
        Send-CtrlKey 0x53                   # Ctrl+S
        $expect = 'foo;' + $nl
        $text = Wait-GuestText $back $expect
        $script:extra.s11.backward = $text
        Step 's11-back-backward' ($text -eq $expect) ("text={0}" -f $text)
        Shot 's11-back-backward'
        $code = Close-App $b
        Step 's11-back-close' ($code -eq 0) ("exit={0}" -f $code)
        $b = $null
    } finally {
        if ($b) { [void](Close-App $b) }
    }
}

# ---------------------------------------------------------------- S12
function Get-PaneRect([IntPtr]$hwnd) {
    $pane = Get-EditPane $hwnd
    if (-not $pane) { return $null }
    $r = New-Object Bred4Rect
    if (-not [Bred4Win]::GetWindowRect($pane.hwnd, [ref]$r)) { return $null }
    return $r
}
function Count-ShotColor([string]$name, [Bred4Rect]$r, [int]$rr, [int]$gg,
                         [int]$bb) {
    $p = Join-Path $OutDir ("{0}.png" -f $name)
    return [Bred4Pixel]::Count($p, $r.Left, $r.Top, $r.Right, $r.Bottom,
                               $rr, $gg, $bb, 2)
}
function Count-ShotContrast([string]$name, [Bred4Rect]$r) {
    $p = Join-Path $OutDir ("{0}.png" -f $name)
    return [Bred4Pixel]::Contrast($p, $r.Left, $r.Top, $r.Right, $r.Bottom, 90)
}
function Get-ComboItemRect([IntPtr]$combo) {
    $ci = Get-ComboInfo $combo
    if (-not $ci) { return $null }
    $r = New-Object Bred4Rect
    if (-not [Bred4Win]::GetWindowRect($ci.hwndItem, [ref]$r)) {
        return $null
    }
    return $r
}
function Get-ComboInfo([IntPtr]$combo) {
    if ($combo -eq [IntPtr]::Zero) { return $null }
    $ci = New-Object 'Bred4Win+Bred4ComboInfo'
    $ci.cbSize = [System.Runtime.InteropServices.Marshal]::SizeOf($ci)
    if (-not [Bred4Win]::GetComboBoxInfo($combo, [ref]$ci)) { return $null }
    return $ci
}
function Invoke-S12($app) {
    $hwnd = $app.hwnd
    $procId = $app.proc.Id
    $roi = Get-PaneRect $hwnd
    Step 's12-pane' ($roi -ne $null) ("pane rect found={0}" -f ($roi -ne $null))
    if (-not $roi) { return }

    Post-Cmd $hwnd 404 | Out-Null               # IDM_SEARCH_FIND
    $popup = Wait-AppWindow $procId 'Bred4FindWnd' '' 6000
    Step 's12-open' ($popup -ne [IntPtr]::Zero) `
        ("popup=0x{0:X}" -f $popup.ToInt64())
    if ($popup -eq [IntPtr]::Zero) { return }

    $combo = Get-ChildById $popup 100
    $counterCtl = Get-ChildById $popup 102
    $okCtl = ($combo -ne [IntPtr]::Zero) -and ($counterCtl -ne [IntPtr]::Zero)
    Step 's12-controls' $okCtl `
        ("find=0x{0:X} counter=0x{1:X}" -f $combo.ToInt64(),
         $counterCtl.ToInt64())
    if (-not $okCtl) { return }

    $typed = Set-CtlText $combo 'alpha'
    [void][Bred4Win]::SendMessageW($popup, 0x0111,
        [IntPtr]((5 -shl 16) -bor 100), $combo)
    Start-Sleep -Milliseconds 150
    Post-CtlCmd $popup 108 0 | Out-Null         # FC_NEXT
    $script:methods += 's12: find next via WM_COMMAND 108'

    $counter = ''
    $deadline = (Get-Date).AddSeconds(5)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 100
        $counter = Get-CtlText $counterCtl
        if ($counter -match '^\d+ of 20$') { break }
    }
    Step 's12-counter' ($typed -and $counter -match '^\d+ of 20$') `
        ("counter='{0}'" -f $counter)
    Start-Sleep -Milliseconds 400

    Shot 's12-light'
    $teal = Count-ShotColor 's12-light' $roi 0xD6 0xF5 0xF0
    Step 's12-light-fill' ($teal -gt 200) ("teal px={0}" -f $teal)
    $itemRect = Get-ComboItemRect $combo
    $lightInk = -1
    if ($itemRect) {
        $lightInk = Count-ShotContrast 's12-light' $itemRect
    }
    Step 's12-light-text' ($lightInk -gt 10) ("text px={0}" -f $lightInk)

    $amber = 0
    $staleTeal = 0
    $darkText = ''
    $darkInk = -1
    try {
        Set-SystemTheme $true
        Start-Sleep -Milliseconds 2000
        Shot 's12-dark'
        $amber = Count-ShotColor 's12-dark' $roi 0x4A 0x42 0x1F
        $staleTeal = Count-ShotColor 's12-dark' $roi 0xD6 0xF5 0xF0
        Step 's12-dark-fill' (($amber -gt 200) -and ($staleTeal -eq 0)) `
            ("amber px={0} stale teal px={1}" -f $amber, $staleTeal)
        $darkText = Get-CtlText $combo
        if ($itemRect) {
            $darkInk = Count-ShotContrast 's12-dark' $itemRect
        }
        Step 's12-dark-text' (($darkInk -gt 10) -and ($darkText -eq 'alpha')) `
            ("text='{0}' text px={1}" -f $darkText, $darkInk)
    } finally {
        Set-SystemTheme $false
        Start-Sleep -Milliseconds 2000
    }

    Shot 's12-light-again'
    $tealAgain = Count-ShotColor 's12-light-again' $roi 0xD6 0xF5 0xF0
    Step 's12-light-again' ($tealAgain -gt 200) `
        ("teal px={0}" -f $tealAgain)
    $lightText = Get-CtlText $combo
    $lightInkAgain = -1
    if ($itemRect) {
        $lightInkAgain = Count-ShotContrast 's12-light-again' $itemRect
    }
    Step 's12-light-text-again' (($lightInkAgain -gt 10) -and
        ($lightText -eq 'alpha')) `
        ("text='{0}' text px={1}" -f $lightText, $lightInkAgain)

    Post-CtlCmd $popup 113 0 | Out-Null         # FC_CLOSE
    $closed = Wait-Gone $procId $popup 4000
    Start-Sleep -Milliseconds 400
    Shot 's12-closed'
    $tealClosed = Count-ShotColor 's12-closed' $roi 0xD6 0xF5 0xF0
    $amberClosed = Count-ShotColor 's12-closed' $roi 0x4A 0x42 0x1F
    Step 's12-cleared' ($closed -and $tealClosed -eq 0 -and
        $amberClosed -eq 0) `
        ("closed={0} teal px={1} amber px={2}" -f $closed, $tealClosed,
         $amberClosed)
    $script:extra.s12 = @{
        counter = $counter; teal = $teal; amber = $amber
        stale_teal = $staleTeal; teal_again = $tealAgain
        teal_closed = $tealClosed; amber_closed = $amberClosed
        light_ink = $lightInk; dark_ink = $darkInk
        light_ink_again = $lightInkAgain
    }
}

# ---------------------------------------------------------------- main
$app = $null
try {
    Step 'exe' (Test-Path $Exe) $Exe
    if (-not (Test-Path $Exe)) { Save-Result }

    $onlyS9 = ($want.Count -eq 1 -and $want[0] -eq 'S9')
    if ($onlyS9) {
        Invoke-S9
        Save-Result
    }

    $onlyS10 = ($want.Count -eq 1 -and $want[0] -eq 'S10')
    if ($onlyS10) {
        Invoke-S10
        Save-Result
    }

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
    if (Want 'S11') { Invoke-S11 }
    if (Want 'S12') { Invoke-S12 $app }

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
