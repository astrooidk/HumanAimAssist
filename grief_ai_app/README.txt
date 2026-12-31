Jewware - main app (revamped old project)
========================================

This is the main Jewware app: the older project, revamped and renamed to
Jewware. It sits alongside the single-file alternate build (grief_ai.py at
the repo root) - run whichever you prefer.

Run it (Windows)
----------------
- Aim assistant:  run_ai.bat     (creates .venv, installs deps, runs run.py)
- Helper UI:      run_helper.bat (FastAPI + React UI on http://127.0.0.1:8501)
- EXE build:      see the Releases page; extract Jewware.zip, then run
                  Jewware.exe from the extracted folder (CPU ONNX runtime included).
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

What changed from the old project
----------------------------------
- Visible branding, titles, and startup banner: everything is Jewware now.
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
