Jewware (native C++20)
======================

Jewware is a native Windows application for model-backed screen detection and
cursor assistance. It uses the supplied detector through CPU ONNX Runtime and
ordinary Windows screen capture.

Detection starts only when you choose Start assistance. The transparent overlay
makes detections and the selected target visible. Cursor movement is enabled
only while you hold the configured activation key (right mouse button by
default); releasing it stops movement immediately, and the cursor locks onto the
detected head point instead of the body centre. Use Stop or the configured pause
key to interrupt assistance manually. The application does not click or shoot
automatically, use hardware-specific input, or bypass anti-cheat systems. Use it
only where screen capture and cursor assistance are authorized.

Screen capture prefers DirectX desktop duplication, so fullscreen games are
visible, and falls back to GDI capture when duplication is unavailable. If the
game runs as administrator, start Jewware as administrator as well so its mouse
input reaches the game.

Interface
---------
Jewware opens straight into the main window. A narrow icon rail switches between
Assistance and Diagnostics; the sidebar lists the pages of each section and
shows live detection state. The top bar holds breadcrumbs, page search, the
activity feed and the current detection status. The Assist settings page keeps
its changes in a sticky bar with an explicit save, so nothing is written to disk
until you choose Save. A confirmation step protects unsaved edits, profile
deletion and restoring defaults.

The pages are Assist (live state and telemetry), Assist settings (capture region,
target selection, cursor response, keys, overlay and crosshair), Assist profiles
(named presets) and Diagnostics (local checks and model inference).

Download and run
----------------
Download AimTrainer.zip from the GitHub Releases page, extract the complete
archive, and run AimTrainer.exe. Keep the included onnxruntime.dll, models
folder, assets folder, config.ini and assist.ini together beside it. The
application creates missing settings files with built-in defaults. Assist
profiles and diagnostics.log are stored beside the EXE.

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
- CPU ONNX inference, DirectX desktop capture with GDI fallback, target
  selection and tracking.
- Click-through visible overlay for detection boxes, labels, confidence,
  capture border, selected-target and prediction lines, radius ring and crosshair.
- Hold-gated relative cursor assistance that locks onto the detected head,
  calibrated with capture field of view, mouse DPI, in-game sensitivity,
  lock-on strength, smoothing and prediction.
- Assist settings and named profiles, saved separately from the diagnostics
  settings file.
- Diagnostics for settings and storage plus model loading and inference.

Web preview
-----------
index.html at the repository root is a browser preview of the interface, with
its styles and script in web/. Open it through the app's Run button, or serve
the repository root with any static file server.

Data and project layout
-----------------------
- native/ ................ Native C++20 application, runtime, tests and CMake build.
- native/src/ui.hpp ...... Presentation layer interface: tokens, canvas, components.
- native/src/ui_theme.cpp  Theme, GDI+ canvas, icon set and interaction state.
- native/src/ui_widgets.cpp Component library: buttons, switches, sliders, fields,
                           dropdowns, cards, scroll areas, tooltips.
- native/src/win_main.cpp  Jewware window, pages and window procedures.
- native/assist.ini ...... Model detection and cursor-assistance defaults.
- native/config.ini ...... Settings file created and checked by diagnostics.
- native/assets/ ......... Third-party license notices.
- native/build_windows.ps1 Windows export, build, test and packaging script.
- build_exe.bat .......... Local Windows build entry point.
- .github/workflows/build-app-exe.yml
                           Windows package delivery and sanitized C++ tests.
- grief_ai_app/export_onnx.py
                           Packaging-time .pt-to-ONNX conversion only; the legacy
                           Python runtime is not packaged as the application.
