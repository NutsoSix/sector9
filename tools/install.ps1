<#
.SYNOPSIS
    Builds SECTOR-9 (Release) and installs the VST3 and CLAP plugins where hosts look for them.

.DESCRIPTION
    Run from an administrator PowerShell (the plugin folders are under Program Files):

        powershell -ExecutionPolicy Bypass -File tools\install.ps1

    Builds the VST3 and CLAP targets, then replaces C:\Program Files\Common Files\VST3\SECTOR-9.vst3 and
    C:\Program Files\Common Files\CLAP\SECTOR-9.clap. Close the DAW first: Windows won't replace a plugin a
    running host has loaded. Afterwards, rescan plugins in the DAW.

.PARAMETER NoBuild
    Install what was built last, without building.

.PARAMETER NoClap
    Install the VST3 only.

.PARAMETER Vst3Dir
    Where to put SECTOR-9.vst3 (default: the system VST3 folder).

.PARAMETER ClapDir
    Where to put SECTOR-9.clap (default: the system CLAP folder).
#>
param(
    [switch] $NoBuild,
    [switch] $NoClap,
    [string] $Vst3Dir = (Join-Path $env:CommonProgramFiles 'VST3'),
    [string] $ClapDir = (Join-Path $env:CommonProgramFiles 'CLAP')
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$build = Join-Path $repo 'plugin\build'
$out = Join-Path $build 'Sector9_artefacts\Release'

function Fail([string] $message) { Write-Host "INSTALL FAILED: $message" -ForegroundColor Red; exit 1 }

# Program Files needs an administrator shell: say so before building for minutes.
$protected = @($Vst3Dir, $ClapDir) | Where-Object { $_.StartsWith($env:ProgramFiles, 'OrdinalIgnoreCase') -or $_.StartsWith($env:CommonProgramFiles, 'OrdinalIgnoreCase') }
$admin = ([Security.Principal.WindowsPrincipal] [Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if ($protected -and -not $admin) { Fail 'run this from an administrator PowerShell (right-click PowerShell > Run as administrator).' }

if (-not (Test-Path $build)) { Fail "no build folder at $build - configure first: cmake -S plugin -B plugin/build" }

if (-not $NoBuild) {
    $targets = @('Sector9_VST3')
    if (-not $NoClap) { $targets += 'Sector9_CLAP' }
    Write-Host "building $($targets -join ', ') (Release)..."
    & cmake --build $build --config Release --target $targets
    if ($LASTEXITCODE -ne 0) { Fail 'the build failed (see above); nothing was installed.' }
}

function Install-Item([string] $source, [string] $destDir, [string] $name) {
    if (-not (Test-Path $source)) { Fail "$name was not built: $source is missing." }
    New-Item -ItemType Directory -Force -Path $destDir | Out-Null
    $dest = Join-Path $destDir (Split-Path -Leaf $source)
    try {
        if (Test-Path $dest) { Remove-Item -Recurse -Force -Path $dest }
        Copy-Item -Recurse -Force -Path $source -Destination $dest
    }
    catch { Fail "could not replace $dest - is the DAW still running with SECTOR-9 loaded? ($($_.Exception.Message))" }
    $built = (Get-ChildItem -Recurse -File -Path $dest | Sort-Object LastWriteTime -Descending | Select-Object -First 1).LastWriteTime
    Write-Host "installed $name -> $dest (built $built)" -ForegroundColor Green
}

Install-Item (Join-Path $out 'VST3\SECTOR-9.vst3') $Vst3Dir 'VST3'
if (-not $NoClap) { Install-Item (Join-Path $out 'CLAP\SECTOR-9.clap') $ClapDir 'CLAP' }

$commit = & git -C $repo log -1 --format='%h %s' 2>$null
if ($commit) {
    $dirty = & git -C $repo status --porcelain -- plugin/Source 2>$null
    Write-Host "source: $commit$(if ($dirty) { ' (plus uncommitted changes in plugin/Source)' })"
}
Write-Host 'Now rescan plugins in the DAW (or restart it).'
