<#
.SYNOPSIS
    Generates branding assets for the WinLite++ NSIS installer.
.DESCRIPTION
    Creates installer-only visual assets styled with WinLite++'s default
    Material 3 Expressive dark palette (#121318, #1A1B21, #374479, #B8C4FF, #E4BAD9):
      - winlite-pp.ico  (multi-size PNG-in-ICO: 16, 24, 32, 48, 64, 128, 256 px)
      - welcome.bmp     (164x314 24-bit BMP for MUI2 Welcome/Finish sidebar)
      - header.bmp      (150x57 24-bit BMP for MUI2 header banner)
#>
[CmdletBinding()]
param(
    [string]$OutDir = $PSScriptRoot
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing

function New-RoundedRectPath {
    param([float]$X, [float]$Y, [float]$W, [float]$H, [float]$R)
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = $R * 2.0
    if ($d -gt $W) { $d = $W }
    if ($d -gt $H) { $d = $H }
    $path.AddArc($X, $Y, $d, $d, 180, 90)
    $path.AddArc($X + $W - $d, $Y, $d, $d, 270, 90)
    $path.AddArc($X + $W - $d, $Y + $H - $d, $d, $d, 0, 90)
    $path.AddArc($X, $Y + $H - $d, $d, $d, 90, 90)
    $path.CloseFigure()
    return $path
}

function Draw-ShellEmblem {
    param(
        [System.Drawing.Graphics]$G,
        [float]$CenterX,
        [float]$CenterY,
        [float]$Radius
    )

    # Outer soft glow behind crescent
    $glowPath = New-Object System.Drawing.Drawing2D.GraphicsPath
    $gr = $Radius * 1.38
    $glowPath.AddEllipse($CenterX - $gr, $CenterY - $gr, $gr * 2, $gr * 2)
    $glowBrush = New-Object System.Drawing.Drawing2D.PathGradientBrush($glowPath)
    $glowBrush.CenterColor = [System.Drawing.Color]::FromArgb(72, 184, 196, 255)
    $glowBrush.SurroundColors = @([System.Drawing.Color]::FromArgb(0, 55, 68, 121))
    $G.FillPath($glowBrush, $glowPath)
    $glowBrush.Dispose()
    $glowPath.Dispose()

    # Crescent moon built via Path exclusion (outer circle minus offset inner circle)
    $outerPath = New-Object System.Drawing.Drawing2D.GraphicsPath
    $outerPath.AddEllipse($CenterX - $Radius, $CenterY - $Radius, $Radius * 2, $Radius * 2)

    $cutR = $Radius * 0.78
    $cutX = $CenterX + $Radius * 0.34
    $cutY = $CenterY - $Radius * 0.22
    $cutPath = New-Object System.Drawing.Drawing2D.GraphicsPath
    $cutPath.AddEllipse($cutX - $cutR, $cutY - $cutR, $cutR * 2, $cutR * 2)

    $region = New-Object System.Drawing.Region($outerPath)
    $region.Exclude($cutPath)

    $rect = New-Object System.Drawing.RectangleF(
        ($CenterX - $Radius), ($CenterY - $Radius), ($Radius * 2), ($Radius * 2))
    $moonBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        $rect,
        [System.Drawing.Color]::FromArgb(255, 220, 225, 255), # #DCE1FF
        [System.Drawing.Color]::FromArgb(255, 184, 196, 255), # #B8C4FF
        45.0)
    $moonBrush.SetBlendTriangularShape(0.6)
    $G.FillRegion($moonBrush, $region)
    $moonBrush.Dispose()
    $region.Dispose()
    $cutPath.Dispose()
    $outerPath.Dispose()

    # Four-point star sparkle (#E4BAD9 tertiary accent)
    $sx = $CenterX + $Radius * 0.44
    $sy = $CenterY - $Radius * 0.34
    $so = $Radius * 0.34
    $si = $so * 0.28
    $pts = [System.Drawing.PointF[]]@(
        (New-Object System.Drawing.PointF($sx, ($sy - $so))),
        (New-Object System.Drawing.PointF(($sx + $si), ($sy - $si))),
        (New-Object System.Drawing.PointF(($sx + $so), $sy)),
        (New-Object System.Drawing.PointF(($sx + $si), ($sy + $si))),
        (New-Object System.Drawing.PointF($sx, ($sy + $so))),
        (New-Object System.Drawing.PointF(($sx - $si), ($sy + $si))),
        (New-Object System.Drawing.PointF(($sx - $so), $sy)),
        (New-Object System.Drawing.PointF(($sx - $si), ($sy - $si)))
    )
    $starBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 228, 186, 217))
    $G.FillPolygon($starBrush, $pts)
    $starBrush.Dispose()
}

function New-IconPngBytes {
    param([int]$Size)
    $bmp = New-Object System.Drawing.Bitmap($Size, $Size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)

    $pad = [Math]::Max(1.0, $Size * 0.05)
    $box = $Size - ($pad * 2.0)
    $rad = $box * 0.26
    $bgPath = New-RoundedRectPath -X $pad -Y $pad -W $box -H $box -R $rad

    $bgRect = New-Object System.Drawing.RectangleF($pad, $pad, $box, $box)
    $bgBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        $bgRect,
        [System.Drawing.Color]::FromArgb(255, 36, 43, 74),  # deep indigo-slate
        [System.Drawing.Color]::FromArgb(255, 18, 19, 24),  # #121318
        135.0)
    $g.FillPath($bgBrush, $bgPath)
    $bgBrush.Dispose()

    # Subtle outer frame border echoing the shell screen frame
    $penWidth = [Math]::Max(1.0, $Size * 0.032)
    $borderPen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(140, 184, 196, 255), $penWidth)
    $g.DrawPath($borderPen, $bgPath)
    $borderPen.Dispose()
    $bgPath.Dispose()

    # Minimal left bar accent hint for larger icon sizes
    if ($Size -ge 32) {
        $barW = [Math]::Max(2.0, $Size * 0.065)
        $barX = $pad + ($Size * 0.085)
        $barY = $pad + ($Size * 0.22)
        $barH = $box - ($Size * 0.44)
        $barPath = New-RoundedRectPath -X $barX -Y $barY -W $barW -H $barH -R ($barW / 2.0)
        $barBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(130, 184, 196, 255))
        $g.FillPath($barBrush, $barPath)
        $barBrush.Dispose()
        $barPath.Dispose()
        Draw-ShellEmblem -G $g -CenterX ($Size * 0.54) -CenterY ($Size * 0.50) -Radius ($Size * 0.26)
    } else {
        Draw-ShellEmblem -G $g -CenterX ($Size * 0.50) -CenterY ($Size * 0.50) -Radius ($Size * 0.29)
    }

    $g.Dispose()
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    $bytes = $ms.ToArray()
    $ms.Dispose()
    return ,$bytes
}

function Write-MultiSizeIco {
    param([string]$Path, [int[]]$Sizes)
    $frames = @()
    foreach ($sz in $Sizes) {
        $frames += ,@{ Size = $sz; Data = (New-IconPngBytes -Size $sz) }
    }

    $fs = [System.IO.File]::Create($Path)
    $bw = New-Object System.IO.BinaryWriter($fs)
    try {
        # ICONDIR header
        $bw.Write([uint16]0)
        $bw.Write([uint16]1)
        $bw.Write([uint16]$frames.Count)

        $offset = 6 + (16 * $frames.Count)
        foreach ($f in $frames) {
            $dim = if ($f.Size -ge 256) { [byte]0 } else { [byte]$f.Size }
            $bw.Write($dim)                          # width
            $bw.Write($dim)                          # height
            $bw.Write([byte]0)                       # color count
            $bw.Write([byte]0)                       # reserved
            $bw.Write([uint16]1)                     # color planes
            $bw.Write([uint16]32)                    # bits per pixel
            $bw.Write([uint32]$f.Data.Length)        # image size
            $bw.Write([uint32]$offset)               # image offset
            $offset += $f.Data.Length
        }
        foreach ($f in $frames) {
            $bw.Write([byte[]]$f.Data)
        }
    } finally {
        $bw.Dispose()
        $fs.Dispose()
    }
}

function Write-WelcomeBmp {
    param([string]$Path)
    $w = 164; $h = 314
    $bmp = New-Object System.Drawing.Bitmap($w, $h, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::ClearTypeGridFit

    $rect = New-Object System.Drawing.Rectangle(0, 0, $w, $h)
    $bg = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        $rect,
        [System.Drawing.Color]::FromArgb(255, 29, 34, 58),
        [System.Drawing.Color]::FromArgb(255, 13, 14, 19),
        110.0)
    $g.FillRectangle($bg, $rect)
    $bg.Dispose()

    # Accent vertical strip on right edge
    $accentPen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(160, 184, 196, 255), 2.0)
    $g.DrawLine($accentPen, ($w - 1), 0, ($w - 1), $h)
    $accentPen.Dispose()

    # Decorative rounded border silhouette echoing the shell frame
    $framePath = New-RoundedRectPath -X 14 -Y 16 -W ($w - 28) -H ($h - 32) -R 16
    $framePen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(45, 220, 225, 255), 1.5)
    $g.DrawPath($framePen, $framePath)
    $framePen.Dispose()
    $framePath.Dispose()

    # Soft ambient bloom
    $bloomPath = New-Object System.Drawing.Drawing2D.GraphicsPath
    $bloomPath.AddEllipse(-20, 36, 204, 204)
    $bloomBrush = New-Object System.Drawing.Drawing2D.PathGradientBrush($bloomPath)
    $bloomBrush.CenterColor = [System.Drawing.Color]::FromArgb(56, 55, 68, 121)
    $bloomBrush.SurroundColors = @([System.Drawing.Color]::FromArgb(0, 18, 19, 24))
    $g.FillPath($bloomBrush, $bloomPath)
    $bloomBrush.Dispose()
    $bloomPath.Dispose()

    # Emblem
    Draw-ShellEmblem -G $g -CenterX ($w / 2.0) -CenterY 124 -Radius 34

    # Subtle dot accents
    $dotBrush1 = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(140, 184, 196, 255))
    $dotBrush2 = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(120, 228, 186, 217))
    $g.FillEllipse($dotBrush1, 34, 62, 3, 3)
    $g.FillEllipse($dotBrush2, 126, 86, 3, 3)
    $g.FillEllipse($dotBrush1, 44, 186, 2.5, 2.5)
    $dotBrush1.Dispose()
    $dotBrush2.Dispose()

    # Brand text at bottom
    $fontTitle = New-Object System.Drawing.Font("Segoe UI", 12, [System.Drawing.FontStyle]::Bold)
    $fontSub = New-Object System.Drawing.Font("Segoe UI", 8, [System.Drawing.FontStyle]::Regular)
    $sf = New-Object System.Drawing.StringFormat
    $sf.Alignment = [System.Drawing.StringAlignment]::Center
    $titleBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 227, 225, 233))
    $subBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 198, 197, 208))

    $g.DrawString("WinLite++", $fontTitle, $titleBrush, ($w / 2.0), 218, $sf)
    $g.DrawString("Native Desktop Shell", $fontSub, $subBrush, ($w / 2.0), 242, $sf)
    $g.DrawString("Direct2D  |  C++20", $fontSub, $subBrush, ($w / 2.0), 258, $sf)

    $fontTitle.Dispose()
    $fontSub.Dispose()
    $titleBrush.Dispose()
    $subBrush.Dispose()
    $sf.Dispose()
    $g.Dispose()

    $bmp.Save($Path, [System.Drawing.Imaging.ImageFormat]::Bmp)
    $bmp.Dispose()
}

function Write-HeaderBmp {
    param([string]$Path)
    $w = 150; $h = 57
    $bmp = New-Object System.Drawing.Bitmap($w, $h, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias

    $rect = New-Object System.Drawing.Rectangle(0, 0, $w, $h)
    $bg = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        $rect,
        [System.Drawing.Color]::FromArgb(255, 24, 27, 42),
        [System.Drawing.Color]::FromArgb(255, 42, 51, 92),
        0.0)
    $g.FillRectangle($bg, $rect)
    $bg.Dispose()

    # Thin bottom accent line
    $linePen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(190, 184, 196, 255), 1.5)
    $g.DrawLine($linePen, 0, ($h - 1), $w, ($h - 1))
    $linePen.Dispose()

    Draw-ShellEmblem -G $g -CenterX 118 -CenterY 28 -Radius 16

    $g.Dispose()
    $bmp.Save($Path, [System.Drawing.Imaging.ImageFormat]::Bmp)
    $bmp.Dispose()
}

New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

$icoPath = Join-Path $OutDir "winlite-pp.ico"
$welcomePath = Join-Path $OutDir "welcome.bmp"
$headerPath = Join-Path $OutDir "header.bmp"

Write-MultiSizeIco -Path $icoPath -Sizes @(16, 24, 32, 48, 64, 128, 256)
Write-WelcomeBmp -Path $welcomePath
Write-HeaderBmp -Path $headerPath

Write-Host "Generated installer assets in '$OutDir':" -ForegroundColor Green
Get-Item $icoPath, $welcomePath, $headerPath | Select-Object Name, Length
