<#
.SYNOPSIS
    Builds dist\SECTOR-9-<version>-Windows-Setup.exe from a release zip made by tools\package.ps1.

        powershell -ExecutionPolicy Bypass -File installer\build.ps1 [-Zip dist\SECTOR-9-0.3.1-win64.zip]

    Without -Zip it takes the newest dist\SECTOR-9-<version>-win64*.zip of the version in
    plugin\CMakeLists.txt. The zip is unpacked into dist\stage, Inno Setup (ISCC.exe) compiles
    installer\SECTOR-9.iss, and a .sha256 is written beside the Setup.exe.
#>
param([string] $Zip, [string] $Iscc = (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'))
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $repo 'dist'

$cmake = Get-Content (Join-Path $repo 'plugin\CMakeLists.txt') -Raw
if ($cmake -notmatch 'project\s*\(\s*SECTOR9\s+VERSION\s+([0-9.]+)') { throw 'no VERSION in plugin\CMakeLists.txt' }
$version = $Matches[1]

if (-not $Zip) {
    $Zip = Get-ChildItem $dist -Filter "SECTOR-9-$version-win64*.zip" | Sort-Object LastWriteTime -Descending |
        Select-Object -First 1 -ExpandProperty FullName
    if (-not $Zip) { throw "no dist\SECTOR-9-$version-win64*.zip: run tools\package.ps1 first" }
}
if (-not (Test-Path $Iscc)) { throw "Inno Setup not found at $Iscc" }

$stage = Join-Path $dist 'stage'
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
$tmp = Join-Path $dist 'stage-unzip'
if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
Expand-Archive -Path $Zip -DestinationPath $tmp
$top = Get-ChildItem $tmp -Directory | Select-Object -First 1
Move-Item $top.FullName $stage
Remove-Item -Recurse -Force $tmp
foreach ($need in 'VST3\SECTOR-9.vst3', 'CLAP\SECTOR-9.clap', 'Standalone\SECTOR-9.exe', 'LICENSE', 'THIRD-PARTY.txt') {
    if (-not (Test-Path (Join-Path $stage $need))) { throw "$need missing from $Zip" }
}
Write-Host "payload: $Zip ($((Get-Content (Join-Path $stage 'BUILD.txt') -TotalCount 1)))"

& $Iscc "/DAppVersion=$version" "/DPayload=$stage" (Join-Path $PSScriptRoot 'SECTOR-9.iss')
if ($LASTEXITCODE -ne 0) { throw 'ISCC failed' }

$setup = Join-Path $dist "SECTOR-9-$version-Windows-Setup.exe"
$hash = (Get-FileHash $setup -Algorithm SHA256).Hash.ToLower()
"$hash  $(Split-Path -Leaf $setup)" | Set-Content -Encoding ascii "$setup.sha256"
Write-Host "built $setup" -ForegroundColor Green
Write-Host "sha256 $hash"
