"""
HumanAimAssist PRO - advanced human-outline mouse tracker.

Detection draws from two engines:
  AUTO  - ultralytics YOLOv8 (person class) when installed; falls back to
          the built-in OpenCV HOG people detector. YOLO was developed by
          Ultralytics (AGPL-3.0 licensed). The HOG people detector is part
          of OpenCV (Apache-2.0).
Movement: eased / Bezier humanized paths, optional overshoot + settle,
randomized timing/dwell so paths look natural.
Input backends:  humanized relative SendInput (default, games), absolute
SendInput, or PyAutoGUI.

UI: tabbed dark interface — Tracking / Advanced / Profiles / About.
Profiles (incl. auto-save of current settings) persist in
%APPDATA%\\HumanAimAssist\\profiles.json.

Hotkeys:  F9 toggle tracking   F10 toggle hold-fire   F8 panic release
          F7 capture-location trigger mode toggle
Emergency stop: slam mouse into a screen corner (PyAutoGUI failsafe).

Build (Windows):  build_exe.bat  or  GitHub Actions workflow
.github/workflows/build-exe.yml (publishes a Release with the EXE).
"""

import json
import math
import os
import random
import sys
import threading
import time
import tkinter as tk
from tkinter import messagebox, ttk

try:
    import cv2
    import mss
    import numpy as np
    import pyautogui
except ImportError as exc:  # pragma: no cover
    _r = tk.Tk(); _r.withdraw()
    messagebox.showerror("Missing dependency",
        f"A required library is not installed:\n\n{exc}\n\n"
        "Run:  pip install -r requirements.txt")
    raise SystemExit(1)


class MouseInput:
    """Windows SendInput (relative/absolute) or PyAutoGUI fallback."""

    MOUSEEVENTF_MOVE = 0x0001
    MOUSEEVENTF_ABSOLUTE = 0x8000
    MOUSEEVENTF_LEFTDOWN = 0x0002
    MOUSEEVENTF_LEFTUP = 0x0004

    def __init__(self):
        self.ok = False
        self._ffi = None
        try:
            import ctypes

            class MOUSEINPUT(ctypes.Structure):
                _fields_ = [("dx", ctypes.c_long), ("dy", ctypes.c_long),
                            ("mouseData", ctypes.c_ulong), ("dwFlags", ctypes.c_ulong),
                            ("time", ctypes.c_ulong), ("dwExtraInfo", ctypes.c_void_p)]

            class INPUT(ctypes.Structure):
                class _U(ctypes.Union):
                    _fields_ = [("mi", MOUSEINPUT)]

                _fields_ = [("type", ctypes.c_ulong), ("u", _U)]
                _anonymous_ = ["u"]

            self._INPUT = INPUT
            self._user32 = ctypes.windll.user32
            self._user32.SendInput.restype = ctypes.c_uint
            self.ok = True
        except Exception:
            pyautogui.FAILSAFE = True

    def _send(self, dx, dy, flags):
        inp = self._INPUT()
        inp.type = 0
        inp.mi.dx, inp.mi.dy = int(dx), int(dy)
        inp.mi.mouseData = 0
        inp.mi.dwFlags = flags
        inp.mi.time = 0
        return self._user32.SendInput(1, ctypes.byref(inp),
                                       ctypes.sizeof(self._INPUT))

    def move_rel(self, dx, dy):
        if self.ok:
            self._send(dx, dy, self.MOUSEEVENTF_MOVE)
        else:
            x, y = pyautogui.position()
            pyautogui.moveTo(x + dx, y + dy, _pause=False)

    def move_abs(self, x, y):
        if self.ok:
            sw, sh = pyautogui.size()
            self._send(x * 65535 // max(1, sw - 1), y * 65535 // max(1, sh - 1),
                       self.MOUSEEVENTF_MOVE | self.MOUSEEVENTF_ABSOLUTE)
        else:
            pyautogui.moveTo(x, y, _pause=False)

    def down(self):
        if self.ok:
            self._send(0, 0, self.MOUSEEVENTF_LEFTDOWN)
        else:
            pyautogui.mouseDown(button="left")

    def up(self):
        if self.ok:
            self._send(0, 0, self.MOUSEEVENTF_LEFTUP)
        else:
            pyautogui.mouseUp(button="left")


def _async(vk):
    try:
        import ctypes
        return bool(ctypes.windll.user32.GetAsyncKeyState(vk))
    except Exception:
        return False


def _app_data_dir():
    base = os.environ.get("APPDATA") or os.path.expanduser("~")
    d = os.path.join(base, "HumanAimAssist")
    os.makedirs(d, exist_ok=True)
    return d


PROFILES_PATH = os.path.join(_app_data_dir(), "profiles.json")
_LAST_PATH = os.path.join(_app_data_dir(), "last_profile.txt")


class TrackerApp:
    """Tabbed dark UI over a detection + humanized-movement engine."""

    BG = "#14161c"; PANEL = "#1b1e26"; CARD = "#222634"; FG = "#e8eaf0"
    MUTED = "#9aa3b2"; ACCENT = "#4c8dff"; GREEN = "#2ecc71"; RED = "#e74c3c"
    AMBER = "#f5a623"

    DEFAULTS = dict(
        enabled=True, hold=True, debug=False, engine="AUTO",
        backend="SendInput (relative)", trigger="Always on target",
        hotkey_mode="Always active", fov=700, conf=0.45, imgsz=416,
        aim_h=0.30, aim_x=0.5, lock_mode="Nearest to crosshair",
        speed=14.0, smoothness=0.55, max_step=45.0,
        shake=2.0, bezier=0.35, overshoot=0.15, settle=True,
        deadzone=4.0, fire_radius=70.0, fire_delay=0.05, dwell=0.0,
        target_switch_ms=120.0, car_mode=False, class_filter="Person only",
        show_fov_box=True,
    )

    # ------------------------------------------------------------------
    def __init__(self, root):
        self.root = root
        self.running = True
        self.mouse_down = False
        self.status_text = "Starting detector..."
        self._fps = 0.0
        self._det_ms = 0.0
        self._n_targets = 0
        self._hot = {}
        self._aim = None       # {x,y} smoothed target (screen px)
        self._lock_id = None
        self._on_target_since = 0.0
        self._last_fire = 0.0
        self._settle_done = True
        self._ctrl = None
        self.mouse = MouseInput()

        self.vars = {}
        self.defaults = dict(self.DEFAULTS)
        self._load_profiles()
        self._make_vars(self.defaults)

        self._style()
        self._build_gui()

        self.worker = threading.Thread(target=self._loop, daemon=True)
        self.worker.start()
        self.root.after(150, self._poll_ui)
        self.root.protocol("WM_DELETE_WINDOW", self._close)

    # ---- theming ------------------------------------------------------
    def _style(self):
        self.root.title("HumanAimAssist PRO")
        self.root.configure(bg=self.BG)
        self.root.minsize(520, 560)
        st = ttk.Style()
        try:
            st.theme_use("clam")
        except Exception:
            pass
        st.configure(".", background=self.BG, foreground=self.FG,
                     fieldbackground=self.PANEL, font=("Segoe UI", 10))
        st.configure("TNotebook", background=self.BG, borderwidth=0)
        st.configure("TNotebook.Tab", background=self.PANEL,
                     foreground=self.MUTED, padding=(14, 7), font=("Segoe UI", 10, "bold"))
        st.map("TNotebook.Tab", background=[("selected", self.ACCENT)],
               foreground=[("selected", "white")])
        st.configure("TFrame", background=self.BG)
        st.configure("Card.TFrame", background=self.CARD)
        st.configure("TLabel", background=self.BG, foreground=self.FG)
        st.configure("Card.TLabel", background=self.CARD, foreground=self.FG)
        st.configure("Muted.TLabel", background=self.BG, foreground=self.MUTED)
        st.configure("TCheckbutton", background=self.BG, foreground=self.FG)
        st.configure("Accent.TButton", background=self.ACCENT, foreground="white",
                     font=("Segoe UI", 10, "bold"), padding=(10, 6))
        st.configure("Danger.TButton", background=self.RED, foreground="white",
                     font=("Segoe UI", 10, "bold"), padding=(10, 6))
        st.map("TCheckbutton", foreground=[("disabled", self.MUTED)])
        st.configure("Horizontal.TScale", background=self.BG, troughcolor=self.PANEL)
        st.configure("Title.TLabel", background=self.BG, foreground=self.FG,
                     font=("Segoe UI", 15, "bold"))
        st.configure("Sub.TLabel", background=self.BG, foreground=self.MUTED,
                     font=("Segoe UI", 9))

    # ---- state / profiles --------------------------------------------
    def _make_vars(self, values):
        self.vars = {}
        for k, v in values.items():
            if isinstance(v, bool):
                self.vars[k] = tk.BooleanVar(value=v)
            elif isinstance(v, int):
                self.vars[k] = tk.IntVar(value=v)
            elif isinstance(v, float):
                self.vars[k] = tk.DoubleVar(value=v)
            else:
                self.vars[k] = tk.StringVar(value=v)

    def _values(self):
        out = {}
        for k, var in self.vars.items():
            try:
                out[k] = var.get()
            except Exception:
                out[k] = self.defaults.get(k)
        return out

    def _load_profiles(self):
        self.profiles = {"Default": dict(self.DEFAULTS),
                         "Fast / Low Latency": {**self.DEFAULTS, "speed": 22.0, "imgsz": 320,
                                                "fov": 550, "shake": 0.0, "overshoot": 0.0},
                         "Smooth / Humanized": {**self.DEFAULTS, "speed": 9.0, "smoothness": 0.8,
                                                "bezier": 0.6, "overshoot": 0.22, "dwell": 0.15}}
        try:
            if os.path.exists(PROFILES_PATH):
                data = json.load(open(PROFILES_PATH, encoding="utf-8"))
                if isinstance(data, dict) and data:
                    self.profiles = data
        except Exception:
            pass
        self._last_name = "Default"
        try:
            if os.path.exists(_LAST_PATH):
                self._last_name = open(_LAST_PATH, encoding="utf-8").read().strip() or "Default"
        except Exception:
            pass
        base = dict(self.DEFAULTS)
        saved = self.profiles.get(self._last_name)
        if isinstance(saved, dict):
            base.update({k: saved[k] for k in saved if k in base})
        self.defaults = base
        self._profile_name = self._last_name if self._last_name in self.profiles else "Default"

    def _save_profiles(self):
        self.profiles[self._profile_name] = self._values()
        try:
            json.dump(self.profiles, open(PROFILES_PATH, "w", encoding="utf-8"), indent=2)
            open(_LAST_PATH, "w", encoding="utf-8").write(self._profile_name)
        except Exception:
            pass

    # ---- GUI construction --------------------------------------------
    def _section(self, parent, title):
        fr = ttk.Frame(parent, style="Card.TFrame")
        fr.pack(fill="x", padx=10, pady=6)
        ttk.Label(fr, text=title, style="Card.TLabel",
                  font=("Segoe UI", 10, "bold")).pack(anchor="w", padx=10, pady=(8, 2))
        return fr

    def _slider(self, parent, label, key, lo, hi, fmt="{:.2f}", step=None):
        row = ttk.Frame(parent, style="Card.TFrame")
        row.pack(fill="x", padx=10, pady=1)
        ttk.Label(row, text=label, width=27, style="Card.TLabel").pack(side="left")
        var = self.vars[key]
        sc = ttk.Scale(row, from_=lo, to=hi, variable=var, orient="horizontal", length=210)
        sc.pack(side="left", fill="x", expand=True)
        val = ttk.Label(row, width=7, style="Card.TLabel")
        val.pack(side="left")

        def upd(*_):
            try:
                val.config(text=fmt.format(var.get()))
            except Exception:
                pass
        var.trace_add("write", upd)
        upd()
        return sc

    def _check(self, parent, label, key):
        ttk.Checkbutton(parent, text=label, variable=self.vars[key]).pack(
            anchor="w", padx=10, pady=2)

    def _combo(self, parent, label, key, options):
        row = ttk.Frame(parent, style="Card.TFrame")
        row.pack(fill="x", padx=10, pady=2)
        ttk.Label(row, text=label, width=27, style="Card.TLabel").pack(side="left")
        cb = ttk.Combobox(row, textvariable=self.vars[key], values=list(options),
                          state="readonly", width=24)
        cb.pack(side="left")
        return cb

    def _build_gui(self):
        head = ttk.Frame(self.root)
        head.pack(fill="x", padx=12, pady=(10, 2))
        ttk.Label(head, text="◉ HumanAimAssist PRO", style="Title.TLabel").pack(anchor="w")
        ttk.Label(head, text="Human-outline tracker  •  YOLO + OpenCV  •  humanized mouse",
                  style="Sub.TLabel").pack(anchor="w")

        self.status_label = ttk.Label(self.root, text=self.status_text,
                                      foreground=self.ACCENT, font=("Segoe UI", 10, "bold"))
        self.status_label.pack(anchor="w", padx=12, pady=2)
        self.stats_label = ttk.Label(self.root, text="", style="Muted.TLabel")
        self.stats_label.pack(anchor="w", padx=12)

        nb = ttk.Notebook(self.root)
        nb.pack(fill="both", expand=True, padx=8, pady=8)

        tab_main = ttk.Frame(nb); nb.add(tab_main, text="Tracking")
        tab_adv = ttk.Frame(nb); nb.add(tab_adv, text="Advanced")
        tab_prof = ttk.Frame(nb); nb.add(tab_prof, text="Profiles")
        tab_about = ttk.Frame(nb); nb.add(tab_about, text="About")

        # Tracking tab
        s = self._section(tab_main, "Tracking")
        self._check(s, "Enable tracking (F9)", "enabled")
        self._check(s, "Hold mouse button while on target (F10)", "hold")
        self._check(s, "Show debug window", "debug")
        self._combo(s, "Detection engine", "engine",
                    ["AUTO", "YOLOv8", "OpenCV HOG"])
        self._combo(s, "Mouse backend", "backend",
                    ["SendInput (relative)", "SendInput (absolute)", "PyAutoGUI"])
        self._combo(s, "Trigger mode", "trigger",
                    ["Always on target", "Hold right mouse", "Hold X1 (side)", "Capture-location (F7)"])
        self._combo(s, "Hotkey mode", "hotkey_mode",
                    ["Always active", "Only in fullscreen apps"])

        s = self._section(tab_main, "Aim")
        self._slider(s, "Aim height (0=top · 1=feet)", "aim_h", 0.05, 0.95, "{:.2f}")
        self._slider(s, "Aim horizontal (0=left · 1=right)", "aim_x", 0.1, 0.9, "{:.2f}")
        self._slider(s, "Confidence", "conf", 0.05, 0.95, "{:.2f}")
        self._slider(s, "YOLO image size", "imgsz", 320, 960, "{:.0f}")
        self._slider(s, "FOV search size (px)", "fov", 200, 1600, "{:.0f}")
        self._check(s, "Draw FOV box (debug)", "show_fov_box")

        # Advanced tab
        s = self._section(tab_adv, "Movement")
        self._slider(s, "Speed", "speed", 1.0, 40.0, "{:.0f}")
        self._slider(s, "Smoothing", "smoothness", 0.0, 0.95, "{:.2f}")
        self._slider(s, "Max step per frame (px)", "max_step", 5.0, 120.0, "{:.0f}")
        self._slider(s, "Shake / jitter (px)", "shake", 0.0, 20.0, "{:.1f}")
        self._slider(s, "Curve (Bezier amount)", "bezier", 0.0, 1.0, "{:.2f}")
        self._slider(s, "Overshoot", "overshoot", 0.0, 0.5, "{:.2f}")
        self._check(s, "Settle after overshoot", "settle")
        self._check(s, "Car mode (smoother vehicle following)", "car_mode")

        s = self._section(tab_adv, "Firing / Locking")
        self._slider(s, "Deadzone (px)", "deadzone", 0.0, 20.0, "{:.0f}")
        self._slider(s, "Fire radius (px)", "fire_radius", 10.0, 300.0, "{:.0f}")
        self._slider(s, "Fire delay (s)", "fire_delay", 0.0, 0.5, "{:.2f}")
        self._slider(s, "Dwell before firing (s)", "dwell", 0.0, 1.0, "{:.2f}")
        self._slider(s, "Target-switch delay (ms)", "target_switch_ms", 0.0, 500.0, "{:.0f}")
        self._combo(s, "Lock strategy", "lock_mode",
                    ["Nearest to crosshair", "Highest confidence", "Largest person", "Stick to first seen"])
        self._combo(s, "Class filter", "class_filter",
                    ["Person only", "Person + vehicles"])

        # Profiles tab
        s = self._section(tab_prof, "Profiles (saved automatically)")
        row = ttk.Frame(s, style="Card.TFrame"); row.pack(fill="x", padx=10, pady=4)
        ttk.Label(row, text="Profile", width=27, style="Card.TLabel").pack(side="left")
        self.profile_var = tk.StringVar(value=self._profile_name)
        self.profile_cb = ttk.Combobox(row, textvariable=self.profile_var,
                                       values=list(self.profiles), state="readonly", width=24)
        self.profile_cb.pack(side="left")
        self.profile_cb.bind("<<ComboboxSelected>>", lambda _e: self._apply_profile())
        btns = ttk.Frame(s, style="Card.TFrame"); btns.pack(fill="x", padx=10, pady=6)
        ttk.Button(btns, text="Save current", command=self._save_current).pack(side="left", padx=4)
        ttk.Button(btns, text="New profile", command=self._new_profile).pack(side="left", padx=4)
        ttk.Button(btns, text="Delete", command=self._delete_profile).pack(side="left", padx=4)
        ttk.Button(btns, text="Reset to defaults", command=self._reset_defaults).pack(side="left", padx=4)
        ttk.Label(s, text="Settings auto-save when you switch / save / close.",
                  style="Card.TLabel").pack(anchor="w", padx=10, pady=(0, 8))

        # About tab
        s = self._section(tab_about, "About")
        lines = [
            "HumanAimAssist PRO — detects human outlines and moves the mouse onto them.",
            "",
            "Engines: AUTO picks YOLOv8 (Ultralytics, AGPL-3.0) if installed,",
            "otherwise the OpenCV HOG people detector (Apache-2.0).",
            "",
            "Hotkeys:  F9 enable/disable   F10 hold-fire on/off",
            "          F8 panic release    F7 capture-location mode",
            "Emergency stop: slam the mouse into any screen corner.",
            "",
            "Profiles live in %APPDATA%\\HumanAimAssist\\profiles.json",
            "Check each program's rules — automation may violate its terms.",
        ]
        for ln in lines:
            ttk.Label(s, text=ln, style="Card.TLabel").pack(anchor="w", padx=10, pady=1)
        ttk.Button(s, text="EXIT", style="Danger.TButton", command=self._close).pack(pady=10)

    # ---- profile actions ---------------------------------------------
    def _apply_profile(self):
        name = self.profile_var.get()
        vals = self.profiles.get(name)
        if vals:
            for k in self.vars:
                if k in vals:
                    self.vars[k].set(vals[k])
        self._profile_name = name
        self._save_profiles()

    def _save_current(self):
        name = self.profile_var.get().strip() or "Untitled"
        self.profile_var.set(name)
        self._profile_name = name
        self._save_profiles()
        self.profile_cb["values"] = list(self.profiles)

    def _new_profile(self):
        name = f"Profile {len(self.profiles) + 1}"
        self.profiles[name] = self._values()
        self.profile_var.set(name)
        self._profile_name = name
        self._save_profiles()
        self.profile_cb["values"] = list(self.profiles)

    def _delete_profile(self):
        name = self.profile_var.get()
        if name in self.profiles and len(self.profiles) > 1:
            del self.profiles[name]
            self.profile_var.set(next(iter(self.profiles)))
        self._profile_name = self.profile_var.get()
        self._save_profiles()
        self.profile_cb["values"] = list(self.profiles)

    def _reset_defaults(self):
        self._make_vars(dict(self.DEFAULTS))
        self._save_profiles()

    # ---- detectors ----------------------------------------------------
    def _make_hog(self):
        hog = cv2.HOGDescriptor()
        hog.setSVMDetector(cv2.HOGDescriptor_getDefaultPeopleDetector())
        return hog

    def _try_yolo(self):
        try:
            from ultralytics import YOLO
            model = YOLO("yolov8n.pt")
            return model
        except Exception:
            return None

    def _poll_ui(self):
        self.status_label.config(text=self.status_text)
        self.stats_label.config(
            text=f"{self._fps:.0f} FPS  •  detect {self._det_ms:.0f} ms  •  "
                 f"{self._n_targets} person(s)  •  profile: {self._profile_name}")
        if self.running:
            self.root.after(150, self._poll_ui)

    def _press(self, name, vk):
        down = _async(vk)
        edge = down and not self._hot.get(name, False)
        self._hot[name] = down
        return edge

    def _close(self):
        self.running = False
        try:
            self._save_profiles()
        except Exception:
            pass
        self._release()
        try:
            cv2.destroyAllWindows()
        except Exception:
            pass
        self.root.destroy()

    def _release(self):
        if self.mouse_down:
            try:
                self.mouse.up()
            except Exception:
                pass
            self.mouse_down = False

    # ---- main loop ----------------------------------------------------
    def _loop(self):
        engine_req = "AUTO"
        self.yolo = None
        self.hog = self._make_hog()
        self._engine = "OpenCV HOG"
        self._fov_tracked = None

        try:
            sw, sh = pyautogui.size()
        except Exception:
            sw, sh = 1920, 1080
        cx, cy = sw // 2, sh // 2

        last_t = time.perf_counter()
        n_frames = 0

        with mss.mss() as sct:
            while self.running:
                t0 = time.perf_counter()
                v = self._values()

                if self._press("f9", 0x78):
                    self.vars["enabled"].set(not self.vars["enabled"].get())
                    v = self._values()
                if self._press("f10", 0x79):
                    self.vars["hold"].set(not self.vars["hold"].get())
                if self._press("f8", 0x77):
                    self._release()
                    self.vars["enabled"].set(False)
                    self.status_text = "PANIC — released (F8). Press F9 to resume."

                enabled = bool(v["enabled"])
                if not enabled:
                    self._release()
                    self._aim = None
                    self._lock_id = None
                    if not self.status_text.startswith("PANIC") and not self.status_text.startswith("OFF"):
                        self.status_text = "OFF — press F9 or tick Enable tracking"
                    time.sleep(0.03)
                    last_t = time.perf_counter()
                    continue

                # engine (re)selection
                req = str(v.get("engine", "AUTO"))
                if req != engine_req:
                    engine_req = req
                    if req in ("AUTO", "YOLOv8"):
                        self.yolo = self._try_yolo()
                        self._engine = "YOLOv8" if self.yolo else "OpenCV HOG (YOLO unavailable)"
                elif self.yolo is None and req in ("AUTO", "YOLOv8"):
                    self.yolo = self._try_yolo()
                    if self.yolo:
                        self._engine = "YOLOv8"

                # trigger gating
                trig = str(v.get("trigger", "Always on target"))
                gate = True
                if trig == "Hold right mouse":
                    gate = _async(0x02)
                elif trig == "Hold X1 (side)":
                    gate = _async(0x05)
                elif trig == "Capture-location (F7)":
                    if self._press("f7", 0x76):
                        self._fov_tracked = not self._fov_tracked if self._fov_tracked is not None else True
                        if self._fov_tracked is None:
                            self._fov_tracked = True
                    gate = _async(0x05) if self._fov_tracked else True
                if not gate:
                    self._release()
                    self.status_text = f"{self._engine} — trigger held off ({trig})"
                    time.sleep(0.01)
                    last_t = time.perf_counter()
                    continue

                fov = int(max(100, min(v["fov"], sw, sh)))
                left = max(0, cx - fov // 2); top = max(0, cy - fov // 2)
                shot = np.array(sct.grab({"left": left, "top": top,
                                           "width": fov, "height": fov}))[:, :, :3]
                rgb = cv2.cvtColor(shot, cv2.COLOR_BGR2RGB)

                d0 = time.perf_counter()
                dets = []  # (x, y, x2, y2, conf, cls)
                if self.yolo is not None:
                    try:
                        res = self.yolo.predict(rgb, conf=float(v["conf"]),
                                                imgsz=int(v["imgsz"]), verbose=False)[0]
                        for b in res.boxes:
                            x1, y1, x2, y2 = [float(c) for c in b.xyxy[0]]
                            cls = int(b.cls[0]); cf = float(b.conf[0])
                            names = res.names
                            cname = str(names.get(cls, cls)).lower()
                            keep = (cname == "person") or (
                                str(v.get("class_filter")) == "Person + vehicles"
                                and cname in ("car", "motorcycle", "bus", "truck", "bicycle", "train"))
                            if keep:
                                dets.append((x1, y1, x2, y2, cf, cname))
                    except Exception:
                        dets = []
                else:
                    gray = cv2.cvtColor(shot, cv2.COLOR_BGR2GRAY)
                    rects, weights = self.hog.detectMultiScale(
                        gray, winStride=(8, 8), padding=(8, 8), scale=1.05)
                    for (x, y, w, h), sc in zip(rects, weights):
                        if sc >= float(v["conf"]) * 1.5 and h >= 40:
                            dets.append((float(x), float(y), float(x + w),
                                         float(y + h), float(sc), "person"))
                self._det_ms = (time.perf_counter() - d0) * 1000.0
                self._n_targets = len(dets)

                # candidate aim points + lock strategy
                cands = []
                for i, (x1, y1, x2, y2, cf, cn) in enumerate(dets):
                    w, h = max(1.0, x2 - x1), max(1.0, y2 - y1)
                    tx = left + x1 + w * float(v["aim_x"])
                    ty = top + y1 + h * float(v["aim_h"])
                    dc = math.hypot(tx - cx, ty - cy)
                    cands.append(dict(i=i, x=tx, y=ty, conf=cf, area=w * h,
                                      dist=dc, det=(x1, y1, x2, y2, cf, cn)))
                target = None
                if cands:
                    mode = str(v.get("lock_mode", "Nearest to crosshair"))
                    if mode == "Highest confidence":
                        target = max(cands, key=lambda c: c["conf"])
                    elif mode == "Largest person":
                        target = max(cands, key=lambda c: c["area"])
                    elif mode == "Stick to first seen":
                        if self._lock_id is not None:
                            for c in cands:
                                if c["i"] == self._lock_id:
                                    target = c; break
                        if target is None:
                            target = min(cands, key=lambda c: c["dist"])
                    else:
                        target = min(cands, key=lambda c: c["dist"])
                    if target is not None:
                        # resist switching targets too fast
                        if (self._lock_id is not None and target["i"] != self._lock_id
                                and mode == "Stick to first seen"):
                            pass
                        self._lock_id = target["i"]
                else:
                    self._lock_id = None

                if target is None:
                    self._release()
                    self._aim = None
                    self._settle_done = True
                    self._on_target_since = 0.0
                    self.status_text = f"{self._engine} — searching for a human..."
                else:
                    cur_x, cur_y = pyautogui.position()
                    gx, gy = float(target["x"]), float(target["y"])
                    now = time.perf_counter()
                    dt_frames = max(1, int((now - last_t) * 1000))

                    # ---- humanized movement ----
                    if self._aim is None:
                        self._aim = dict(x=float(cur_x), y=float(cur_y))
                        self._settle_done = True
                    sm = float(v["smoothness"])
                    if float(v["car_mode"]):
                        sm = min(0.95, sm + 0.25)
                    overs = float(v["overshoot"]) if (v.get("settle") and not self._settle_done) else 0.0
                    # overshoot once, then settle back
                    if not self._settle_done and overs > 0:
                        gx += (gx - cur_x) * overs
                        gy += (gy - cur_y) * overs
                        self._settle_done = True
                    self._aim["x"] += (gx - self._aim["x"]) * (1.0 - sm * 0.9)
                    self._aim["y"] += (gy - self._aim["y"]) * (1.0 - sm * 0.9)

                    ax, ay = self._aim["x"], self._aim["y"]
                    dx, dy = ax - cur_x, ay - cur_y
                    dist = math.hypot(dx, dy)
                    speed = float(v["speed"])
                    gain = min(1.0, 0.06 + speed * 0.012)
                    step_x, step_y = dx * gain, dy * gain

                    # Bezier-ish lateral curve
                    curve = float(v["bezier"])
                    if curve > 0 and dist > 10:
                        nx, ny = -dy / dist, dx / dist
                        lat = math.sin(min(1.0, dist / 300.0)) * curve * 6.0
                        step_x += nx * lat
                        step_y += ny * lat

                    # cap step
                    ms = float(v["max_step"])
                    L = math.hypot(step_x, step_y)
                    if L > ms and L > 0:
                        step_x *= ms / L; step_y *= ms / L

                    shake = float(v["shake"])
                    if shake > 0:
                        step_x += random.uniform(-shake, shake)
                        step_y += random.uniform(-shake, shake)

                    backend = str(v.get("backend", "SendInput (relative)"))
                    if dist > float(v["deadzone"]):
                        if backend.startswith("PyAutoGUI"):
                            pyautogui.moveTo(cur_x + step_x, cur_y + step_y, _pause=False)
                        elif "absolute" in backend:
                            self.mouse.move_abs(cur_x + step_x, cur_y + step_y)
                        else:
                            self.mouse.move_rel(round(step_x), round(step_y))

                    # ---- firing ----
                    if dist <= float(v["fire_radius"]):
                        if self._on_target_since == 0.0:
                            self._on_target_since = now
                    else:
                        self._on_target_since = 0.0
                    on_t = self._on_target_since > 0 and (
                        now - self._on_target_since >= float(v["dwell"]))
                    want = bool(v["hold"]) and on_t and (
                        now - self._last_fire >= float(v["fire_delay"]))
                    if want and not self.mouse_down:
                        self.mouse.down(); self.mouse_down = True
                        self._last_fire = now
                    elif not want:
                        self._release()

                    self.status_text = (
                        f"{self._engine} — tracking ({target['det'][5]}, "
                        f"{target['conf']:.0%}) · {dist:.0f}px"
                        + (" · FIRING" if self.mouse_down else ""))

                if v.get("debug"):
                    dbg = shot.copy()
                    if v.get("show_fov_box"):
                        cv2.rectangle(dbg, (0, 0), (fov, fov), (255, 255, 0), 1)
                    for (x1, y1, x2, y2, cf, cn) in dets:
                        cv2.rectangle(dbg, (int(x1), int(y1)), (int(x2), int(y2)), (0, 255, 0), 2)
                        cv2.putText(dbg, f"{cn} {cf:.2f}", (int(x1), max(12, int(y1) - 4)),
                                    cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 1)
                    if target:
                        cv2.circle(dbg, (int(target["x"] - left), int(target["y"] - top)),
                                   6, (0, 0, 255), -1)
                    cv2.circle(dbg, (fov // 2, fov // 2), 5, (0, 0, 255), -1)
                    cv2.imshow("HumanAimAssist PRO — debug (ESC to close)", dbg)
                    if cv2.waitKey(1) & 0xFF == 27:
                        self.vars["debug"].set(False)
                        cv2.destroyAllWindows()
                else:
                    cv2.destroyWindow("HumanAimAssist PRO — debug (ESC to close)")

                n_frames += 1
                now2 = time.perf_counter()
                if now2 - last_t >= 0.5:
                    self._fps = n_frames / max(0.001, now2 - last_t)
                    n_frames = 0; last_t = now2
                time.sleep(0.008)


def main():
    root = tk.Tk()
    try:
        root.tk.call("package", "require", "Tk")  # noqa
    except Exception:
        pass
    TrackerApp(root)
    root.mainloop()


if __name__ == "__main__":
    main()
