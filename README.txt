Jewware (native C++20)
======================

Jewware is a native Windows application for model-backed screen detection and
cursor assistance, with a separate local click-practice range. It uses the
supplied detector through CPU ONNX Runtime and ordinary Windows screen capture.

Detection starts only when you choose Start assistance. The transparent overlay
makes detections and the selected target visible. Cursor movement is enabled
only while you hold the configured activation key; releasing it stops movement
immediately. Use Stop or the configured pause key to interrupt assistance
manually. The application does not click or shoot automatically, use
hardware-specific input, or bypass anti-cheat systems. Use it only where screen
capture and cursor assistance are authorized.

Interface
---------
Jewware opens straight into the main window. A narrow icon rail switches between
Assistance, Practice and Diagnostics; the sidebar lists the pages of the active
section and shows live detection state. The top bar holds breadcrumbs, page
search, the activity feed and the current detection status. Settings pages keep
their changes in a sticky bar with an explicit save, so nothing is written to
disk until you choose Save. A confirmation step protects unsaved edits, profile
deletion and restoring defaults.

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
- native/src/ui.hpp ...... Presentation layer interface: tokens, canvas, components.
- native/src/ui_theme.cpp  Theme, GDI+ canvas, icon set and interaction state.
- native/src/ui_widgets.cpp Component library: buttons, switches, sliders, fields,
                           dropdowns, cards, scroll areas, tooltips.
- native/src/win_main.cpp  Jewware window, pages and window procedures.
- native/assist.ini ...... Model detection and cursor-assistance defaults.
- native/config.ini ...... Local click-practice defaults.
- native/assets/ ......... Third-party license notices.
- native/build_windows.ps1 Windows export, build, test and packaging script.
- build_exe.bat .......... Local Windows build entry point.
- .github/workflows/build-app-exe.yml
                           Windows package delivery and sanitized C++ tests.
- grief_ai_app/export_onnx.py
                           Packaging-time .pt-to-ONNX conversion only; the legacy
                           Python runtime is not packaged as the application.
