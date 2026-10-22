# Regenerates resources\riffrider.ico, the app icon (Explorer, taskbar, title bar, Alt+Tab).
# It is the in-app brand mark (DrawLogo in src\ui\Shell.cpp): a rounded tile with the accent gradient
# and five dark waveform bars. Keep the two in step when either changes.
#   powershell -File tools\make-icon.ps1 [-Out resources\riffrider.ico] [-Preview dir]
# Each size is drawn on its own (bars snapped to whole pixels below 48 px so small icons stay crisp)
# and stored as PNG inside the .ico (Windows Vista and later).
param(
    [string]$Out = (Join-Path (Split-Path $PSScriptRoot -Parent) 'resources\riffrider.ico'),
    [string]$Preview = ''
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$sizes = 16, 20, 24, 32, 40, 48, 64, 96, 128, 256
$accentHi = [Drawing.Color]::FromArgb(94, 230, 226)    # ui::pal::accentHi
$accentLo = [Drawing.Color]::FromArgb(30, 132, 214)
$barColor = [Drawing.Color]::FromArgb(6, 22, 30)
$bars = 0.28, 0.56, 0.78, 0.46, 0.30

function RoundedRect([single]$x, [single]$y, [single]$w, [single]$h, [single]$r) {
    $p = New-Object Drawing.Drawing2D.GraphicsPath
    $d = [single]([Math]::Min($r * 2, [Math]::Min($w, $h)))
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    $p
}

function RenderPng([int]$size) {
    $bmp = New-Object Drawing.Bitmap($size, $size, [Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.PixelOffsetMode = [Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.Clear([Drawing.Color]::Transparent)

    # A little air around the tile at large sizes, like other Windows app icons; none at small sizes.
    $pad = if ($size -ge 48) { [Math]::Round($size * 0.04) } else { 0 }
    $t = $size - 2 * $pad
    $tile = RoundedRect $pad $pad $t $t ($t * 0.28)
    $grad = New-Object Drawing.Drawing2D.LinearGradientBrush(
        (New-Object Drawing.PointF($pad, $pad)), (New-Object Drawing.PointF(($pad + $t), ($pad + $t))), $accentHi, $accentLo)
    $g.FillPath($grad, $tile)

    $brush = New-Object Drawing.SolidBrush($barColor)
    if ($size -lt 48) {
        # pixel-snapped: whole-pixel widths, gaps and heights with the tile's parity so every bar is centered exactly
        $bw = [Math]::Max(2, [Math]::Round($t * 0.10))
        $gap = [Math]::Max(1, [Math]::Round($t * 0.06))
        $total = 5 * $bw + 4 * $gap
        $bx = $pad + [Math]::Floor(($t - $total) / 2)
        foreach ($h in $bars) {
            $bh = [Math]::Round($t * $h)
            if (($bh % 2) -ne ($t % 2)) { $bh += 1 }
            $by = $pad + ($t - $bh) / 2
            $g.FillRectangle($brush, [single]$bx, [single]$by, [single]$bw, [single]$bh)
            $bx += $bw + $gap
        }
    } else {
        $bw = $t * 0.085; $gap = $t * 0.07
        $total = 5 * $bw + 4 * $gap
        $bx = $pad + ($t - $total) / 2
        foreach ($h in $bars) {
            $bh = $t * $h
            $g.FillPath($brush, (RoundedRect $bx ($pad + ($t - $bh) / 2) $bw $bh ($bw / 2)))
            $bx += $bw + $gap
        }
    }
    $g.Dispose()
    $ms = New-Object IO.MemoryStream
    $bmp.Save($ms, [Drawing.Imaging.ImageFormat]::Png)
    if ($Preview) {
        New-Item -ItemType Directory -Force $Preview | Out-Null
        $bmp.Save((Join-Path $Preview "icon-$size.png"), [Drawing.Imaging.ImageFormat]::Png)
    }
    $bmp.Dispose()
    , $ms.ToArray()
}

$images = foreach ($s in $sizes) { , (RenderPng $s) }

# ICO: ICONDIR, one ICONDIRENTRY per image, then the PNG data.
$fs = New-Object IO.MemoryStream
$w = New-Object IO.BinaryWriter($fs)
$w.Write([UInt16]0); $w.Write([UInt16]1); $w.Write([UInt16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $s = $sizes[$i]; $len = $images[$i].Length
    $dim = if ($s -ge 256) { 0 } else { $s }
    $w.Write([byte]$dim); $w.Write([byte]$dim); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([UInt16]1); $w.Write([UInt16]32); $w.Write([UInt32]$len); $w.Write([UInt32]$offset)
    $offset += $len
}
foreach ($img in $images) { $w.Write($img) }
$w.Flush()
[IO.File]::WriteAllBytes($Out, $fs.ToArray())
Write-Host "wrote $Out ($($sizes -join ', ') px)"
