Add-Type -AssemblyName System.Drawing
$W = 1024; $H = 512
$bmp = New-Object System.Drawing.Bitmap $W, $H, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
$g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAliasGridFit
$g.Clear([System.Drawing.Color]::FromArgb(0, 0, 0, 0))

# Ribbon
$rx = 624; $ry = 82; $rw = 384; $rh = 58; $rad = 12
$path = New-Object System.Drawing.Drawing2D.GraphicsPath
$path.AddArc($rx, $ry, $rad * 2, $rad * 2, 180, 90)
$path.AddArc($rx + $rw - $rad * 2, $ry, $rad * 2, $rad * 2, 270, 90)
$path.AddArc($rx + $rw - $rad * 2, $ry + $rh - $rad * 2, $rad * 2, $rad * 2, 0, 90)
$path.AddArc($rx, $ry + $rh - $rad * 2, $rad * 2, $rad * 2, 90, 90)
$path.CloseFigure()
$rectF = New-Object System.Drawing.RectangleF $rx, $ry, $rw, $rh
$ribbonBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush $rectF, ([System.Drawing.Color]::FromArgb(235, 122, 22, 10)), ([System.Drawing.Color]::FromArgb(240, 58, 12, 8)), 90.0
$g.FillPath($ribbonBrush, $path)
$borderPen = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 255, 214, 92)), 3.5
$borderPen.LineJoin = [System.Drawing.Drawing2D.LineJoin]::Round
$g.DrawPath($borderPen, $path)
$innerPen = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(200, 70, 18, 6)), 2
$g.DrawPath($innerPen, $path)

# Text
$family = New-Object System.Drawing.FontFamily 'Showcard Gothic'
$font = New-Object System.Drawing.Font $family, 34, ([System.Drawing.FontStyle]::Regular), ([System.Drawing.GraphicsUnit]::Point)
$fmt = New-Object System.Drawing.StringFormat
$fmt.Alignment = [System.Drawing.StringAlignment]::Center
$fmt.LineAlignment = [System.Drawing.StringAlignment]::Center
$textRect = New-Object System.Drawing.RectangleF $rx, ($ry - 2), $rw, $rh
$gp = New-Object System.Drawing.Drawing2D.GraphicsPath
$gp.AddString('RECOMPILED', $family, 0, 42, $textRect, $fmt)

# shadow
$shadowMatrix = New-Object System.Drawing.Drawing2D.Matrix
$shadowMatrix.Translate(2, 3)
$shadowPath = $gp.Clone()
$shadowPath.Transform($shadowMatrix)
$shadowBrush = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(190, 20, 5, 2))
$g.FillPath($shadowBrush, $shadowPath)

# outline
$outlinePen = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 46, 12, 4)), 4
$outlinePen.LineJoin = [System.Drawing.Drawing2D.LineJoin]::Round
$g.DrawPath($outlinePen, $gp)

# gradient fill
$textBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush $textRect, ([System.Drawing.Color]::FromArgb(255, 255, 246, 168)), ([System.Drawing.Color]::FromArgb(255, 255, 176, 38)), 90.0
$textBrush.SetSigmaBellShape(0.35, 0.65)
$g.FillPath($textBrush, $gp)

$g.Dispose()
$bmp.Save((Join-Path $PSScriptRoot 'badge_preview.png'), [System.Drawing.Imaging.ImageFormat]::Png)
# Also save a preview over the logo for inspection.
$logoPath = Join-Path $PSScriptRoot '..\title_us_full.png'
if (Test-Path $logoPath) {
  $logo = [System.Drawing.Image]::FromFile($logoPath)
  $comp = New-Object System.Drawing.Bitmap $W, $H, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $cg = [System.Drawing.Graphics]::FromImage($comp)
  $cg.Clear([System.Drawing.Color]::FromArgb(255, 30, 30, 30))
  $cg.DrawImage($logo, 0, 0, $W, $H)
  $cg.DrawImage($bmp, 0, 0, $W, $H)
  $cg.Dispose(); $logo.Dispose()
  $comp.Save((Join-Path $PSScriptRoot 'badge_on_logo.png'), [System.Drawing.Imaging.ImageFormat]::Png)
  $comp.Dispose()
}
# Dump raw BGRA for Python compositor
$data = $bmp.LockBits((New-Object System.Drawing.Rectangle 0, 0, $W, $H), [System.Drawing.Imaging.ImageLockMode]::ReadOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$bytes = New-Object byte[] ($data.Stride * $H)
[System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $bytes, 0, $bytes.Length)
$bmp.UnlockBits($data)
[System.IO.File]::WriteAllBytes((Join-Path $PSScriptRoot 'badge_bgra.raw'), $bytes)
$bmp.Dispose()
Write-Output "badge written"


