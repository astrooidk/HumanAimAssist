griefAI Legacy (formerly Sunone Aimbot / Sunone Helper)
======================================================

This folder is the older project, rebranded to griefAI. It is kept intact
as the legacy/alternate build alongside the current single-file app
(grief_ai.py at the repo root). Nothing here replaces grief_ai.py — both
can be run; pick the one you want.

Run it (Windows)
----------------
- Aim assistant:  run_ai.bat     (creates .venv, installs deps, runs run.py)
- Helper UI:      run_helper.bat (FastAPI + React UI on http://127.0.0.1:8501)

Run it (Linux)
--------------
- Aim assistant:  ./run_ai.sh
- Helper UI:      ./run_helper.sh

Model
-----
config.ini defaults to ai_model_name = sunxds_0.8.0.pt. Copy the bundled
weights from ../models/sunxds_0.8.0.pt into this folder's models/ subfolder
(create it if needed), or change ai_model_name to a file in models/.

What changed from the old project (rename + small changes only)
---------------------------------------------------------------
- Visible branding, titles, and startup banner: Sunone -> griefAI.
- Helper API/UI tokens and stream markers renamed to griefai_*
  (SUNONE_HELPER_TOKEN is still accepted as a fallback env var).
- Upstream version checks and "reinstall from upstream" now resolve locally
  instead of downloading another project over these files.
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
- requirements.txt .............. legacy deps (superset of the root app's)

Notes
-----
- Windows first; the Linux scripts are best-effort.
- Needs Python 3.10+ and (for the Helper UI) Node.js LTS + npm.
- Check each program's rules - automation may violate its terms of use.
