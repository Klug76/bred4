# click_sim.ps1 — launch bred4, click the edit pane, report crash, screenshot.
# Usage: powershell -File click_sim.ps1 <file> <y1> <x1> [<y2> <x2> ...]
param(
    [Parameter(Mandatory=$true)][string]$File,
    [Parameter(Mandatory=$true)][int[]]$Points   # y1,x1,y2,x2,...
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public class W {
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr h, uint cmd);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)]
    public static extern int GetClassNameW(IntPtr h, StringBuilder s, int max);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
}
"@

$exe = "E:\cpp\work\bred4\build\bred4.exe"
Remove-Item "E:\cpp\work\bred4\build\bred4_dbg.log" -ErrorAction SilentlyContinue

$p = Start-Process -FilePath $exe -ArgumentList "`"$File`"" -PassThru
Start-Sleep -Milliseconds 2500
if ($p.HasExited) { Write-Output "DIED at startup, exit $($p.ExitCode)"; exit 1 }

$m = (Get-Process -Id $p.Id).MainWindowHandle
$edit = [IntPtr]::Zero
$h = [W]::GetWindow($m, 5)
while ($h -ne [IntPtr]::Zero) {
    $cn = New-Object System.Text.StringBuilder 256
    [W]::GetClassNameW($h, $cn, 256) | Out-Null
    if ($cn.ToString() -eq "Bred4EditCtrl") { $edit = $h; break }
    $h = [W]::GetWindow($h, 2)
}
if ($edit -eq [IntPtr]::Zero) { Write-Output "no edit pane"; $p.Kill(); exit 1 }
Write-Output ("edit=" + $edit)

[W]::SetForegroundWindow($m) | Out-Null
Start-Sleep -Milliseconds 300

for ($i = 0; $i -lt $Points.Count; $i += 2) {
    $y = $Points[$i]; $x = $Points[$i + 1]
    $lp = [IntPtr]((($y -shl 16) -bor ($x -band 0xFFFF)))
    [W]::PostMessageW($edit, 0x0201, [IntPtr]1, $lp) | Out-Null  # WM_LBUTTONDOWN
    Start-Sleep -Milliseconds 250
}

Start-Sleep -Milliseconds 600
if ($p.HasExited) {
    Write-Output "CRASH: exit code $($p.ExitCode)"
} else {
    Write-Output "ALIVE"
    $bmp = New-Object System.Drawing.Bitmap(1000, 700)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen(156, 174, 0, 0, $bmp.Size)
    $g.Dispose()
    $bmp.Save("E:\cpp\work\bred4\temp\click_shot.png", [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    Write-Output "saved temp/click_shot.png"
    $p.Kill()
}