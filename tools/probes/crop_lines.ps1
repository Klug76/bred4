Add-Type -AssemblyName System.Drawing
$src = [System.Drawing.Image]::FromFile("C:\Users\admin\.zcode\cli\image-cache\sess_6df9ed8e-780a-4748-83d5-39550fce79e8\image-2200d2b4ccb7d401ccbafea150ca5129.png")

function Crop($x, $y, $w, $h, $name, $scale) {
    $rect = New-Object System.Drawing.Rectangle($x, $y, $w, $h)
    $crop = New-Object System.Drawing.Bitmap(($w * $scale), ($h * $scale))
    $g = [System.Drawing.Graphics]::FromImage($crop)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::NearestNeighbor
    $g.DrawImage($src, (New-Object System.Drawing.Rectangle(0, 0, ($w * $scale), ($h * $scale))), $rect, [System.Drawing.GraphicsUnit]::Pixel)
    $crop.Save("E:\cpp\work\bred4\temp\$name")
    Write-Host "saved $name"
}

# line 5 (halfwidth) and lines 7-8 (skin, family): row height ~40px from 766px/19 rows
Crop 0 150 1211 50 "foo3_line5_crop.png" 2
Crop 0 230 1211 90 "foo3_line78_crop.png" 2