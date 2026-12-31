@echo off
setlocal
cd /d "%~dp0"

where cmake >nul 2>&1
if errorlevel 1 (
  echo [ERROR] CMake 3.21 or newer was not found on PATH.
  echo         Install CMake and Visual Studio 2022 C++ build tools.
  pause
  exit /b 1
)

if not exist native\CMakeLists.txt (
  echo [ERROR] native\CMakeLists.txt is missing.
  pause
  exit /b 1
)

echo Configuring the C++20 app...
cmake -S native -B build-native -A x64 || goto :fail

echo.
echo Building AimTrainer.exe...
cmake --build build-native --config Release --parallel || goto :fail

echo.
echo Running C++ core tests...
ctest --test-dir build-native -C Release --output-on-failure || goto :fail

set "APP_EXE="
for /r build-native %%F in (AimTrainer.exe) do if not defined APP_EXE set "APP_EXE=%%F"
if not defined APP_EXE (
  echo [ERROR] The build completed but AimTrainer.exe was not found.
  goto :fail
)

if exist dist\AimTrainer rmdir /s /q dist\AimTrainer
mkdir dist\AimTrainer || goto :fail
copy /y "%APP_EXE%" dist\AimTrainer\AimTrainer.exe >nul || goto :fail
copy /y native\config.ini dist\AimTrainer\config.ini >nul || goto :fail
copy /y README.txt dist\AimTrainer\README.txt >nul || goto :fail

powershell -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; $exe='dist\AimTrainer\AimTrainer.exe'; $hash=(Get-FileHash $exe -Algorithm SHA256).Hash.ToLower(); ($hash + '  AimTrainer.exe') | Out-File -Encoding ascii 'dist\AimTrainer\AimTrainer.exe.sha256'; if (Test-Path 'dist\AimTrainer.zip') { Remove-Item 'dist\AimTrainer.zip' -Force }; Compress-Archive -Path 'dist\AimTrainer\*' -DestinationPath 'dist\AimTrainer.zip' -Force" || goto :fail

echo.
echo Build, tests and packaging succeeded.
echo EXE: dist\AimTrainer\AimTrainer.exe
echo ZIP: dist\AimTrainer.zip
pause
exit /b 0

:fail
echo.
echo [ERROR] Build or test failed. See the output above.
pause
exit /b 1
