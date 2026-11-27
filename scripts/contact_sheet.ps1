# Tiles a run's screenshots (shot_*.png) into one labeled grid image.
# Usage: contact_sheet.ps1 -Run <run folder name> [-Columns 3] [-Width 640]
param([Parameter(Mandatory)] [string] $Run, [int] $Columns = 3, [int] $Width = 640)
Add-Type -AssemblyName System.Drawing
$root = Split-Path $PSScriptRoot -Parent
$dir = Join-Path $root "runs\$Run"
$files = Get-ChildItem $dir -Filter "shot_*.png" | Sort-Object Name
if (-not $files) { throw "no screenshots in $dir" }
$first = [System.Drawing.Image]::FromFile($files[0].FullName)
$height = [int]($Width * $first.Height / $first.Width)
$first.Dispose()
$rows = [math]::Ceiling($files.Count / $Columns)
$sheet = New-Object System.Drawing.Bitmap ($Width * $Columns), ($height * $rows)
$g = [System.Drawing.Graphics]::FromImage($sheet)
$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
$font = New-Object System.Drawing.Font "Arial", 20, ([System.Drawing.FontStyle]::Bold)
for ($i = 0; $i -lt $files.Count; $i++) {
    $img = [System.Drawing.Image]::FromFile($files[$i].FullName)
    $x = ($i % $Columns) * $Width; $y = [math]::Floor($i / $Columns) * $height
    $g.DrawImage($img, $x, $y, $Width, $height)
    $img.Dispose()
    $label = $files[$i].BaseName -replace "shot_", ""
    $g.FillRectangle([System.Drawing.Brushes]::Black, $x, $y, 90, 32)
    $g.DrawString($label, $font, [System.Drawing.Brushes]::Yellow, $x + 4, $y + 2)
}
$out = Join-Path $dir "contact_sheet.png"
$sheet.Save($out, [System.Drawing.Imaging.ImageFormat]::Png)
$g.Dispose(); $sheet.Dispose()
$out
