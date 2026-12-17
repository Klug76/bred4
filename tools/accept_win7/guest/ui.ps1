# Guest-side Win32 UI toolkit for Win7 acceptance (dot-source in the guest).
# No WAD/UIA: real SendInput, message-based dialogs, CopyFromScreen shots.

if (-not ('W7Ui' -as [type])) {
Add-Type @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class W7Ui {
    public delegate bool EnumProc(IntPtr h, IntPtr l);

    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr h, EnumProc cb, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "SendMessageW")]
    public static extern IntPtr SendMessageStr(IntPtr h, uint msg, IntPtr w, string l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "SendMessageW")]
    public static extern IntPtr SendMessageSB(IntPtr h, uint msg, IntPtr w, StringBuilder l);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr pid);
    [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
    [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint a, uint b, bool attach);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint data, UIntPtr extra);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();

    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }

    public const uint MOVE = 0x0001;
    public const uint LEFT_DOWN = 0x0002;
    public const uint LEFT_UP = 0x0004;
    public const uint RIGHT_DOWN = 0x0008;
    public const uint RIGHT_UP = 0x0010;
    public const uint WHEEL = 0x0800;
    public const uint WM_SETTEXT = 0x000C;
    public const uint WM_GETTEXT = 0x000D;
    public const uint WM_GETTEXTLENGTH = 0x000E;
    public const uint BM_CLICK = 0x00F5;
    public const uint BM_GETCHECK = 0x00F0;

    public class WinInfo {
        public long hwnd;
        public uint pid;
        public int id;
        public bool visible;
        public bool enabled;
        public string cls;
        public string title;
        public int left, top, right, bottom;
    }

    static string TextOfInternal(IntPtr h) {
        int n = (int)SendMessageW(h, WM_GETTEXTLENGTH, IntPtr.Zero, IntPtr.Zero);
        var sb = new StringBuilder(n + 2);
        SendMessageSB(h, WM_GETTEXT, (IntPtr)(n + 1), sb);
        return sb.ToString();
    }

    public static string ControlText(IntPtr h) {
        return TextOfInternal(h);
    }

    public static string ClassOf(IntPtr h) {
        var sb = new StringBuilder(256);
        GetClassNameW(h, sb, 256);
        return sb.ToString();
    }

    public static string TextOf(IntPtr h) {
        var sb = new StringBuilder(1024);
        GetWindowTextW(h, sb, 1024);
        return sb.ToString();
    }

    static WinInfo Make(IntPtr h, bool wantId) {
        var w = new WinInfo();
        w.hwnd = h.ToInt64();
        uint pid; GetWindowThreadProcessId(h, out pid);
        w.pid = pid;
        w.id = wantId ? GetDlgCtrlID(h) : 0;
        w.visible = IsWindowVisible(h);
        w.enabled = IsWindowEnabled(h);
        w.cls = ClassOf(h);
        w.title = wantId ? TextOfInternal(h) : TextOf(h);
        RECT r; GetWindowRect(h, out r);
        w.left = r.Left; w.top = r.Top; w.right = r.Right; w.bottom = r.Bottom;
        return w;
    }

    public static WinInfo[] TopWindows(uint pid) {
        var res = new List<WinInfo>();
        EnumWindows((h, l) => {
            if (pid == 0) { res.Add(Make(h, false)); return true; }
            uint p; GetWindowThreadProcessId(h, out p);
            if (p == pid) res.Add(Make(h, false));
            return true;
        }, IntPtr.Zero);
        return res.ToArray();
    }

    public static WinInfo[] Children(IntPtr parent) {
        var res = new List<WinInfo>();
        if (parent == IntPtr.Zero) return res.ToArray();
        EnumChildWindows(parent, (h, l) => { res.Add(Make(h, true)); return true; },
                         IntPtr.Zero);
        return res.ToArray();
    }

    static bool Matches(WinInfo w, string cls, string titleContains, bool visibleOnly) {
        if (visibleOnly && !w.visible) return false;
        if (!String.IsNullOrEmpty(cls) && !String.Equals(w.cls, cls,
                StringComparison.OrdinalIgnoreCase)) return false;
        if (!String.IsNullOrEmpty(titleContains)) {
            string t = (w.cls == "#32770" || w.cls.StartsWith("#")) ? w.title : w.title;
            if (t == null || t.IndexOf(titleContains,
                    StringComparison.OrdinalIgnoreCase) < 0) return false;
        }
        return true;
    }

    public static IntPtr FindTop(uint pid, string cls, string titleContains, bool visibleOnly) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => {
            uint p; GetWindowThreadProcessId(h, out p);
            if (pid != 0 && p != pid) return true;
            var w = Make(h, false);
            if (Matches(w, cls, titleContains, visibleOnly)) { found = h; return false; }
            return true;
        }, IntPtr.Zero);
        return found;
    }

    public static IntPtr FindChild(IntPtr parent, string cls, int id, string textContains) {
        IntPtr found = IntPtr.Zero;
        if (parent == IntPtr.Zero) return found;
        EnumChildWindows(parent, (h, l) => {
            if (id != 0 && GetDlgCtrlID(h) != id) return true;
            var w = Make(h, true);
            if (!String.IsNullOrEmpty(cls) && !String.Equals(w.cls, cls,
                    StringComparison.OrdinalIgnoreCase)) return true;
            if (!String.IsNullOrEmpty(textContains) &&
                w.title.IndexOf(textContains,
                    StringComparison.OrdinalIgnoreCase) < 0) return true;
            found = h; return false;
        }, IntPtr.Zero);
        return found;
    }

    public static bool SetText(IntPtr h, string text) {
        SendMessageStr(h, WM_SETTEXT, IntPtr.Zero, text);
        return true;
    }

    public static void ClickButton(IntPtr h) {
        PostMessageW(h, BM_CLICK, IntPtr.Zero, IntPtr.Zero);
    }

    public static bool Foreground(IntPtr h) {
        if (h == IntPtr.Zero) return false;
        IntPtr fg = GetForegroundWindow();
        uint fgPid;
        uint fgTid = GetWindowThreadProcessId(fg, out fgPid);
        uint myTid = GetCurrentThreadId();
        AttachThreadInput(fgTid, myTid, true);
        ShowWindow(h, 9);
        BringWindowToTop(h);
        bool ok = SetForegroundWindow(h);
        AttachThreadInput(fgTid, myTid, false);
        return ok;
    }

    public static void ClickAt(int x, int y, bool right) {
        SetCursorPos(x, y);
        System.Threading.Thread.Sleep(60);
        mouse_event(right ? RIGHT_DOWN : LEFT_DOWN, 0, 0, 0, UIntPtr.Zero);
        System.Threading.Thread.Sleep(40);
        mouse_event(right ? RIGHT_UP : LEFT_UP, 0, 0, 0, UIntPtr.Zero);
    }

    public static void DoubleClickAt(int x, int y) {
        SetCursorPos(x, y);
        System.Threading.Thread.Sleep(60);
        for (int i = 0; i < 2; i++) {
            mouse_event(LEFT_DOWN, 0, 0, 0, UIntPtr.Zero);
            System.Threading.Thread.Sleep(30);
            mouse_event(LEFT_UP, 0, 0, 0, UIntPtr.Zero);
            System.Threading.Thread.Sleep(60);
        }
    }

    public static void Drag(int x1, int y1, int x2, int y2, int steps) {
        SetCursorPos(x1, y1);
        System.Threading.Thread.Sleep(80);
        POINT cur; GetCursorPos(out cur);
        mouse_event(LEFT_DOWN, 0, 0, 0, UIntPtr.Zero);
        System.Threading.Thread.Sleep(60);
        int sx = cur.X, sy = cur.Y;
        for (int i = 1; i <= steps; i++) {
            int wx = sx + (x2 - sx) * i / steps;
            int wy = sy + (y2 - sy) * i / steps;
            mouse_event(MOVE, (uint)(wx - cur.X), (uint)(wy - cur.Y), 0,
                        UIntPtr.Zero);
            GetCursorPos(out cur);
            System.Threading.Thread.Sleep(25);
        }
        mouse_event(LEFT_UP, 0, 0, 0, UIntPtr.Zero);
    }

    public static void Wheel(int x, int y, int delta) {
        SetCursorPos(x, y);
        System.Threading.Thread.Sleep(60);
        mouse_event(WHEEL, 0, 0, (uint)delta, UIntPtr.Zero);
    }

    public static void KeyVk(byte vk, bool down) {
        keybd_event(vk, 0, down ? 0u : 2u, UIntPtr.Zero);
        System.Threading.Thread.Sleep(20);
    }

    public static void Chord(byte[] mods, byte vk) {
        foreach (var m in mods) KeyVk(m, true);
        KeyVk(vk, true);
        KeyVk(vk, false);
        for (int i = mods.Length - 1; i >= 0; i--) KeyVk(mods[i], false);
        System.Threading.Thread.Sleep(40);
    }
}
"@
}

[void][W7Ui]::SetProcessDPIAware()

function Get-W7TopWindows {
    param([uint32]$ProcessId = 0, [switch]$VisibleOnly)
    $list = [W7Ui]::TopWindows($ProcessId)
    if ($VisibleOnly) { return @($list | Where-Object { $_.visible }) }
    return $list
}

function Get-W7Children {
    param([Parameter(Mandatory = $true)][IntPtr]$Parent)
    return [W7Ui]::Children($Parent)
}

function Find-W7TopWindow {
    param([uint32]$ProcessId = 0, [string]$Class = '', [string]$TitleLike = '',
          [bool]$VisibleOnly = $true)
    return [W7Ui]::FindTop($ProcessId, $Class, $TitleLike, $VisibleOnly)
}

function Wait-W7TopWindow {
    param([Parameter(Mandatory = $true)][uint32]$ProcessId,
          [string]$Class = '', [string]$TitleLike = '',
          [bool]$VisibleOnly = $true, [int]$TimeoutSec = 10)
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        $h = [W7Ui]::FindTop($ProcessId, $Class, $TitleLike, $VisibleOnly)
        if ($h -ne [IntPtr]::Zero) { return $h }
        Start-Sleep -Milliseconds 150
    }
    $wins = (Get-W7TopWindows -ProcessId $ProcessId -VisibleOnly) |
        ForEach-Object { "[$($_.cls)] '$($_.title)'" }
    throw ("timeout (${TimeoutSec}s) waiting for window pid=$ProcessId " +
           "class='$Class' title~'$TitleLike'; visible: $($wins -join '; ')")
}

function Wait-W7Condition {
    param([Parameter(Mandatory = $true)][scriptblock]$Test,
          [int]$TimeoutSec = 10, [int]$PollMs = 150,
          [string]$What = 'condition')
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        if (& $Test) { return $true }
        Start-Sleep -Milliseconds $PollMs
    }
    throw "timeout (${TimeoutSec}s) waiting for $What"
}

function Save-W7Screenshot {
    param([Parameter(Mandatory = $true)][string]$Path,
          [IntPtr]$Hwnd = [IntPtr]::Zero)
    Add-Type -AssemblyName System.Windows.Forms
    Add-Type -AssemblyName System.Drawing
    if ($Hwnd -ne [IntPtr]::Zero) {
        $r = New-Object W7Ui+RECT
        [void][W7Ui]::GetWindowRect($Hwnd, [ref]$r)
        $x = $r.Left; $y = $r.Top
        $cw = [Math]::Max(1, $r.Right - $r.Left)
        $ch = [Math]::Max(1, $r.Bottom - $r.Top)
    } else {
        $b = [System.Windows.Forms.SystemInformation]::VirtualScreen
        $x = $b.X; $y = $b.Y; $cw = $b.Width; $ch = $b.Height
    }
    $bmp = New-Object System.Drawing.Bitmap $cw, $ch
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($x, $y, 0, 0, (New-Object System.Drawing.Size $cw, $ch))
    $g.Dispose()
    $bmp.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
}

function Send-W7Key {
    param([Parameter(Mandatory = $true)][string]$Chord)
    $map = @{
        'ctrl' = 0x11; 'alt' = 0x12; 'shift' = 0x10
        'enter' = 0x0D; 'esc' = 0x1B; 'tab' = 0x09; 'space' = 0x20
        'left' = 0x25; 'up' = 0x26; 'right' = 0x27; 'down' = 0x28
        'home' = 0x24; 'end' = 0x23; 'pgup' = 0x21; 'pgdn' = 0x22
        'del' = 0x2E; 'bs' = 0x08
        'f1' = 0x70; 'f2' = 0x71; 'f3' = 0x72; 'f4' = 0x73; 'f5' = 0x74
        'f6' = 0x75; 'f7' = 0x76; 'f8' = 0x77; 'f9' = 0x78; 'f10' = 0x79
        'f11' = 0x7A; 'f12' = 0x7B
    }
    $parts = $Chord.Split('+')
    $mods = New-Object System.Collections.Generic.List[byte]
    for ($i = 0; $i -lt $parts.Length - 1; $i++) {
        $m = $parts[$i].Trim().ToLower()
        if (-not $map.ContainsKey($m)) { throw "unknown modifier: $m" }
        $mods.Add([byte]$map[$m])
    }
    $k = $parts[$parts.Length - 1].Trim().ToLower()
    $vk = $null
    if ($map.ContainsKey($k)) { $vk = [byte]$map[$k] }
    elseif ($k.Length -eq 1) { $vk = [byte][char]::ToUpper($k[0]) }
    else { throw "unknown key: $k" }
    [W7Ui]::Chord($mods.ToArray(), [byte]$vk)
}

function Get-W7WindowCenter {
    param([Parameter(Mandatory = $true)][IntPtr]$Hwnd)
    $r = New-Object W7Ui+RECT
    [void][W7Ui]::GetWindowRect($Hwnd, [ref]$r)
    return @([int](($r.Left + $r.Right) / 2), [int](($r.Top + $r.Bottom) / 2))
}

function Click-W7Button {
    param([Parameter(Mandatory = $true)][IntPtr]$Hwnd)
    [W7Ui]::ClickButton($Hwnd)
}

function Set-W7Text {
    param([Parameter(Mandatory = $true)][IntPtr]$Hwnd,
          [Parameter(Mandatory = $true)][string]$Text)
    [void][W7Ui]::SetText($Hwnd, $Text)
}
