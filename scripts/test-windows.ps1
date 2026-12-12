# SPDX-License-Identifier: GPL-2.0-or-later
# Run both native suites without installing the plugin or launching OBS.
[CmdletBinding()]
param(
    [string]$Deps,
    [string]$QtTestRoot,
    [string]$ObsRoot,
    [string]$BuildRoot,
    [string]$ToolchainFile,
    [int]$Jobs = 4
)
$ErrorActionPreference = 'Stop'
$Repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
# Git for Windows supplies Bash. Fetch the exact same bytes as the macOS and hub jobs.
$GitRoot = Split-Path (Split-Path (Get-Command git.exe).Source)
$GitBash = Join-Path $GitRoot 'bin\bash.exe'
if (!(Test-Path $GitBash)) { throw 'Install Git for Windows to fetch the protocol fixtures.' }
Push-Location $Repo
try {
    & $GitBash scripts/ci/sync-protocol.sh --ensure
    if ($LASTEXITCODE) { throw 'Fetching the shared Faders protocol failed' }
} finally {
    Pop-Location
}
# Windows PowerShell 5.1 can leave PSScriptRoot empty in parameter defaults.
if (!$Deps) { $Deps = Join-Path $Repo '.deps' }
if (!$BuildRoot) { $BuildRoot = Join-Path $Repo 'build-win-tests' }
$Deps = (Resolve-Path $Deps).Path
if (!$ObsRoot) { $ObsRoot = Join-Path $Deps 'win\obs' }
$ObsRoot = (Resolve-Path $ObsRoot).Path
if (!$QtTestRoot) { $QtTestRoot = Join-Path $Deps 'qt6-test' }
$QtTestRoot = (Resolve-Path $QtTestRoot).Path
$Config = @('-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release')
if ($ToolchainFile) {
    $Config += "-DCMAKE_TOOLCHAIN_FILE=$((Resolve-Path $ToolchainFile).Path)"
} else {
    # From a VS x64 developer shell with the LLVM tools installed.
    $Config += @('-DCMAKE_C_COMPILER=clang-cl', '-DCMAKE_CXX_COMPILER=clang-cl')
}

function Invoke-FadersSuite([string]$Name, [string]$Source, [string[]]$Options) {
    $Build = Join-Path $BuildRoot $Name
    & cmake -S $Source -B $Build @Config @Options
    if ($LASTEXITCODE) { throw "$Name configuration failed" }
    & cmake --build $Build --parallel $Jobs
    if ($LASTEXITCODE) { throw "$Name build failed" }
    & ctest --test-dir $Build -C Release --no-tests=error --output-on-failure
    if ($LASTEXITCODE) { throw "$Name tests failed" }
}

Invoke-FadersSuite 'plugin' $Repo @(
    '-DBUILD_TESTING=ON',
    "-DOBS_SRC=$Deps/obs-studio-src", "-DSIMDE_INCLUDE=$Deps/simde",
    "-DOBS_WIN_ROOT=$ObsRoot", "-DOBS_WIN_LIBDIR=$Deps/win/lib",
    "-DOPUS_ROOT=$Deps/win/opus", "-DQT_ROOT=$Deps/win/qt6",
    "-DQt6_DIR=$Deps/win/qt6/lib/cmake/Qt6"
)
Invoke-FadersSuite 'qt' "$Repo/test/qt" @(
    "-DCMAKE_PREFIX_PATH=$QtTestRoot", "-DQt6_DIR=$QtTestRoot/lib/cmake/Qt6"
)
