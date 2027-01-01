@echo off
setlocal
cd /d "%~dp0"

where python >nul 2>&1
if errorlevel 1 (
  echo [ERROR] Python 3.11 or newer is required only to export the supplied .pt model to ONNX.
  echo         Install Python 3.11 or newer and enable Python on PATH.
  pause
  exit /b 1
)
where cmake >nul 2>&1
if errorlevel 1 (
  echo [ERROR] CMake was not found. Install Visual Studio 2022 with the C++ desktop workload and CMake.
  pause
  exit /b 1
)

if not exist .venv-build\Scripts\python.exe (
  python -m venv .venv-build || goto :fail
)
set "PY=.venv-build\Scripts\python.exe"
set "PATH=%CD%\.venv-build\Scripts;%PATH%"

"%PY%" -c "import sys; raise SystemExit(0 if sys.version_info >= (3, 11) else 1)"
if errorlevel 1 (
  echo [ERROR] Python 3.11 or newer is required.
  goto :fail
)
"%PY%" -m pip install --upgrade pip || goto :fail
"%PY%" -m pip install torch torchvision --index-url https://download.pytorch.org/whl/cpu || goto :fail
"%PY%" -m pip install -r native\export-requirements.txt || goto :fail

powershell -NoProfile -ExecutionPolicy Bypass -File native\build_windows.ps1 || goto :fail

echo.
echo Grief native C++20 build, regression tests, inference smoke test, and ZIP build succeeded.
echo EXE: dist\AimTrainer\AimTrainer.exe
echo ZIP: dist\AimTrainer.zip
echo Python is used only to export .pt model weights to ONNX.
pause
exit /b 0

:fail
echo.
echo [ERROR] Native build, tests, inference smoke test, or packaging failed. See the output above.
pause
exit /b 1
