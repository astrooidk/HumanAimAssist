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
visible, and falls back to GDI capture when duplication is unavailable. Mouse
movement uses the standard Windows mouse_event path by default, with SendInput
available as an option. If a game ignores synthetic mouse input (for example
because it runs as administrator or uses raw device input), connect the Teensy
Raw HID bridge described below and choose Mouse output > Auto, or start Jewware
as administrator so its input reaches the game. The Assist settings page also
includes a guided aim-gain calibration that measures your game's mouse counts
per captured pixel by sending small probe movements and watching the target
shift, and an option to use the measured gain instead of the FOV/DPI model.

Mouse bridges and games
-----------------------
native/hardware/teensy/TeensyMouseRawHidBridge (hardware/teensy/
TeensyMouseRawHidBridge in the packaged ZIP) holds the Arduino/Teensy 4.1
firmware (TeensyMouseRawHidBridge.ino and name.c). Flash it with the Teensy
USB Type set to a Raw HID + Mouse combination. The device enumerates as a
genuine USB HID mouse; Jewware finds its Raw HID interface automatically in
Mouse output > Auto and sends 64-byte relative-move packets to it, so games see
hardware-level movement even in exclusive fullscreen. The board can also act as
a pass-through for a physical mouse connected to its USB host port.

Assist profiles can store a bound game process name (for example cs2.exe).
With "Switch profile for the bound game in front" enabled, Jewware watches the
foreground window and loads the matching profile automatically when that game
comes to the front; unsaved edits are never discarded silently.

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
archive, and run AimTrainer.exe. Windows asks for administrator permission when
it starts (AimTrainer.exe is built with a requireAdministrator manifest), so
cursor input and screen capture work with elevated games and launchers. Keep
the included onnxruntime.dll, models folder, assets folder, config.ini and
assist.ini together beside it. The application creates missing settings files
with built-in defaults. Assist profiles and diagnostics.log are stored beside
the EXE.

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
- Hold-gated relative cursor assistance that locks onto the detected head with
  a responsive per-frame correction, calibrated with capture field of view,
  mouse DPI, in-game sensitivity, lock-on strength, smoothing and prediction, or
  with the measured counts-per-pixel gain from on-screen calibration.
- Mouse output choice: Auto (Teensy Raw HID bridge first), Windows mouse_event,
  or Windows SendInput, with live mouse output, moves sent and failed-input
  telemetry on the Assist page.
- Assist settings and named profiles, saved separately from the diagnostics
  settings file, with optional automatic switching by bound foreground game.
- Diagnostics for settings and storage plus model loading and inference.
- The Windows smoke test renders every page, verifies the pages are non-blank
  and visually distinct, and writes BMP screenshots for the CI artifact.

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
- native/hardware/teensy  Teensy Raw HID mouse-bridge firmware (shipped in the
                           package under hardware/teensy).
- native/config.ini ...... Settings file created and checked by diagnostics.
- native/assets/ ......... Third-party license notices.
- native/build_windows.ps1 Windows export, build, test and packaging script.
- build_exe.bat .......... Local Windows build entry point.
- .github/workflows/build-app-exe.yml
                           Windows package delivery and sanitized C++ tests.
- grief_ai_app/export_onnx.py
                           Packaging-time .pt-to-ONNX conversion only; the legacy
                           Python runtime is not packaged as the application.
