griefAI PRO v2
Advanced human-outline mouse tracker (Windows).

MAIN APP = grief_ai_app/ (your old project, revamped and renamed griefAI).
Grab griefAI.zip from the "latest" GitHub Release, unzip it, and run
griefAI.exe. Keep config.ini next to the EXE (it holds hotkeys, capture
FPS, model, and mouse-method settings). Details: grief_ai_app/README.txt.

The single-file app below (grief_ai.py) is kept as an alternate build;
its release is "latest-singlefile".

JUST DOWNLOAD AND RUN (single-file alternate)
- Grab griefAI.exe from the "latest-singlefile" GitHub Release.
- Double-click it. No install. The bundled custom YOLO model
  (sunxds_0.8.0.pt) ships inside the EXE; if it is ever missing the stock
  yolov8n.pt downloads on first run.

BUILD IT YOURSELF
1. Put grief_ai.py, requirements.txt, build_exe.bat, the tests folder and
   the models folder (with sunxds_0.8.0.pt) in one folder (or clone the repo).
2. Double-click build_exe.bat (needs Python 3.9+). It installs dependencies,
   runs the unit tests, and builds the EXE.
3. griefAI.exe appears in the dist folder.

OR BUILD ON GITHUB (no PC needed)
Push to GitHub, run the "Build griefAI.exe" workflow under Actions.
It runs the tests, builds the EXE, uploads it as a workflow artifact, and
publishes/updates a Release named "latest" with griefAI.exe attached.

TESTS (no Windows/OpenCV needed for the pure logic)
  python -m unittest discover -s tests -v
Covers settings clamping/migration, persistent track IDs + velocity,
movement (reach, deadzone, dt-independence, overshoot), profile round-trip.

WHY v2 IS BETTER THAN v1
- Fixed SendInput: the v1 ctypes struct was padding-misaligned and could
  silently no-op. Mouse position now comes from one reliable helper.
- Thread-safe: Tk is only touched on the UI thread (v1 toggled widgets from
  the worker). Settings are read by the worker as a snapshot.
- Persistent tracking: targets keep stable IDs across frames (IoU/distance
  matching), with a lost-target grace period and switch-delay hysteresis
  instead of flickering between people. v1's "lock ID" was just the
  detection index, which changed every frame.
- Frame-rate independent movement: exponential smoothing seeded by real dt,
  so feel is the same at 60/120/240 FPS. Overshoot triggers once per
  acquisition and settles, instead of every frame.
- Velocity prediction: aims slightly ahead of a moving target (predict_ms).
- YOLO loads lazily with backoff instead of retrying every frame when the
  package/model is missing; person/vehicle classes are pre-filtered and
  NMS IoU is configurable. YOLO image size is snapped to a multiple of 32.
- Multi-monitor: capture follows the monitor the cursor is on, in real
  (virtual-desktop) coordinates with DPI awareness. "Only in fullscreen
  apps" hotkey mode is actually implemented now.
- Profiles: validated/clamped on load (old files upgrade automatically),
  saved atomically with debounced auto-save, plus Duplicate, Export and
  Import. Window size/position is remembered. Errors are logged to
  %APPDATA%\griefAI\griefAI.log instead of silently swallowed.
- UI: header toggle buttons (Tracking / Hold-fire / PANIC), colour-coded
  status, capture+detect timings, scrollable tabs, fixed Reset-to-defaults
  (v1 recreated Tk variables and orphaned every widget binding).

CONTROLS
UI tabs: Tracking | Advanced | Profiles | About
- Enable tracking (F9) ............ master on/off
- Hold mouse while on target (F10)  hold LEFT CLICK on a person; off = hover only
- Detection engine ................ AUTO (YOLOv8 if installed, else OpenCV HOG),
                                    YOLOv8, or OpenCV HOG
- Mouse backend ................... SendInput relative (best for games),
                                    SendInput absolute, or PyAutoGUI
- Trigger mode .................... Always / Hold RMB / Hold X1 / Capture-location (F7 to arm)
- Hotkey mode ..................... Always active, or only in fullscreen apps
- Aim height / horizontal ......... where on the body to aim
- Confidence / YOLO size / IoU .... detection sensitivity / speed-vs-accuracy / NMS
- FOV search size ................. capture box around screen centre
- Target FPS (Tracking tab, Aim) .. adjustable capture-rate cap: slider
                                    15-300 FPS (live, no restart), presets
                                    30/60/120/144/240, or No cap for
                                    maximum rate. Header shows live FPS
                                    next to the target. Lower saves CPU;
                                    higher lowers latency.
- Speed, Smoothing, Max step ...... movement feel (max step is per-frame @60 FPS)
- Shake ........................... random jitter (px) added to movement
- Curve (Bezier), Overshoot+Settle  natural curved paths with overshoot
- Prediction (ms) ................. aim ahead of moving targets
- Deadzone, Fire radius/delay, Dwell  firing behavior
- Lock strategy ................... nearest / highest confidence / largest / stick to first
- Target-switch delay, Lost grace . anti-flicker between targets
- Class filter .................... person only, or person + vehicles
- Car mode ........................ extra smoothing for vehicle following
- Profiles ........................ named settings, auto-saved to
                                    %APPDATA%\griefAI\profiles.json

HOTKEYS: F9 toggle tracking · F10 hold-fire · F8 panic release · F7 capture-location arm/disarm
Emergency stop: slam mouse into any screen corner, or press F8.

NOTES
- YOLOv8 by Ultralytics (AGPL-3.0); OpenCV HOG fallback (Apache-2.0).
- Windows only. Run games borderless windowed for best capture.
- Check each program's rules — automation may violate its terms of use.

PROJECT FILES
- grief_ai_app/ ................. MAIN app: old project revamped/renamed
                                    to griefAI (capture/mouse/overlay logic
                                    + Helper UI; see its README.txt)
- grief_ai.py ................... alternate single-file app (UI + detection
                                    + mouse + pure core)
- models/sunxds_0.8.0.pt ........ bundled custom YOLO weights (default engine)
- tests/test_core.py .............. unit tests for settings/tracks/movement
- requirements.txt ................ Python dependencies (pinned ranges)
- build_exe.bat ................... one-click local build (tests + EXE)
- .github/workflows/build-exe.yml . CI: single-file app build + Release
- .github/workflows/build-app-exe.yml . CI: MAIN app build + Release
- README.txt ...................... this file
