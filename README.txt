Grief (native C++20)
====================

Grief is a native Windows application for model-backed screen detection and
cursor assistance. It uses the supplied detector through CPU ONNX Runtime and
ordinary Windows screen capture. The executable is AimTrainer.exe.

Detection starts only when you choose Start assistance. The transparent overlay
makes detections and the selected target visible. Cursor movement is enabled
only while you hold the configured activation key (right mouse button by
default); releasing it stops movement immediately, and the cursor locks onto the
closest detected target. Use Stop or the configured pause key to interrupt
assistance manually. The application does not click or shoot automatically, use
hardware-specific input, or bypass anti-cheat systems. Use it only where screen
capture and cursor assistance are authorized.

Screen capture prefers DirectX desktop duplication, so fullscreen games are
visible, and falls back to GDI capture when duplication is unavailable. Mouse
movement uses the standard Windows mouse_event path by default, with SendInput
available as an option. If a game ignores synthetic mouse input (for example
because it runs as administrator or uses raw device input), connect the Teensy
Raw HID bridge described below and choose Mouse output > Auto, or start Grief
as administrator so its input reaches the game. The Settings page also includes
a guided aim-gain calibration that measures your game's mouse counts per
captured pixel by sending small probe movements and watching the target shift,
and an option to use the measured gain instead of the FOV/DPI model.

Mouse bridges and games
-----------------------
native/hardware/teensy/TeensyMouseRawHidBridge (hardware/teensy/
TeensyMouseRawHidBridge in the packaged ZIP) holds the Arduino/Teensy 4.1
firmware (TeensyMouseRawHidBridge.ino and name.c). Flash it with the Teensy
USB Type set to a Raw HID + Mouse combination. The device enumerates as a
genuine USB HID mouse; Grief finds its Raw HID interface automatically in
Mouse output > Auto and sends 64-byte relative-move packets to it, so games see
hardware-level movement even in exclusive fullscreen. The board can also act as
a pass-through for a physical mouse connected to its USB host port.

Assist profiles can store a bound game process name (for example cs2.exe).
With "Switch profile for the bound game in front" enabled, Grief watches the
foreground window and loads the matching profile automatically when that game
comes to the front; unsaved edits are never discarded silently.

Interface
---------
Grief opens straight into a smoky glass main window over a background image.
The sidebar lists the pages (Aimbot, Settings, Profiles, Diagnostics), holds
page search, the activity feed and the live detection state. The background can
be any image or animated GIF: choose one in Settings > Background or place a
file named background beside AimTrainer.exe; blur, brightness, dim and zoom are
adjustable and saved with your settings. Detection boxes are a single rainbow
outline per detected thing and carry no text.

The pages are Aimbot (state, activation, prediction, telemetry, FOV and
accuracy), Settings (capture region, cursor response, keys, background, target
selection, overlay and crosshair), Profiles (named presets) and Diagnostics
(local checks and model inference). The Settings page keeps changes in a save
bar with an explicit save, and a confirmation step protects unsaved edits,
profile deletion and restoring defaults.

Download and run
----------------
Download AimTrainer.zip from the GitHub Releases page, extract the complete
archive, and run AimTrainer.exe. Windows asks for administrator permission when
it starts (AimTrainer.exe is built with a requireAdministrator manifest), so
cursor input and screen capture work with elevated games and launchers. Keep
the included onnxruntime.dll, models folder, fonts folder, assets folder,
config.ini and assist.ini together beside it. The application creates missing
settings files with built-in defaults. Assist profiles and diagnostics.log are
stored beside the EXE.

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
- Click-through visible overlay with one rainbow box per detected thing (no
  text), capture border, selected-target and prediction lines, radius ring and
  crosshair.
- Hold-gated relative cursor assistance that locks onto the closest detected
  target with a responsive per-frame correction, calibrated with capture field
  of view, mouse DPI, in-game sensitivity, lock-on strength, smoothing and
  prediction, or with the measured counts-per-pixel gain from on-screen
  calibration.
- Mouse output choice: Auto (Teensy Raw HID bridge first), Windows mouse_event,
  or Windows SendInput, with live mouse output, moves sent and failed-input
  telemetry on the Aimbot page.
- Assist settings and named profiles, saved separately from the diagnostics
  settings file, with optional automatic switching by bound foreground game.
- Background image/GIF support with blur, brightness, dim and zoom controls.
- Diagnostics for settings and storage plus model loading and inference.
- The Windows smoke test renders every page, verifies the pages are non-blank
  and visually distinct, and writes BMP screenshots for the CI artifact.

Web preview
-----------
index.html at the repository root is a browser preview of the interface, with
its styles and script in web/. Open it through the app's Run button, or serve
the repository root with any static file server. The preview can also pick its
own background image in Settings > Background.

Data and project layout
-----------------------
- native/ ................ Native C++20 application, runtime, tests and CMake build.
- native/src/win_main.cpp  Grief window, glass pages, background loader and overlay.
- native/third_party/imgui Dear ImGui (pinned) and the ImKit integration.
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
