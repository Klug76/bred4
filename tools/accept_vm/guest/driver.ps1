# bred4 GUI smoke driver (runs in the guest's interactive session).
# ASCII only: PowerShell 5.1 reads a BOM-less file as ANSI.
param(
    [Parameter(Mandatory = $true)][string]$OutDir,
    [string]$AppDir = 'C:\testshare\apps'
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
. (Join-Path $PSScriptRoot 'capture.ps1')

if (-not ('Bred4Win' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class Bred4Win {
    public delegate bool EnumWindowsProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr FindWindowW(string cls, IntPtr title);
    [DllImport("user32.dll")]
    public static extern bool EnumWindows(EnumWindowsProc cb, IntPtr lp);
    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetClassNameW(IntPtr h, StringBuilder sb, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetWindowTextW(IntPtr h, StringBuilder sb, int n);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetMenu(IntPtr h);
    [DllImport("user32.dll")] public static extern int GetMenuItemCount(IntPtr m);
    [DllImport("user32.dll")] public static extern IntPtr GetSubMenu(IntPtr m, int pos);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetMenuStringW(IntPtr m, uint item,
        StringBuilder sb, int max, uint flags);
    [DllImport("user32.dll")]
    public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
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
$script:steps = @()
$script:shots = @()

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
function Get-AppWindows([int]$procId) {
    $script:appWindows = @()
    $cb = [Bred4Win+EnumWindowsProc]{
        param($h, $l)
        $wpid = [uint32]0
        [void][Bred4Win]::GetWindowThreadProcessId($h, [ref]$wpid)
        if ($wpid -eq $procId) {
            $cls = New-Object System.Text.StringBuilder 128
            [void][Bred4Win]::GetClassNameW($h, $cls, 128)
            $txt = New-Object System.Text.StringBuilder 256
            [void][Bred4Win]::GetWindowTextW($h, $txt, 256)
            $script:appWindows += [pscustomobject]@{
                hwnd = $h; cls = $cls.ToString(); title = $txt.ToString()
                visible = [Bred4Win]::IsWindowVisible($h)
            }
        }
        return $true
    }
    [void][Bred4Win]::EnumWindows($cb, [IntPtr]::Zero)
    return $script:appWindows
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
function Save-Result {
    param($status, $extra)
    $fail = @($script:steps | Where-Object { -not $_.ok }).Count
    $result = [ordered]@{
        status = $status
        steps = $script:steps
        screenshots = $script:shots
        extra = $extra
        time = (Get-Date).ToString('o')
    }
    $json = $result | ConvertTo-Json -Depth 8
    [IO.File]::WriteAllText((Join-Path $OutDir 'result.json'), $json,
                            (New-Object System.Text.UTF8Encoding($false)))
    if ($fail -gt 0) { exit 1 }
    exit 0
}

$extra = @{}
$proc = $null
$hwnd = [IntPtr]::Zero
$wins = @()
try {
    Remove-Item $Log -Force -ErrorAction SilentlyContinue
    Step 'exe' (Test-Path $Exe) $Exe
    if (-not (Test-Path $Exe)) { Save-Result 'FAIL' $extra }

    $proc = Start-Process -FilePath $Exe -ArgumentList $Doc -PassThru
    for ($i = 0; $i -lt 120; $i++) {
        Start-Sleep -Milliseconds 500
        $wins = Get-AppWindows $proc.Id
        $main = $wins | Where-Object { $_.cls -eq 'Bred4MainWnd' } |
                Select-Object -First 1
        if ($main) { $hwnd = $main.hwnd; break }
        if ($proc.HasExited) { break }
    }
    if ($hwnd -eq [IntPtr]::Zero) {
        $extra.windows = @($wins | ForEach-Object {
            @{ cls = $_.cls; title = $_.title; visible = $_.visible } })
        Step 'start' $false 'main window not found'
        Shot 'start-fail'
        Save-Result 'FAIL' $extra
    }
    $extra.pid = $proc.Id
    $extra.hwnd = ('0x{0:X}' -f $hwnd.ToInt64())
    Step 'start' $true ("pid={0} hwnd={1}" -f $proc.Id, $extra.hwnd)
    Shot 'start'

    [void][Bred4Win]::SetForegroundWindow($hwnd)
    $menu = [Bred4Win]::GetMenu($hwnd)
    if ($menu -eq [IntPtr]::Zero) {
        Step 'menu' $false 'GetMenu returned NULL'
    } else {
        $tree = Get-MenuTree $menu 0
        $top = @($tree | Where-Object { $_.depth -eq 0 -and $_.label -ne '' })
        $names = @($top | ForEach-Object { $_.label })
        $extra.menus = @($tree | ForEach-Object {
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
            ("missing=" + ($missing -join ',') +
             " items=" + $labels.Count)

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
            $proc.Refresh()
            $opened += (-not $proc.HasExited)
        }
        $extra.menu_opened = $opened
        Step 'menu-open' ($opened -notcontains $false) `
            ("alive=" + (($opened | ForEach-Object { [int]$_ }) -join ','))
    }

    $handlesBefore = (Get-Process -Id $proc.Id).HandleCount
    $guiBefore = Get-GuiCounts $proc.Id

    $wad = @{ attached = $false }
    try {
        $lib = Join-Path $AppDir 'wad-lib.ps1'
        if (Test-Path $lib) {
            . $lib
            $null = Start-Wad
            $hex = '0x{0:X}' -f $hwnd.ToInt64()
            $r = Invoke-WadRest -Method Post -Path '/session' -Body @{
                desiredCapabilities = @{ appTopLevelWindow = $hex } }
            $sid = $r.sessionId
            if (-not $sid) { $sid = $r.value.sessionId }
            $src = Invoke-WadRest -Method Get -Path "/session/$sid/source"
            $wad = @{ attached = $true
                      source_len = ($src.value | Out-String).Length }
            Close-WadSession -Sid $sid
        }
    } catch {
        $wad = @{ attached = $false; error = $_.Exception.Message }
    }
    $extra.wad = $wad
    Step 'wad-info' $true ("attached={0} {1}" -f $wad.attached,
                           $wad.error)

    [void][Bred4Win]::PostMessageW($hwnd, 0x0010, [IntPtr]::Zero,
                                   [IntPtr]::Zero)
    $closed = $proc.WaitForExit(15000)
    if (-not $closed) {
        Step 'close' $false 'WM_CLOSE timeout'
        Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
    } else {
        Step 'close' ($proc.ExitCode -eq 0) ("exit={0}" -f $proc.ExitCode)
    }
    Start-Sleep -Seconds 1

    $handlesAfter = -1
    $extra.handles = @{ before = $handlesBefore; after = $handlesAfter
                        gdi_before = $guiBefore.gdi
                        user_before = $guiBefore.user }
    $logText = if (Test-Path $Log) { Get-Content $Log -Raw } else { '' }
    $flo = $logText -match 'flo exit: 0'
    $leak = $logText -match 'LEAK'
    $extra.log = @{ path = $Log; flo_exit = $flo; leak = $leak }
    Step 'log-flo' $flo 'flo exit: 0'
    Step 'log-leak' (-not $leak) 'no LEAK'
    Save-Result 'PASS' $extra
} catch {
    Step 'driver' $false $_.Exception.Message
    Save-Result 'FAIL' $extra
} finally {
    if ($proc -and -not $proc.HasExited) {
        if ($hwnd -ne [IntPtr]::Zero) {
            [void][Bred4Win]::PostMessageW($hwnd, 0x0010, [IntPtr]::Zero,
                                           [IntPtr]::Zero)
            [void]$proc.WaitForExit(5000)
        }
        if (-not $proc.HasExited) {
            Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
        }
    }
}
