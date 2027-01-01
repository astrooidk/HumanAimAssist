Aim Trainer (native C++20)
==========================

Aim Trainer is a native Windows application for model-backed screen detection
and cursor assistance, with a separate local click-practice range. It uses the
supplied detector through CPU ONNX Runtime and ordinary Windows screen capture.

Detection starts only when you choose Start assistance. The transparent overlay
makes detections and the selected target visible. Cursor movement is enabled
only while you hold the configured activation key; releasing it stops movement
immediately. Use Stop or the configured pause key to interrupt assistance
manually. The application does not click or shoot automatically, use
hardware-specific input, or bypass anti-cheat systems. Use it only where
screen capture and cursor assistance are authorized.

Startup
-------
The launch screen features a credited Benjamin Netanyahu portrait and a
synthesized rendition of the traditional public-domain melody "Hava Nagila."
Choose Mute Hava Nagila or skip the intro at any time. The detector and cursor
assistance remain off until you explicitly start them.

Download and run
----------------
Download AimTrainer.zip from the GitHub Releases page, extract the complete
archive, and run AimTrainer.exe. Keep the included onnxruntime.dll, models
folder, assets folder, config.ini and assist.ini together beside it. The
application creates missing settings files with built-in defaults. Assist
profiles, practice profiles and diagnostics.log are stored beside the EXE.

Build and test (Windows)
------------------------
- Install Visual Studio 2022 with the C++ desktop workload, CMake, and Python
  3.11 or newer.
- Run build_exe.bat. Python is used only during packaging to export the supplied
  models/sunxds_0.8.0.pt weights to CPU ONNX; the shipped app is native C++20.
- The build downloads the official ONNX Runtime CPU package, configures and
  builds the native app, runs C++ regression tests, runs a packaged UI/model
  inference smoke test, and creates dist\AimTrainer.zip.
- GitHub Actions performs the Windows build and packaging checks and runs the
  platform-independent C++ tests with AddressSanitizer and UndefinedBehaviorSanitizer.

Features
--------
- CPU ONNX inference, Windows desktop capture, target selection and tracking.
- Click-through visible overlay for detection boxes, labels, confidence,
  capture border, selected-target and prediction lines, radius ring and crosshair.
- Hold-gated relative cursor assistance with sensitivity, smoothing, prediction,
  activation-key configuration, pause and Stop controls.
- Assist settings and named profiles, kept separate from local practice settings.
- Local moving-target practice with hits, misses, accuracy, streaks and profiles.
- Diagnostics for local settings and storage plus model loading and inference.

Data and project layout
-----------------------
- native/ ................ Native C++20 application, runtime, tests and CMake build.
- native/assist.ini ...... Model detection and cursor-assistance defaults.
- native/config.ini ...... Local click-practice defaults.
- native/assets/ ......... Startup portrait and third-party license notices.
- native/build_windows.ps1 Windows export, build, test and packaging script.
- build_exe.bat .......... Local Windows build entry point.
- .github/workflows/build-app-exe.yml
                           Windows package delivery and sanitized C++ tests.
- grief_ai_app/export_onnx.py
                           Packaging-time .pt-to-ONNX conversion only; the legacy
                           Python runtime is not packaged as the application.
