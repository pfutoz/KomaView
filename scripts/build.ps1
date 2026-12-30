# KomaView One-Command Build & Test Helper
# Automatically locates Visual Studio (2022/2026) via vswhere, initializes vcvars64.bat,
# runs CMake configure/build/test, and optionally builds the portable ZIP & installer.

param(
    [ValidateSet("x64-release", "x64-debug")]
    [string]$Preset = "x64-release",
    [switch]$Clean = $false,
    [switch]$SkipTests = $false,
    [switch]$Installer = $false
)

$ErrorActionPreference = "Stop"
$RootDir = Split-Path -Parent $PSScriptRoot
$BuildDir = Join-Path $RootDir "build\$Preset"

# 1. Verify external dependencies
$OrtLib = Join-Path $RootDir "third_party\onnxruntime-directml\lib\onnxruntime.lib"
if (-not (Test-Path $OrtLib)) {
    Write-Host "External dependencies missing. Running scripts/setup_deps.ps1 ..."
    & (Join-Path $PSScriptRoot "setup_deps.ps1")
}

# 2. Locate Visual Studio vcvars64.bat via vswhere
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "vswhere.exe not found. Please install Visual Studio 2022/2026 with C++ Desktop Development workload."
}

$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    $vsPath = & $vswhere -latest -products * -property installationPath
}
if (-not $vsPath) {
    throw "Visual Studio installation not found."
}

$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) {
    throw "vcvars64.bat not found at: $vcvars"
}

# 3. Clean stale cache if requested or if directory was moved
if ($Clean -and (Test-Path $BuildDir)) {
    Write-Host "Cleaning $BuildDir ..."
    Remove-Item -Recurse -Force $BuildDir
} elseif (Test-Path (Join-Path $BuildDir "CMakeCache.txt")) {
    $cacheLine = Select-String -Path (Join-Path $BuildDir "CMakeCache.txt") -Pattern '^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$' | Select-Object -First 1
    if ($cacheLine) {
        $cachedSrc = ($cacheLine.Matches[0].Groups[1].Value -replace '/', '\').TrimEnd('\')
        $currentSrc = $RootDir.TrimEnd('\')
        if ($cachedSrc -ne $currentSrc) {
            Write-Warning "Detected moved project folder ($cachedSrc -> $currentSrc). Cleaning stale build cache..."
            Remove-Item -Recurse -Force $BuildDir
        }
    }
}

# 4. Run configure, build, and tests inside vcvars64 environment
$cmdParts = @(
    "`"$vcvars`"",
    "cmake --preset $Preset",
    "cmake --build --preset $Preset"
)
if (-not $SkipTests -and $Preset -eq "x64-release") {
    $cmdParts += "ctest --preset $Preset --output-on-failure"
} elseif (-not $SkipTests) {
    $cmdParts += "ctest --test-dir `"$BuildDir`" --output-on-failure"
}

$fullCmd = $cmdParts -join " && "
Push-Location $RootDir
try {
    Write-Host "=== Building KomaView ($Preset) ==="
    cmd /c $fullCmd
    if ($LASTEXITCODE -ne 0) {
        throw "Build/test failed with exit code $LASTEXITCODE"
    }

    if ($Installer) {
        if ($Preset -ne "x64-release") {
            throw "-Installer requires -Preset x64-release"
        }
        & (Join-Path $PSScriptRoot "build_installer.ps1")
    }
} finally {
    Pop-Location
}

Write-Host "=== Done ($Preset) ==="
