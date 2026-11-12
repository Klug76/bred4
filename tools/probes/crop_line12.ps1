Add-Type -AssemblyName System.Drawing
$src = [System.Drawing.Image]::FromFile("C:\Users\admin\.zcode\cli\image-cache\sess_6df9ed8e-780a-4748-83d5-39550fce79e8\image-2200d2b4ccb7d401ccbafea150ca5129.png")
Write-Host ("size: {0}x{1}" -f $src.Width, $src.Height)
$rect = New-Object System.Drawing.Rectangle(0, 440, $src.Width, 160)
$crop = New-Object System.Drawing.Bitmap(($src.Width * 2), 320)
$g = [System.Drawing.Graphics]::FromImage($crop)
$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::NearestNeighbor
$g.DrawImage($src, (New-Object System.Drawing.Rectangle(0, 0, ($src.Width * 2), 320)), $rect, [System.Drawing.GraphicsUnit]::Pixel)
$crop.Save("E:\cpp\work\bred4\temp\foo3_line12_crop.png")
Write-Host "saved"