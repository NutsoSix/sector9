<#
.SYNOPSIS
    Builds SECTOR-9 (Release) and packs the Windows release: dist\SECTOR-9-<version>-win64.zip.

.DESCRIPTION
    Run from the repository (no administrator shell needed):

        powershell -ExecutionPolicy Bypass -File tools\package.ps1

    The version is the one in plugin/CMakeLists.txt. The working tree must be clean: every build is stamped
    with the git commit it came from (footer, PREFS > ABOUT), and a package must match that commit.

    The zip holds the VST3, the CLAP plugin and the standalone app, with README.md, CHANGELOG.md, an
    INSTALL.txt, BUILD.txt (version, commit, checksums), THIRD-PARTY.txt and the licence texts of what the
    build contains (JUCE and its bundled libraries, the ASIO and VST3 SDKs, CLAP, the fonts), and SECTOR-9's
    own LICENSE (AGPLv3). Beside it, dist\SECTOR-9-<version>-source.zip holds the complete source of the
    commit (git archive), which the AGPLv3 asks to be published with the binaries. A .sha256 file beside
    each zip holds its checksum. Nothing is installed or uploaded.

.PARAMETER NoBuild
    Pack what was built last, without building (it must still come from the current commit).

.PARAMETER OutDir
    Where the zip goes (default: dist\ in the repository; git ignores it).

.PARAMETER AllowDirty
    Pack from a working tree with uncommitted changes (a test package: its name says so).
#>
param(
    [switch] $NoBuild,
    [string] $OutDir,
    [switch] $AllowDirty
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$build = Join-Path $repo 'plugin\build'
$out = Join-Path $build 'Sector9_artefacts\Release'
$deps = Join-Path $build '_deps'
if (-not $OutDir) { $OutDir = Join-Path $repo 'dist' }

function Fail([string] $message) { Write-Host "PACKAGE FAILED: $message" -ForegroundColor Red; exit 1 }

$cmake = Get-Content (Join-Path $repo 'plugin\CMakeLists.txt') -Raw
if ($cmake -notmatch 'project\(SECTOR9 VERSION (\d+\.\d+\.\d+)\)') { Fail 'no "project(SECTOR9 VERSION x.y.z)" in plugin/CMakeLists.txt' }
$version = $Matches[1]

$commit = (& git -C $repo rev-parse HEAD).Trim()
$short = (& git -C $repo rev-parse --short HEAD).Trim()
$dirty = & git -C $repo status --porcelain
if ($dirty -and -not $AllowDirty) { Fail "uncommitted changes (git status); commit them first, or pass -AllowDirty for a test package.`n$($dirty -join "`n")" }
$tag = & git -C $repo tag --points-at HEAD 2>$null | Where-Object { $_ -eq "v$version" }
$suffix = $(if ($dirty) { "-$short-dirty" } elseif (-not $tag) { "-$short" } else { '' })
$name = "SECTOR-9-$version-win64" + $suffix
$srcName = "SECTOR-9-$version-source" + $suffix

if (-not (Test-Path $build)) { Fail "no build folder at $build - configure first: cmake -S plugin -B plugin/build" }
if (-not $NoBuild) {
    Write-Host "building Sector9_VST3, Sector9_CLAP, Sector9_Standalone (Release) at $short..."
    & cmake --build $build --config Release --target Sector9_VST3 Sector9_CLAP Sector9_Standalone
    if ($LASTEXITCODE -ne 0) { Fail 'the build failed (see above); nothing was packed.' }
}

$binaries = [ordered] @{
    'VST3\SECTOR-9.vst3'        = (Join-Path $out 'VST3\SECTOR-9.vst3')
    'CLAP\SECTOR-9.clap'        = (Join-Path $out 'CLAP\SECTOR-9.clap')
    'Standalone\SECTOR-9.exe'   = (Join-Path $out 'Standalone\SECTOR-9.exe')
}
foreach ($b in $binaries.GetEnumerator()) { if (-not (Test-Path $b.Value)) { Fail "$($b.Key) was not built: $($b.Value) is missing." } }

# The build stamps its commit into the binaries (plugin/cmake/BuildInfo.cmake): refuse a stale build.
$exeText = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($binaries['Standalone\SECTOR-9.exe']))
if (-not $exeText.Contains($short)) { Fail "the built app does not carry commit ${short}: build again (leave out -NoBuild)." }

# The runtime is linked in (/MT, plugin/CMakeLists.txt): no packed binary may import the Visual C++
# Redistributable's DLLs, or it would not load on a computer without them.
$modules = @((Join-Path $binaries['VST3\SECTOR-9.vst3'] 'Contents\x86_64-win\SECTOR-9.vst3'), $binaries['CLAP\SECTOR-9.clap'], $binaries['Standalone\SECTOR-9.exe'])
foreach ($m in $modules) {
    $t = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($m))
    foreach ($dll in 'VCRUNTIME140', 'MSVCP140', 'VCRUNTIME140_1', 'CONCRT140') {
        if ($t.IndexOf("$dll.dll", [System.StringComparison]::OrdinalIgnoreCase) -ge 0) { Fail "$m imports $dll.dll: the runtime is not linked in (reconfigure the build)." }
    }
}

$stage = Join-Path $OutDir $name
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force -Path $stage | Out-Null
foreach ($b in $binaries.GetEnumerator()) {
    $dest = Join-Path $stage $b.Key
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dest) | Out-Null
    Copy-Item -Recurse -Force -Path $b.Value -Destination $dest
}
Copy-Item (Join-Path $repo 'README.md'), (Join-Path $repo 'CHANGELOG.md'), (Join-Path $repo 'LICENSE') $stage

# Licence texts: JUCE and the libraries inside its modules (not the Mac, Android and AAX ones, which a
# Windows build leaves out), the ASIO and VST3 SDKs among them; CLAP and its JUCE extensions; the fonts.
$lic = Join-Path $stage 'licenses'
New-Item -ItemType Directory -Force -Path $lic | Out-Null
$juce = Join-Path $deps 'juce-src'
if (-not (Test-Path $juce)) { Fail "JUCE's sources are not at $juce (configure the build first)." }
Copy-Item (Join-Path $juce 'LICENSE.md') (Join-Path $lic 'JUCE-LICENSE.md')
$skip = 'AAX', 'oboe', 'AudioUnitSDK'
Get-ChildItem -Recurse -File -Path (Join-Path $juce 'modules') |
    Where-Object { $_.Name -match '^(LICEN[CS]E|COPYING)' } |
    Where-Object { $rel = $_.FullName.Substring($juce.Length + 1); -not ($skip | Where-Object { $rel -match "\\$_\\" }) } |
    ForEach-Object {
        $rel = $_.FullName.Substring((Join-Path $juce 'modules').Length + 1)
        Copy-Item $_.FullName (Join-Path $lic ('JUCE-' + ($rel -replace '[\\/]', '_')))
    }
$clap = Join-Path $deps 'clap_juce_extensions-src'
Copy-Item (Join-Path $clap 'LICENSE.md') (Join-Path $lic 'clap-juce-extensions-LICENSE.md')
Copy-Item (Join-Path $clap 'clap-libs\clap\LICENSE') (Join-Path $lic 'clap-LICENSE.txt')
Copy-Item (Join-Path $clap 'clap-libs\clap-helpers\LICENSE') (Join-Path $lic 'clap-helpers-LICENSE.txt')
Get-ChildItem (Join-Path $repo 'plugin\Resources\fonts') -Filter 'OFL-*.txt' | Copy-Item -Destination $lic

@"
SECTOR-9 $version - third-party software in this package

The licence texts are in the licenses folder.

- JUCE 8 (juce.com): AGPLv3, or the commercial JUCE licence. licenses\JUCE-LICENSE.md lists the libraries
  bundled in its modules; their own texts are the licenses\JUCE-* files.
- Steinberg ASIO SDK (in the standalone app, through JUCE): GPLv3, or Steinberg's proprietary ASIO
  licence. licenses\JUCE-juce_audio_devices_native_asio_LICENSE.txt
- Steinberg VST3 SDK (through JUCE): MIT. licenses\JUCE-juce_audio_processors_headless_format_types_VST3_SDK_LICENSE.txt
- CLAP and clap-helpers (Alexandre Bique): MIT. licenses\clap-LICENSE.txt, licenses\clap-helpers-LICENSE.txt
- clap-juce-extensions (Paul Walker): MIT. licenses\clap-juce-extensions-LICENSE.md
- Fonts Chakra Petch and VT323: SIL Open Font License 1.1. licenses\OFL-*.txt

SECTOR-9 is copyright (C) 2026 NutsoSix and free software under the GNU Affero General Public License,
version 3: see LICENSE. Its
complete source, with what is needed to build this package, is $srcName.zip, published beside this
package. JUCE is used under its AGPLv3 option and the ASIO SDK under GPLv3, which the AGPLv3 allows
combining with it (section 13).

The disk formats were read from documentation and from the sources of akaiutil and EnsoniqFS (GPL-2.0),
emu3fs and emu3bm (GPL), mpc2emu (GPL), epstool (no licence), samplerdisc (MIT) and the S-760 Emulator
(BSD), as documentation, with one exception: two tables of the E-mu Emulator III's values, its envelope
times and pan steps, are taken from emu3bm (David Garcia Goni, GPLv3), whose licence combines with the
AGPLv3. No other code from these projects is in SECTOR-9.

The C and C++ runtime (Microsoft Visual C++) is linked into the binaries, under Microsoft's licence for
the Visual Studio runtime libraries; nothing else needs installing.
"@ | Set-Content -Encoding UTF8 (Join-Path $stage 'THIRD-PARTY.txt')

@"
SECTOR-9 $version for Windows x64

Needs: Windows 10 or 11, 64-bit. Nothing else: the C++ runtime is built in.

Install (close your DAW first):
- VST3: copy the folder VST3\SECTOR-9.vst3 to C:\Program Files\Common Files\VST3\
- CLAP: copy CLAP\SECTOR-9.clap to C:\Program Files\Common Files\CLAP\
- Standalone: copy Standalone\SECTOR-9.exe anywhere (for example %LOCALAPPDATA%\Programs\SECTOR-9) and run it.
Then rescan plugins in the DAW. SECTOR-9 is an instrument, vendor Sector9.

Disk images: drag them onto the plugin window, or set crate folders on PREFS. The README lists every
format it reads and what has been checked on real disks.

When reporting a problem, quote the footer at the bottom of the window (version and commit).

Licence: GNU AGPLv3 (LICENSE); the source is $srcName.zip, beside this package. THIRD-PARTY.txt lists
what SECTOR-9 is built with.
"@ | Set-Content -Encoding UTF8 (Join-Path $stage 'INSTALL.txt')

$sums = foreach ($b in $binaries.Keys) {
    $file = Join-Path $stage $b
    if ((Get-Item $file).PSIsContainer) { $file = Get-ChildItem -Recurse -File $file | Where-Object { $_.Extension -eq '.vst3' } | Select-Object -First 1 -ExpandProperty FullName }
    "{0}  {1}" -f (Get-FileHash -Algorithm SHA256 $file).Hash.ToLower(), $file.Substring($stage.Length + 1)
}
@"
SECTOR-9 $version
commit  $commit$(if ($dirty) { ' plus uncommitted changes' })
packed  $(Get-Date -Format 'yyyy-MM-dd HH:mm')

SHA256
$($sums -join "`n")
"@ | Set-Content -Encoding UTF8 (Join-Path $stage 'BUILD.txt')

$zip = Join-Path $OutDir "$name.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
Compress-Archive -Path $stage -DestinationPath $zip
$hash = (Get-FileHash -Algorithm SHA256 $zip).Hash.ToLower()
"$hash  $name.zip" | Set-Content -Encoding ASCII "$zip.sha256"
Remove-Item -Recurse -Force $stage

# The complete source of this commit (git archive: tracked files only), for the AGPLv3: it is published with
# the binary package. A dirty tree packs HEAD's source, which the -dirty name already flags.
$srcZip = Join-Path $OutDir "$srcName.zip"
if (Test-Path $srcZip) { Remove-Item -Force $srcZip }
& git -C $repo archive --format=zip --prefix="$srcName/" -o $srcZip HEAD
if ($LASTEXITCODE -ne 0) { Fail 'git archive failed: no source package.' }
"{0}  {1}" -f (Get-FileHash -Algorithm SHA256 $srcZip).Hash.ToLower(), "$srcName.zip" | Set-Content -Encoding ASCII "$srcZip.sha256"

Write-Host "packed $zip ($([math]::Round((Get-Item $zip).Length / 1MB, 1)) MB)" -ForegroundColor Green
Write-Host "sha256 $hash"
Write-Host "source $srcZip ($([math]::Round((Get-Item $srcZip).Length / 1MB, 1)) MB)"
if (-not $tag -and -not $dirty) { Write-Host "note: HEAD is not tagged v$version; the name carries the commit ($short)." -ForegroundColor Yellow }
