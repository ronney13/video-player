# Gera os assets visuais do projeto:
#   assets\app.ico         icone do app (multi-tamanho, entradas PNG)
#   assets\wizard.bmp      imagem lateral do assistente do Inno Setup
#   assets\wizard-small.bmp imagem pequena do assistente
#
# Uso: powershell -ExecutionPolicy Bypass -File tools\make-assets.ps1

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing

$root   = Split-Path -Parent $PSScriptRoot
$assets = Join-Path $root "assets"
New-Item -ItemType Directory -Force $assets | Out-Null

$accent1 = [System.Drawing.Color]::FromArgb(255, 139, 92, 246)   # roxo
$accent2 = [System.Drawing.Color]::FromArgb(255, 34, 211, 238)   # ciano
$bgDark  = [System.Drawing.Color]::FromArgb(255, 12, 12, 16)

function New-IconBitmap([int]$s) {
    $bmp = [System.Drawing.Bitmap]::new($s, $s)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.Clear([System.Drawing.Color]::Transparent)

    # quadrado arredondado com gradiente
    $r = [Math]::Max(2.0, $s * 0.22)
    $d = $r * 2
    $path = [System.Drawing.Drawing2D.GraphicsPath]::new()
    $path.AddArc(0, 0, $d, $d, 180, 90)
    $path.AddArc($s - $d, 0, $d, $d, 270, 90)
    $path.AddArc($s - $d, $s - $d, $d, $d, 0, 90)
    $path.AddArc(0, $s - $d, $d, $d, 90, 90)
    $path.CloseFigure()

    $brush = [System.Drawing.Drawing2D.LinearGradientBrush]::new(
        [System.Drawing.PointF]::new(0, 0),
        [System.Drawing.PointF]::new($s, $s),
        $accent1, $accent2)
    $g.FillPath($brush, $path)

    # triângulo de play branco
    $cx = $s * 0.54; $cy = $s * 0.5; $w = $s * 0.26
    $tri = @(
        [System.Drawing.PointF]::new(($cx - $w * 0.45), ($cy - $w)),
        [System.Drawing.PointF]::new(($cx - $w * 0.45), ($cy + $w)),
        [System.Drawing.PointF]::new(($cx + $w * 0.8), $cy)
    )
    $white = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::White)
    $g.FillPolygon($white, $tri)

    $g.Dispose()
    return $bmp
}

# ---- ICO multi-tamanho (entradas PNG) ----
$sizes = 16, 24, 32, 48, 64, 128, 256
$pngs = @()
foreach ($s in $sizes) {
    $bmp = New-IconBitmap $s
    $ms = [System.IO.MemoryStream]::new()
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $pngs += ,@($s, $ms.ToArray())
    $bmp.Dispose()
}

$ico = [System.IO.MemoryStream]::new()
$bw = [System.IO.BinaryWriter]::new($ico)
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$pngs.Count)
$offset = 6 + 16 * $pngs.Count
foreach ($p in $pngs) {
    $size = $p[0]; $data = $p[1]
    $dim = if ($size -ge 256) { 0 } else { $size }
    $bw.Write([byte]$dim); $bw.Write([byte]$dim)
    $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([UInt16]1); $bw.Write([UInt16]32)
    $bw.Write([UInt32]$data.Length)
    $bw.Write([UInt32]$offset)
    $offset += $data.Length
}
foreach ($p in $pngs) { $bw.Write($p[1]) }
$bw.Flush()
[System.IO.File]::WriteAllBytes((Join-Path $assets "app.ico"), $ico.ToArray())
Write-Host "app.ico ok" -ForegroundColor Green

# ---- Imagens do assistente do Inno Setup ----
function New-WizardImage([int]$w, [int]$h, [string]$file) {
    $bmp = [System.Drawing.Bitmap]::new($w, $h, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias

    $bg = [System.Drawing.Drawing2D.LinearGradientBrush]::new(
        [System.Drawing.Point]::new(0, 0),
        [System.Drawing.Point]::new($w, $h),
        $bgDark,
        [System.Drawing.Color]::FromArgb(255, 30, 18, 60))
    $g.FillRectangle($bg, 0, 0, $w, $h)

    # círculo com gradiente + play
    $d = [Math]::Min($w, $h) * 0.55
    $x = ($w - $d) / 2; $y = ($h - $d) / 2
    $circ = [System.Drawing.Drawing2D.LinearGradientBrush]::new(
        [System.Drawing.PointF]::new($x, $y),
        [System.Drawing.PointF]::new(($x + $d), ($y + $d)),
        $accent1, $accent2)
    $g.FillEllipse($circ, $x, $y, $d, $d)

    $cx = $x + $d * 0.54; $cy = $y + $d * 0.5; $t = $d * 0.17
    $tri = @(
        [System.Drawing.PointF]::new(($cx - $t * 0.5), ($cy - $t)),
        [System.Drawing.PointF]::new(($cx - $t * 0.5), ($cy + $t)),
        [System.Drawing.PointF]::new(($cx + $t), $cy)
    )
    $white = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::White)
    $g.FillPolygon($white, $tri)

    $g.Dispose()
    $bmp.Save($file, [System.Drawing.Imaging.ImageFormat]::Bmp)
    $bmp.Dispose()
}

New-WizardImage 164 314 (Join-Path $assets "wizard.bmp")
New-WizardImage 55 55 (Join-Path $assets "wizard-small.bmp")
Write-Host "wizard.bmp / wizard-small.bmp ok" -ForegroundColor Green
