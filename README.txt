Aim Trainer (C++20)
==================

Aim Trainer is a standalone Windows practice app. It draws moving targets in its
own window; you aim and click them with the normal mouse. It does not capture
other apps, read game state, install global hooks, inject mouse input, or bypass
anti-cheat systems.

Download
--------
The Windows package is published as AimTrainer.zip on the GitHub Releases page
when the C++ build workflow succeeds. Extract the whole ZIP and run
AimTrainer.exe. Keep config.ini beside it; profiles and diagnostics.log are
stored in that same folder.

Build and test (Windows)
------------------------
- Run build_exe.bat to configure with CMake, build the app, run the C++ tests,
  and create dist\AimTrainer.zip.
- Or run these commands from the repository root:
    cmake -S native -B build-native -A x64
    cmake --build build-native --config Release
    ctest --test-dir build-native -C Release --output-on-failure
- The GitHub Actions workflow performs the same configure, build and test steps,
  then uploads a ZIP artifact and publishes the release on pushes to main.

Features
--------
- Practice dashboard with hits, misses, accuracy and best streak.
- A local moving-target range. Click targets directly; no cursor movement is
  performed by the application.
- Settings for target size, speed and count, practice duration, target highlight
  radius, render cap, and the spinning-star crosshair's size, colour picker,
  width and rotation speed. Zero turns off the radius gate or makes the star stationary.
- Separate toggles for the crosshair, radius ring, target labels and motion trails.
- Local profiles with save, load, duplicate, rename and confirmed delete;
  loading warns before discarding unsaved settings.
- Local diagnostics for settings, profile storage, target selection and scoring.

Data and project layout
-----------------------
- native/ ............... C++20 Win32 app, platform-independent practice core,
                          CMake build and core tests.
- native/config.ini ..... Default settings copied beside the packaged EXE.
- build_exe.bat ......... Local build, tests and ZIP packaging.
- .github/workflows/build-app-exe.yml
                          Windows CI, artifact and release build.
- grief_ai.py and grief_ai_app/
                          Legacy Python sources retained for reference; not
                          built into or distributed with the current app.
