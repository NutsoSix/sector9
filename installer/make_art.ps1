<#
.SYNOPSIS
    Draws the installer artwork from plugin\Resources\icon.png: icon.ico (256/48/32/16, PNG entries) and
    the wizard images wizard_side@Nx.png (164x314 at 100 %) and wizard_small@Nx.png (55x55), N = 1..3.
    Colours from plugin\Source\Theme.h. Run: powershell -File installer\make_art.ps1
#>
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$here = $PSScriptRoot
$src = [System.Drawing.Image]::FromFile((Join-Path (Split-Path -Parent $here) 'plugin\Resources\icon.png'))

function New-Png([int] $w, [int] $h, [scriptblock] $draw, [string] $path) {
    $bmp = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'; $g.InterpolationMode = 'HighQualityBicubic'; $g.TextRenderingHint = 'AntiAliasGridFit'
    & $draw $g $w $h
    $g.Dispose(); $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
}

$bg = [System.Drawing.ColorTranslator]::FromHtml('#1b1d20')
$title = [System.Drawing.ColorTranslator]::FromHtml('#2a2e33')
$orange = [System.Drawing.ColorTranslator]::FromHtml('#ff7a1a')
$cyan = [System.Drawing.ColorTranslator]::FromHtml('#7cf0c4')
$sub = [System.Drawing.ColorTranslator]::FromHtml('#a9b0b8')

foreach ($n in 1..3) {
    New-Png (164 * $n) (314 * $n) {
        param($g, $w, $h)
        $g.Clear($bg)
        $g.FillRectangle((New-Object System.Drawing.SolidBrush $title), 0, [int]($h * 0.62), $w, [int]($h * 0.38))
        $g.FillRectangle((New-Object System.Drawing.SolidBrush $orange), 0, [int]($h * 0.62), $w, [int](3 * $n))
        $s = [int]($w * 0.74); $g.DrawImage($src, [int](($w - $s) / 2), [int]($h * 0.12), $s, $s)
        $f1 = New-Object System.Drawing.Font 'Segoe UI', (15 * $n), ([System.Drawing.FontStyle]::Bold), ([System.Drawing.GraphicsUnit]::Pixel)
        $f2 = New-Object System.Drawing.Font 'Segoe UI', (10 * $n), ([System.Drawing.FontStyle]::Regular), ([System.Drawing.GraphicsUnit]::Pixel)
        $c = New-Object System.Drawing.StringFormat; $c.Alignment = 'Center'
        $g.DrawString('SECTOR-9', $f1, (New-Object System.Drawing.SolidBrush $orange), (New-Object System.Drawing.RectangleF 0, ($h * 0.67), $w, (24 * $n)), $c)
        $g.DrawString('LEGACY DISK SAMPLER', $f2, (New-Object System.Drawing.SolidBrush $cyan), (New-Object System.Drawing.RectangleF 0, ($h * 0.67 + 22 * $n), $w, (16 * $n)), $c)
        $g.DrawString("Akai  E-mu  Ensoniq`nKurzweil  Roland", $f2, (New-Object System.Drawing.SolidBrush $sub), (New-Object System.Drawing.RectangleF 0, ($h * 0.67 + 46 * $n), $w, (32 * $n)), $c)
    } (Join-Path $here "wizard_side@${n}x.png")
    New-Png (55 * $n) (55 * $n) { param($g, $w, $h) $g.Clear($bg); $g.DrawImage($src, 0, 0, $w, $h) } (Join-Path $here "wizard_small@${n}x.png")
}

# icon.ico with PNG-compressed entries (Windows Vista and later read them).
$sizes = 256, 48, 32, 16
$pngs = foreach ($s in $sizes) {
    $bmp = New-Object System.Drawing.Bitmap $s, $s
    $g = [System.Drawing.Graphics]::FromImage($bmp); $g.InterpolationMode = 'HighQualityBicubic'; $g.DrawImage($src, 0, 0, $s, $s); $g.Dispose()
    $ms = New-Object System.IO.MemoryStream; $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
    , $ms.ToArray()
}
$out = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter $out
$bw.Write([uint16]0); $bw.Write([uint16]1); $bw.Write([uint16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $d = if ($sizes[$i] -ge 256) { 0 } else { $sizes[$i] }
    $bw.Write([byte]$d); $bw.Write([byte]$d); $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([uint16]1); $bw.Write([uint16]32); $bw.Write([uint32]$pngs[$i].Length); $bw.Write([uint32]$offset)
    $offset += $pngs[$i].Length
}
foreach ($p in $pngs) { $bw.Write([byte[]]$p) }
$bw.Flush(); [System.IO.File]::WriteAllBytes((Join-Path $here 'icon.ico'), $out.ToArray())
$src.Dispose()
Write-Host "artwork written to $here"
