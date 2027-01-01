$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
& (Join-Path $repoRoot "native/build_windows.ps1") @args
exit $LASTEXITCODE
