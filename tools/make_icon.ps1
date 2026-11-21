# Erzeugt src\app.ico (Tachoscheibe auf dunklem Grund) in mehreren Groessen als PNG-ICO.
param([string]$Out = "$PSScriptRoot\..\src\app.ico")
Add-Type -AssemblyName System.Drawing

function New-RoundRect([float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = 2 * $r
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    return $p
}

function New-IconBitmap([int]$s) {
    $bmp = New-Object System.Drawing.Bitmap $s, $s, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $g.PixelOffsetMode = 'HighQuality'
    $g.Clear([System.Drawing.Color]::Transparent)
    $k = $s / 256.0

    # Hintergrund: abgerundetes Quadrat mit Verlauf
    $bg = New-RoundRect (8*$k) (8*$k) (240*$k) (240*$k) (48*$k)
    $rect = New-Object System.Drawing.RectangleF (8*$k), (8*$k), (240*$k), (240*$k)
    $lg = New-Object System.Drawing.Drawing2D.LinearGradientBrush $rect, ([System.Drawing.Color]::FromArgb(255, 44, 52, 72)), ([System.Drawing.Color]::FromArgb(255, 18, 22, 34)), 90
    $g.FillPath($lg, $bg)

    # Tachobogen: 240 Grad, links blau (Lesen), rechts orange (Schreiben)
    $pw = [float]([Math]::Max(2.0, 30*$k))
    $arc = New-Object System.Drawing.RectangleF (50*$k), (58*$k), (156*$k), (156*$k)
    $penBack = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 70, 80, 104)), $pw
    $penBlue = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 86, 164, 255)), $pw
    $penOrange = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 255, 160, 60)), $pw
    foreach ($p in $penBack, $penBlue, $penOrange) { $p.StartCap = 'Round'; $p.EndCap = 'Round' }
    $g.DrawArc($penBack, $arc, 150, 240)
    $g.DrawArc($penOrange, $arc, 150, 240)
    $g.DrawArc($penBlue, $arc, 150, 150)

    # Zeiger
    $cx = 128*$k; $cy = 136*$k
    $ang = (150 + 185) * [Math]::PI / 180
    $len = 70*$k
    $tip = New-Object System.Drawing.PointF ([float]($cx + [Math]::Cos($ang) * $len)), ([float]($cy + [Math]::Sin($ang) * $len))
    $penNeedle = New-Object System.Drawing.Pen ([System.Drawing.Color]::White), ([float]([Math]::Max(1.6, 14*$k)))
    $penNeedle.StartCap = 'Round'; $penNeedle.EndCap = 'Round'
    $g.DrawLine($penNeedle, (New-Object System.Drawing.PointF ([float]$cx), ([float]$cy)), $tip)
    $hub = 18*$k
    $g.FillEllipse([System.Drawing.Brushes]::White, [float]($cx - $hub), [float]($cy - $hub), [float](2*$hub), [float](2*$hub))
    $g.Dispose()
    return $bmp
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 128, 256
$images = @()
foreach ($s in $sizes) {
    $bmp = New-IconBitmap $s
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $images += , $ms.ToArray()
    $bmp.Dispose()
}

$fs = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter $fs
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $s = $sizes[$i]
    $b = if ($s -ge 256) { 0 } else { $s }
    $bw.Write([byte]$b); $bw.Write([byte]$b); $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([UInt16]1); $bw.Write([UInt16]32)
    $bw.Write([UInt32]$images[$i].Length); $bw.Write([UInt32]$offset)
    $offset += $images[$i].Length
}
foreach ($img in $images) { $bw.Write($img) }
$bw.Flush()
$full = [System.IO.Path]::GetFullPath($Out)
[System.IO.File]::WriteAllBytes($full, $fs.ToArray())
Write-Output "Icon geschrieben: $full"
