# Builds KomaView self-contained portable package (dist/KomaView-Portable-x64.zip)
# and Windows Installer (dist/KomaView-Setup-x64.exe via Inno Setup).

$ErrorActionPreference = "Stop"
$RootDir = Split-Path -Parent $PSScriptRoot
$BuildDir = Join-Path $RootDir "build\x64-release"
$DistDir = Join-Path $RootDir "dist"
$StageDir = Join-Path $DistDir "KomaView-portable"

if (-not (Test-Path (Join-Path $BuildDir "KomaView.exe"))) {
    throw "Release build not found at $BuildDir. Build x64-release first."
}

Write-Host "=== Staging self-contained KomaView portable package ==="
if (Test-Path $StageDir) { Remove-Item -Recurse -Force $StageDir }
New-Item -ItemType Directory -Force -Path $StageDir, (Join-Path $StageDir "shaders"), (Join-Path $StageDir "models") | Out-Null

# Executables & core runtime DLLs
$files = @(
    "KomaView.exe",
    "KomaWorker.exe",
    "onnxruntime.dll",
    "DirectML.dll",
    "7z.dll",
    "pdfium.dll"
)
foreach ($f in $files) {
    $src = Join-Path $BuildDir $f
    if (-not (Test-Path $src)) { throw "Missing required runtime file: $src" }
    Copy-Item -Path $src -Destination $StageDir -Force
}

# Shaders & ONNX models
Copy-Item -Path (Join-Path $BuildDir "shaders\*") -Destination (Join-Path $StageDir "shaders") -Force
if (Test-Path (Join-Path $RootDir "models")) {
    Copy-Item -Path (Join-Path $RootDir "models\*.onnx") -Destination (Join-Path $StageDir "models") -Force -ErrorAction SilentlyContinue
}

# App-local Visual C++ CRT redistributable DLLs (so sub-PCs/laptops without VS run out of the box)
$vsPath = & "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
if ($vsPath) {
    $redistRoot = Join-Path $vsPath "VC\Redist\MSVC"
    $crtDir = Get-ChildItem -Path $redistRoot -Recurse -Directory -Filter "Microsoft.VC*.CRT" -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -match "\\x64\\" } |
        Select-Object -First 1
    if ($crtDir) {
        Write-Host "Bundling VC++ CRT DLLs from: $($crtDir.FullName)"
        Copy-Item -Path (Join-Path $crtDir.FullName "*.dll") -Destination $StageDir -Force
    }
}

# Create portable ZIP
$zipPath = Join-Path $DistDir "KomaView-Portable-x64.zip"
if (Test-Path $zipPath) { Remove-Item -Force $zipPath }
Write-Host "Creating $zipPath ..."
Compress-Archive -Path "$StageDir\*" -DestinationPath $zipPath -CompressionLevel Optimal
Write-Host "Portable ZIP ready: $zipPath ($([math]::Round((Get-Item $zipPath).Length / 1MB, 1)) MB)"

# Locate Inno Setup compiler (ISCC.exe)
$isccCandidates = @(
    "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
    "${env:ProgramFiles}\Inno Setup 6\ISCC.exe",
    "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
)
$iscc = $isccCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) {
    $cmd = Get-Command ISCC.exe -ErrorAction SilentlyContinue
    if ($cmd) { $iscc = $cmd.Source }
}

if ($iscc) {
    Write-Host "=== Building Windows Installer with Inno Setup ($iscc) ==="
    & $iscc (Join-Path $RootDir "installer\komaview.iss")
    $setupExe = Join-Path $DistDir "KomaView-Setup-x64.exe"
    if (Test-Path $setupExe) {
        Write-Host "Installer ready: $setupExe ($([math]::Round((Get-Item $setupExe).Length / 1MB, 1)) MB)"
    }
} else {
    Write-Warning "Inno Setup 6 (ISCC.exe) not found. Install it via: winget install JRSoftware.InnoSetup"
    Write-Warning "Then re-run scripts/build_installer.ps1 to generate dist/KomaView-Setup-x64.exe."
}
