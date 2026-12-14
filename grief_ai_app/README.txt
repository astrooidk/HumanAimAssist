griefAI - main app (revamped old project)
========================================

This is the main griefAI app: the older project, revamped and renamed to
griefAI. It sits alongside the single-file alternate build (grief_ai.py at
the repo root) - run whichever you prefer.

Run it (Windows)
----------------
- Aim assistant:  run_ai.bat     (creates .venv, installs deps, runs run.py)
- Helper UI:      run_helper.bat (FastAPI + React UI on http://127.0.0.1:8501)
- EXE build:      see the Releases page; extract griefAI.zip, then run
                  griefAI.exe from the extracted folder (CPU-only PyTorch is included)

Run it (Linux)
--------------
- Aim assistant:  ./run_ai.sh
- Helper UI:      ./run_helper.sh

Model
-----
config.ini defaults to ai_model_name = sunxds_0.8.0.pt, bundled in models/
next to this README. Change ai_model_name in config.ini to use another
file from models/. The release bundle uses the same .pt weights and PyTorch/Ultralytics detection
path as the Python version. It bundles CPU-only PyTorch, so inference can be
slower than a CUDA-enabled setup, but no separate Python installation is needed.

What changed from the old project
----------------------------------
- Visible branding, titles, and startup banner: everything is griefAI now.
- The Windows release bundles CPU PyTorch and keeps the original .pt / Ultralytics inference and ByteTrack path.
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
