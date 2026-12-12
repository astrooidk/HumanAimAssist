@echo off
rem Local build: installs requirements.txt, bundles the custom model in
rem models\sunxds_0.8.0.pt (else fetches yolov8n.pt), runs the unit tests,
rem then packages grief_ai.py into dist\griefAI.exe. Same build runs on
rem GitHub Actions via .github\workflows\build-exe.yml
setlocal
cd /d "%~dp0"

python --version >nul 2>&1
if errorlevel 1 (
  echo [ERROR] Python not found on PATH. Install Python 3.9+ from python.org
  echo         and tick "Add python.exe to PATH", then run this again.
  pause
  exit /b 1
)

echo Installing dependencies...
python -m pip install --upgrade pip || goto :fail
python -m pip install -r requirements.txt || goto :fail
python -m pip install "pyinstaller>=6.0,<7" || goto :fail

echo.
echo Running unit tests (tests\test_core.py)...
python -m py_compile grief_ai.py || goto :fail
python -m unittest discover -s tests -v || goto :fail

echo.
echo Staging YOLO model to bundle...
if exist models\sunxds_0.8.0.pt (
  echo Bundling custom model models\sunxds_0.8.0.pt
  set "MODEL_ARG=--add-data models\sunxds_0.8.0.pt;models"
) else (
  python -c "from ultralytics import YOLO; YOLO('yolov8n.pt')"
  if not exist yolov8n.pt (
    echo [WARN] yolov8n.pt not downloaded - the EXE will fetch it on first run.
    set "MODEL_ARG="
  ) else (
    set "MODEL_ARG=--add-data yolov8n.pt;."
  )
)

echo.
echo Building griefAI.exe ...
python -m PyInstaller --onefile --noconsole --clean --noconfirm ^
  --name griefAI --collect-all ultralytics %MODEL_ARG% grief_ai.py || goto :fail

echo.
echo Done. Your EXE is in the "dist" folder: dist\griefAI.exe
pause
exit /b 0

:fail
echo.
echo [ERROR] Build failed - see the output above.
pause
exit /b 1
