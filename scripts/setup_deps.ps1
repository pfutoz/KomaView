# KomaView External Dependencies Setup Script
# Downloads ONNX Runtime (DirectML), DirectML.dll, 7-Zip (7z.dll), and initial ONNX super-resolution models
# into workspace-local third_party/ and models/ directories without modifying system state.

param(
    [switch]$SkipModels = $false,
    [string]$OrtVersion = "1.24.4",
    [string]$DmlVersion = "1.15.4"
)

$ErrorActionPreference = "Stop"
$RootDir = Split-Path -Parent $PSScriptRoot
$ThirdParty = Join-Path $RootDir "third_party"
$ModelsDir = Join-Path $RootDir "models"
$TempDir = Join-Path $ThirdParty "_tmp"

New-Item -ItemType Directory -Force -Path $ThirdParty, $ModelsDir, $TempDir | Out-Null

function Download-File {
    param([string]$Url, [string]$OutFile)
    Write-Host "Downloading $Url -> $OutFile"
    $ProgressPreference = 'SilentlyContinue'
    Invoke-WebRequest -Uri $Url -OutFile $OutFile -UseBasicParsing
}

# 1. ONNX Runtime DirectML (NuGet)
$OrtDir = Join-Path $ThirdParty "onnxruntime-directml"
if (-not (Test-Path (Join-Path $OrtDir "lib\onnxruntime.lib"))) {
    Write-Host "=== Setting up ONNX Runtime DirectML $OrtVersion ==="
    $ortZip = Join-Path $TempDir "ort-dml.zip"
    $ortExtract = Join-Path $TempDir "ort-dml"
    Download-File "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime.directml/$OrtVersion/microsoft.ml.onnxruntime.directml.$OrtVersion.nupkg" $ortZip
    if (Test-Path $ortExtract) { Remove-Item -Recurse -Force $ortExtract }
    Expand-Archive -Path $ortZip -DestinationPath $ortExtract -Force

    New-Item -ItemType Directory -Force -Path (Join-Path $OrtDir "include"), (Join-Path $OrtDir "lib"), (Join-Path $OrtDir "bin") | Out-Null
    Copy-Item -Path (Join-Path $ortExtract "build\native\include\*") -Destination (Join-Path $OrtDir "include") -Recurse -Force
    Copy-Item -Path (Join-Path $ortExtract "runtimes\win-x64\native\*.lib") -Destination (Join-Path $OrtDir "lib") -Force
    Copy-Item -Path (Join-Path $ortExtract "runtimes\win-x64\native\*.dll") -Destination (Join-Path $OrtDir "bin") -Force
    Write-Host "ONNX Runtime DirectML ready."
} else {
    Write-Host "ONNX Runtime DirectML already present."
}

# 2. DirectML Redistributable (NuGet)
$DmlDll = Join-Path $OrtDir "bin\DirectML.dll"
if (-not (Test-Path $DmlDll)) {
    Write-Host "=== Setting up DirectML $DmlVersion ==="
    $dmlZip = Join-Path $TempDir "directml.zip"
    $dmlExtract = Join-Path $TempDir "directml"
    Download-File "https://api.nuget.org/v3-flatcontainer/microsoft.ai.directml/$DmlVersion/microsoft.ai.directml.$DmlVersion.nupkg" $dmlZip
    if (Test-Path $dmlExtract) { Remove-Item -Recurse -Force $dmlExtract }
    Expand-Archive -Path $dmlZip -DestinationPath $dmlExtract -Force

    $foundDml = Get-ChildItem -Path $dmlExtract -Recurse -Filter "DirectML.dll" | Where-Object { $_.FullName -match "x64-win" } | Select-Object -First 1
    if ($foundDml) {
        Copy-Item -Path $foundDml.FullName -Destination $DmlDll -Force
        Write-Host "DirectML.dll ready."
    } else {
        Write-Warning "Could not locate x64 DirectML.dll in NuGet package."
    }
} else {
    Write-Host "DirectML.dll already present."
}

# 3. 7-Zip (7z.dll x64) via MSI administrative extract (no installation required)
$SevenZipDir = Join-Path $ThirdParty "7zip"
$SevenZipDll = Join-Path $SevenZipDir "7z.dll"
if (-not (Test-Path $SevenZipDll)) {
    Write-Host "=== Setting up 7-Zip (7z.dll x64) ==="
    New-Item -ItemType Directory -Force -Path $SevenZipDir | Out-Null
    $msiPath = Join-Path $TempDir "7z2501-x64.msi"
    $msiOut = Join-Path $TempDir "7z-extract"
    if (Test-Path $msiOut) { Remove-Item -Recurse -Force $msiOut }
    New-Item -ItemType Directory -Force -Path $msiOut | Out-Null

    try {
        Download-File "https://www.7-zip.org/a/7z2501-x64.msi" $msiPath
    } catch {
        Download-File "https://www.7-zip.org/a/7z2409-x64.msi" $msiPath
    }
    Start-Process -FilePath "msiexec.exe" -ArgumentList "/a `"$msiPath`" /qn TARGETDIR=`"$msiOut`"" -Wait -NoNewWindow
    $found7zDll = Get-ChildItem -Path $msiOut -Recurse -Filter "7z.dll" | Select-Object -First 1
    $found7zExe = Get-ChildItem -Path $msiOut -Recurse -Filter "7z.exe" | Select-Object -First 1
    if ($found7zDll) {
        Copy-Item -Path $found7zDll.FullName -Destination $SevenZipDll -Force
        if ($found7zExe) { Copy-Item -Path $found7zExe.FullName -Destination (Join-Path $SevenZipDir "7z.exe") -Force }
        Write-Host "7z.dll ready."
    } else {
        throw "Failed to extract 7z.dll from 7-Zip MSI."
    }
} else {
    Write-Host "7z.dll already present."
}

# 3.5 PDFium (pdfium.dll x64) for native fast PDF rendering inside KomaWorker
$PdfiumDir = Join-Path $ThirdParty "pdfium"
$PdfiumDll = Join-Path $PdfiumDir "bin\pdfium.dll"
if (-not (Test-Path $PdfiumDll)) {
    Write-Host "=== Setting up PDFium (pdfium.dll x64) ==="
    New-Item -ItemType Directory -Force -Path (Join-Path $PdfiumDir "bin") | Out-Null
    $pdfTgz = Join-Path $TempDir "pdfium-win-x64.tgz"
    $pdfExtract = Join-Path $TempDir "pdfium-extract"
    if (Test-Path $pdfExtract) { Remove-Item -Recurse -Force $pdfExtract }
    New-Item -ItemType Directory -Force -Path $pdfExtract | Out-Null

    $pdfUrl = "https://github.com/bblanchon/pdfium-binaries/releases/latest/download/pdfium-win-x64.tgz"
    Download-File $pdfUrl $pdfTgz
    tar -xzf $pdfTgz -C $pdfExtract
    $foundPdfDll = Get-ChildItem -Path $pdfExtract -Recurse -Filter "pdfium.dll" | Select-Object -First 1
    if ($foundPdfDll) {
        Copy-Item -Path $foundPdfDll.FullName -Destination $PdfiumDll -Force
        Write-Host "pdfium.dll ready."
    } else {
        throw "Failed to extract pdfium.dll from $pdfTgz"
    }
} else {
    Write-Host "pdfium.dll already present."
}

# 4. Initial Manga/Anime ONNX Super-Resolution Models
if (-not $SkipModels) {
    Write-Host "=== Setting up Manga/Anime ONNX Super-Resolution Models ==="
    $models = @(
        @{
            Name = "RealESRGAN_x4plus_anime_6B.onnx"
            Urls = @(
                "https://huggingface.co/deepghs/imgutils-models/resolve/main/real_esrgan/RealESRGAN_x4plus_anime_6B.onnx"
            )
        },
        @{
            Name = "RealESR-AnimeVideo-v3_x4.onnx"
            Urls = @(
                "https://huggingface.co/tidus2102/Real-ESRGAN/resolve/main/RealESR-AnimeVideo-v3_x4.onnx"
            )
        }
    )

    foreach ($m in $models) {
        $dest = Join-Path $ModelsDir $m.Name
        if (Test-Path $dest) {
            Write-Host "Model already present: $($m.Name)"
            continue
        }
        $downloaded = $false
        foreach ($u in $m.Urls) {
            try {
                Download-File $u $dest
                if ((Get-Item $dest).Length -gt 100000) {
                    Write-Host "Downloaded model: $($m.Name) ($([math]::Round((Get-Item $dest).Length / 1MB, 1)) MB)"
                    $downloaded = $true
                    break
                } else {
                    Remove-Item -Force $dest -ErrorAction SilentlyContinue
                }
            } catch {
                Write-Warning "Failed to download from $u : $_"
            }
        }
        if (-not $downloaded) {
            Write-Warning "Could not auto-download $($m.Name). You can manually drop any .onnx upscaler model into $ModelsDir."
        }
    }
}

# Cleanup temp
if (Test-Path $TempDir) { Remove-Item -Recurse -Force $TempDir -ErrorAction SilentlyContinue }
Write-Host "=== Dependency setup complete ==="
