@echo off
rem Local build: installs requirements.txt, fetches yolov8n.pt, then
rem packages aim_assist.py into dist\HumanAimAssist.exe.
rem Same build runs on GitHub Actions via .github\workflows\build-exe.yml
echo Installing dependencies...
python -m pip install -r requirements.txt
python -m pip install pyinstaller
echo.
echo Fetching YOLO model (yolov8n.pt) to bundle...
python -c "from ultralytics import YOLO; YOLO('yolov8n.pt')"
echo.
echo Building HumanAimAssist.exe ...
python -m pyinstaller --onefile --noconsole --name HumanAimAssist --collect-all ultralytics --add-data "yolov8n.pt;." aim_assist.py
echo.
echo Done. Your EXE is in the "dist" folder.
pause
