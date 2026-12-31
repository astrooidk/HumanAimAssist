Aim Trainer - main app (revamped old project)
=========================================

This is the main Aim Trainer app: the older project, revamped and renamed to
Aim Trainer. It sits alongside the single-file alternate build (grief_ai.py at
the repo root) - run whichever you prefer.

Run it (Windows)
----------------
- Aim assistant:  run_ai.bat     (creates .venv, installs deps, runs run.py)
- Helper UI:      run_helper.bat (FastAPI + React UI on http://127.0.0.1:8501)
- EXE build:      see the Releases page; extract AimTrainer.zip, then run
                  AimTrainer.exe from the extracted folder (CPU ONNX runtime included).
                  If startup fails, the console waits for Enter to show the error.

Run it (Linux)
--------------
- Aim assistant:  ./run_ai.sh
- Helper UI:      ./run_helper.sh

Model
-----
config.ini defaults to ai_model_name = sunxds_0.8.0.pt for the Python workflow.
The Windows release converts those supplied weights to CPU ONNX during its
build and ships only the ONNX file, not the original .pt model or PyTorch. This
keeps the download much smaller and avoids requiring Python on the target PC.
The ONNX build keeps the same weights, confidence/IoU thresholds, letterbox
preprocessing and ByteTrack tracker as the PyTorch path, so detections match it
closely. CPU inference is slower than CUDA: `ai_device` is ignored, and
`ai_model_image_size` cannot change the bundled ONNX model's fixed input.

Control panel (Windows release)
--------------------------------
AimTrainer.exe opens a control window and starts the capture/aim worker as a
child process, so the console stays free for diagnostics.

- Status tab: live capture FPS, detection count, whether the aim key is held,
  pause state, Run diagnostics and Copy report.
- Aim tab: sensitivity, DPI, field of view, smoothing (aim_smoothing), aim
  radius in pixels (aim_radius, 0 = off), body aim point, prediction strength,
  confidence, capture FPS, activation key, headshot/hideout/prediction/tracker
  switches. Settings tagged "restart" need the worker restarted.
- Look tab: crosshair size, line width, colour, spin speed (0 = still), the aim
  radius ring and the overlay/detection toggles, with a live preview.
- Profiles tab: save the panel values as ./profiles/<name>.ini, load, rename or
  delete them.

Nothing is written to config.ini until Save & apply, because the worker reloads
the file (and restarts capture) whenever its modification time changes. Restore
defaults resets the panel to the shipped values; Reload file discards edits.
Runtime state lives in status.json and diagnostics.log beside the EXE.

What changed from the old project
----------------------------------
- Visible branding, titles, and startup banner: everything is Aim Trainer now.
- Targeting picks the detection closest to the aim point (the body point above
  box centre, or the head centre) and aims at that player's head when a head
  detection sits inside its body box, instead of at the nearest head anywhere.
  Holding hotkey_targeting moves the cursor there; sub-count movement is carried
  between frames so the cursor settles on the target instead of stalling short.
- The Windows release uses CPU ONNX inference and ByteTrack, and does not bundle PyTorch or Ultralytics.
- The overlay draws a spinning six-pointed star at the screen centre; set
  show_overlay = False / overlay_show_borders = True in config.ini to go back to
  the plain capture border.
- The release bundle drops the unused PyAV video stack and is UPX-compressed.
- Helper API/UI tokens and stream markers are griefai_*.
- No upstream version checks or "reinstall from upstream" downloads.
- Upstream funding links removed from .github/FUNDING.yml.
- .gitignore extended for local venvs, Helper UI builds, and state files.
- Several class names, mouse backends (Arduino / GHUB / Razer), capture
  methods (MSS / bettercam / OBS), overlay/debug windows, hotkeys, and the
  Helper's Config/Export/Train/Tests tabs are unchanged from the old project.

Layout
------
- run.py ........................ main capture -> detect -> aim loop
- logic/ ........................ capture, mouse, shooting, overlay, config
- helper_api.py ................. FastAPI backend for the Helper UI
- helper_ui/ .................... React + Vite config UI (Config/Export/
                                  Train/Tests)
- config.ini .................... all settings (capture FPS, model, hotkeys)
- requirements.txt .............. deps for this app (superset of the root app's)

Notes
-----
- Windows first; the Linux scripts are best-effort.
- Needs Python 3.10+ and (for the Helper UI) Node.js LTS + npm.
- Check each program's rules - automation may violate its terms of use.
