HumanAimAssist PRO
Advanced human-outline mouse tracker (Windows).

JUST DOWNLOAD AND RUN
- Grab HumanAimAssist.exe from the "latest" GitHub Release (link in the repo).
- Double-click it. No install. First run may download the YOLO model.

BUILD IT YOURSELF
1. Put aim_assist.py, requirements.txt and build_exe.bat in one folder.
2. Double-click build_exe.bat (needs Python 3.9+).
3. HumanAimAssist.exe appears in the dist folder.

OR BUILD ON GITHUB (no PC needed)
Push to GitHub, run the "Build HumanAimAssist.exe" workflow under Actions.
It publishes a Release named "latest" with HumanAimAssist.exe attached —
grab it from repo Releases.

CONTROLS
UI tabs: Tracking | Advanced | Profiles | About
- Enable tracking (F9) ............ master on/off
- Hold mouse while on target (F10)  hold LEFT CLICK on a person; off = hover only
- Detection engine ................ AUTO (YOLOv8 if installed, else OpenCV HOG),
                                    YOLOv8, or OpenCV HOG
- Mouse backend ................... SendInput relative (best for games),
                                    SendInput absolute, or PyAutoGUI
- Trigger mode .................... Always / Hold RMB / Hold X1 / Capture-location (F7)
- Aim height / horizontal ......... where on the body to aim
- Confidence / YOLO image size .... detection sensitivity / speed-vs-accuracy
- FOV search size ................. capture box around screen centre
- Speed, Smoothing, Max step ...... movement feel
- Shake ........................... random jitter (px) added to movement
- Curve (Bezier), Overshoot+Settle  natural curved paths with overshoot
- Deadzone, Fire radius/delay, Dwell  firing behavior
- Lock strategy ................... nearest / highest confidence / largest / stick to first
- Class filter .................... person only, or person + vehicles
- Car mode ........................ extra smoothing for vehicle following
- Profiles ........................ named settings, auto-saved to
                                    %APPDATA%\HumanAimAssist\profiles.json

HOTKEYS: F9 toggle tracking · F10 hold-fire · F8 panic release · F7 capture-location
Emergency stop: slam mouse into any screen corner.

NOTES
- YOLOv8 by Ultralytics (AGPL-3.0); OpenCV HOG fallback (Apache-2.0).
- Windows only. Run games borderless windowed for best capture.
- Check each program's rules — automation may violate its terms of use.

PROJECT FILES
- aim_assist.py ................... the full app (UI + detection + mouse)
- requirements.txt ................ Python dependencies
- build_exe.bat ................... one-click local build
- .github/workflows/build-exe.yml . CI build + Release publishing
- README.txt ...................... this file
