$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
Set-Location $repoRoot

$ortVersion = "1.20.1"
$sourceModel = Join-Path $repoRoot "models/sunxds_0.8.0.pt"
$exportedModel = Join-Path $repoRoot "build/aimtrainer/models/sunxds_0.8.0.onnx"
$dependencyRoot = Join-Path $repoRoot "build/dependencies"
$runtimeRoot = Join-Path $dependencyRoot "onnxruntime-win-x64-$ortVersion"
$runtimeArchive = Join-Path $dependencyRoot "onnxruntime-win-x64-$ortVersion.zip"
$buildDirectory = Join-Path $repoRoot "build-native"
$stage = Join-Path $repoRoot "dist/AimTrainer"

if (-not (Test-Path $sourceModel -PathType Leaf)) {
    throw "The supplied model weights are missing: $sourceModel"
}
if (-not (Get-Command python -ErrorAction SilentlyContinue)) {
    throw "Python is needed only to export the supplied .pt weights to ONNX. Install Python 3.11+ and the native/export-requirements.txt packages."
}

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $exportedModel) | Out-Null
$exportModel = -not (Test-Path $exportedModel -PathType Leaf)
if (-not $exportModel) {
    $exportModel = (Get-Item $sourceModel).LastWriteTimeUtc -gt (Get-Item $exportedModel).LastWriteTimeUtc
}
if ($exportModel) {
    python "grief_ai_app/export_onnx.py" --source $sourceModel --output $exportedModel --imgsz 640
    if ($LASTEXITCODE -ne 0) { throw "The .pt to ONNX model export failed." }
}
if (-not (Test-Path $exportedModel -PathType Leaf)) {
    throw "The ONNX model export was not created: $exportedModel"
}

if (-not (Test-Path (Join-Path $runtimeRoot "include/onnxruntime_cxx_api.h") -PathType Leaf)) {
    New-Item -ItemType Directory -Force -Path $dependencyRoot | Out-Null
    if (-not (Test-Path $runtimeArchive -PathType Leaf)) {
        $runtimeUrl = "https://github.com/microsoft/onnxruntime/releases/download/v$ortVersion/onnxruntime-win-x64-$ortVersion.zip"
        Invoke-WebRequest -Uri $runtimeUrl -OutFile $runtimeArchive
    }
    if (Test-Path $runtimeRoot) { Remove-Item $runtimeRoot -Recurse -Force }
    Expand-Archive -Path $runtimeArchive -DestinationPath $dependencyRoot -Force
}

$ortHeader = Join-Path $runtimeRoot "include/onnxruntime_cxx_api.h"
$ortLibrary = Join-Path $runtimeRoot "lib/onnxruntime.lib"
$ortDll = Join-Path $runtimeRoot "lib/onnxruntime.dll"
if (-not (Test-Path $ortHeader -PathType Leaf) -or
    -not (Test-Path $ortLibrary -PathType Leaf) -or
    -not (Test-Path $ortDll -PathType Leaf)) {
    throw "The ONNX Runtime $ortVersion CPU package is incomplete."
}

$imkitVersion = "4.3.0"
$imkitRoot = Join-Path $dependencyRoot "imgui-modern-kit-$imkitVersion"
$imkitArchive = Join-Path $dependencyRoot "imgui-modern-kit-$imkitVersion.zip"
if (-not (Test-Path (Join-Path $imkitRoot "CMakeLists.txt") -PathType Leaf)) {
    New-Item -ItemType Directory -Force -Path $dependencyRoot | Out-Null
    if (-not (Test-Path $imkitArchive -PathType Leaf)) {
        $imkitUrl = "https://github.com/AokiMotohide/imgui-modern-kit/archive/refs/tags/v$imkitVersion.zip"
        Invoke-WebRequest -Uri $imkitUrl -OutFile $imkitArchive
    }
    $imkitExtract = Join-Path $dependencyRoot "imkit-extract"
    if (Test-Path $imkitExtract) { Remove-Item $imkitExtract -Recurse -Force }
    Expand-Archive -Path $imkitArchive -DestinationPath $imkitExtract -Force
    $imkitInner = Join-Path $imkitExtract "imgui-modern-kit-$imkitVersion"
    if (-not (Test-Path (Join-Path $imkitInner "CMakeLists.txt") -PathType Leaf)) {
        throw "The ImKit $imkitVersion source package is incomplete."
    }
    if (Test-Path $imkitRoot) { Remove-Item $imkitRoot -Recurse -Force }
    Move-Item $imkitInner $imkitRoot
    Remove-Item $imkitExtract -Recurse -Force
}

cmake -S native -B $buildDirectory -A x64 "-DONNXRUNTIME_ROOT=$runtimeRoot" "-DIMKIT_SOURCE_DIR=$imkitRoot"
if ($LASTEXITCODE -ne 0) { throw "CMake configuration failed." }
cmake --build $buildDirectory --config Release --parallel
if ($LASTEXITCODE -ne 0) { throw "The native C++20 build failed." }
ctest --test-dir $buildDirectory -C Release --output-on-failure
if ($LASTEXITCODE -ne 0) { throw "The C++ regression tests failed." }

$builtExe = Join-Path $buildDirectory "Release/AimTrainer.exe"
if (-not (Test-Path $builtExe -PathType Leaf)) { throw "The AimTrainer.exe target was not produced." }
$manifestText = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($builtExe))
if ($manifestText -notmatch 'requireAdministrator') {
    throw "The AimTrainer.exe manifest does not request administrator rights."
}
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force -Path $stage | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $stage "models") | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $stage "assets") | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $stage "fonts") | Out-Null
Copy-Item $builtExe (Join-Path $stage "AimTrainer.exe") -Force
Copy-Item $ortDll (Join-Path $stage "onnxruntime.dll") -Force
Copy-Item $exportedModel (Join-Path $stage "models/sunxds_0.8.0.onnx") -Force
Copy-Item "native/config.ini" (Join-Path $stage "config.ini") -Force
Copy-Item "native/assist.ini" (Join-Path $stage "assist.ini") -Force
Copy-Item "native/assets/ONNXRUNTIME-LICENSE.txt" (Join-Path $stage "assets/ONNXRUNTIME-LICENSE.txt") -Force
Copy-Item "web/fonts/*.ttf" (Join-Path $stage "fonts") -Force
Copy-Item "web/fonts/OFL.txt" (Join-Path $stage "fonts/OFL.txt") -Force
Copy-Item "web/fonts/FONTS.txt" (Join-Path $stage "fonts/FONTS.txt") -Force
foreach ($bg in @("web/background.gif","web/background.png","web/background.jpg","web/background.jpeg","web/background.webp","background.gif","background.png","background.jpg","background.jpeg","background.webp")) {
    if (Test-Path $bg -PathType Leaf) {
        Copy-Item $bg (Join-Path $stage (Split-Path -Leaf $bg)) -Force
    }
}
New-Item -ItemType Directory -Force -Path (Join-Path $stage "hardware/teensy") | Out-Null
Copy-Item "native/hardware/teensy/TeensyMouseRawHidBridge" (Join-Path $stage "hardware/teensy/TeensyMouseRawHidBridge") -Recurse -Force
Copy-Item "README.txt" (Join-Path $stage "README.txt") -Force

$smokeExe = Join-Path $stage "AimTrainer.exe"
$process = Start-Process -FilePath $smokeExe -ArgumentList "--smoke-test","--render-pages" `
    -WorkingDirectory $stage -PassThru
if (-not $process.WaitForExit(180000)) {
    Stop-Process -Id $process.Id -Force
    throw "The packaged UI and ONNX inference smoke test timed out after 180 seconds."
}
if ($process.ExitCode -ne 0) {
    $smokeError = Join-Path $stage "smoke-error.txt"
    if (Test-Path $smokeError) {
        throw "The packaged UI or ONNX inference smoke test failed with exit code $($process.ExitCode): $(Get-Content -Raw $smokeError)"
    }
    throw "The packaged UI or ONNX inference smoke test failed with exit code $($process.ExitCode)."
}
$screens = Join-Path $stage "ui-screens"
$screensOut = Join-Path $repoRoot "dist/ui-screens"
if (Test-Path $screens) {
    if (Test-Path $screensOut) { Remove-Item $screensOut -Recurse -Force }
    Move-Item $screens $screensOut
}

$framesDir = Join-Path $stage "selftest-frames"
$selfTestReport = Join-Path $stage "self-test-report.txt"
if (Test-Path $framesDir) { Remove-Item $framesDir -Recurse -Force }
if (Test-Path $selfTestReport) { Remove-Item $selfTestReport -Force }
$extractScript = Join-Path $repoRoot "native/tests/extract_frames.py"
$sampleVideo = Join-Path $repoRoot "grief_ai_app/media/tests/test_det.mp4"
$framesReady = $false
if ((Test-Path $extractScript -PathType Leaf) -and (Test-Path $sampleVideo -PathType Leaf)) {
    & python $extractScript $sampleVideo $framesDir
    if ($LASTEXITCODE -eq 0 -and (Test-Path $framesDir)) {
        $framesReady = $true
    } else {
        Write-Host "Test frame extraction for the Windows self-test failed."
    }
}
if (-not $framesReady -and $env:CI -eq "true") {
    throw "Could not extract real test frames for the Windows self-test."
}
$selfArgs = @("--self-test")
if ($framesReady) { $selfArgs += "`"$framesDir`"" }
$selfProcess = Start-Process -FilePath $smokeExe -ArgumentList $selfArgs -WorkingDirectory $stage -PassThru
if (-not $selfProcess.WaitForExit(180000)) {
    Stop-Process -Id $selfProcess.Id -Force
    throw "The Windows self-test timed out after 180 seconds."
}
if (Test-Path $selfTestReport) {
    Get-Content $selfTestReport | ForEach-Object { Write-Host $_ }
}
if ($selfProcess.ExitCode -ne 0) {
    $reportText = if (Test-Path $selfTestReport) { Get-Content -Raw $selfTestReport } else { "no report written" }
    throw "The Windows self-test failed with exit code $($selfProcess.ExitCode): $reportText"
}
if (Test-Path $framesDir) { Remove-Item $framesDir -Recurse -Force }
if (Test-Path $selfTestReport) { Remove-Item $selfTestReport -Force }

$hash = (Get-FileHash $smokeExe -Algorithm SHA256).Hash.ToLowerInvariant()
"$hash  AimTrainer.exe" | Out-File -Encoding ascii (Join-Path $stage "AimTrainer.exe.sha256")
New-Item -ItemType Directory -Force -Path (Join-Path $repoRoot "dist") | Out-Null
$zipPath = Join-Path $repoRoot "dist/AimTrainer.zip"
if (Test-Path $zipPath) { Remove-Item $zipPath -Force }
Compress-Archive -Path (Join-Path $stage "*") -DestinationPath $zipPath -Force

Write-Host ("AimTrainer.exe: {0:N1} MB" -f ((Get-Item $smokeExe).Length / 1MB))
Write-Host "Windows package: $zipPath"
Write-Host "SHA256 $hash"
