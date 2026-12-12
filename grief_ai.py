"""
griefAI PRO v2 - advanced human-outline mouse tracker (Windows).

Detection engines:
  AUTO   - ultralytics YOLO (bundled custom model models/sunxds_0.8.0.pt by
           default; override with --model <path> or $GRIEFYOLO_MODEL) when
           installed; falls back to the built-in OpenCV HOG people detector.
           YOLO was developed by Ultralytics (AGPL-3.0). The HOG detector is
           part of OpenCV (Apache-2.0).
Movement: dt-correct exponential smoothing, per-acquisition Bezier curve,
           overshoot + settle, velocity prediction, randomized shake.
Input backends: humanized relative SendInput (default, games), absolute
           SendInput, or PyAutoGUI.

Architecture (single file so the PyInstaller build stays trivial):
  Settings/ProfileStore  - validated, clamped, atomically saved profiles
  YoloDetector/HogDetector - interchangeable detection engines (local coords)
  update_tracks          - persistent track IDs matched by IoU + distance
  MovementController     - pure, testable humanized movement math
  TrackerApp             - Tk UI (main thread) + capture/detect/track worker

Threading rule: Tk variables are only touched on the main thread. The
worker reads a lock-protected settings snapshot and posts actions back
through a queue (hotkey toggles, debug-window ESC, panic).

Profiles persist in %APPDATA%\\griefAI\\profiles.json (atomic writes).
Logs go to %APPDATA%\\griefAI\\griefAI.log.

Hotkeys:  F9 toggle tracking   F10 toggle hold-fire   F8 panic release
          F7 capture-location toggle (Capture-location trigger mode)
Emergency stop: slam the mouse into any screen corner, or press F8.

Build (Windows):  build_exe.bat  or  GitHub Actions workflow
.github/workflows/build-exe.yml (publishes a Release with the EXE).
"""

import json
import logging
import logging.handlers
import math
import os
import queue
import random
import sys
import threading
import time
from dataclasses import dataclass, field

VERSION = "2.0.0"

# --------------------------------------------------------------------------
# Optional imports: the pure logic (settings, tracks, movement) must stay
# importable and testable on machines without cv2/Tk/Windows.
# --------------------------------------------------------------------------
try:
    import tkinter as tk
    from tkinter import filedialog, messagebox, simpledialog, ttk
except Exception:  # pragma: no cover
    tk = None

try:
    import cv2
    import mss
    import numpy as np
    import pyautogui
except Exception as _IMPORT_ERROR:  # pragma: no cover
    cv2 = mss = np = pyautogui = None
    _IMPORT_ERROR = _IMPORT_ERROR  # type: ignore
else:
    _IMPORT_ERROR = None

import ctypes  # stdlib, always available; used for SendInput / DPI / fullscreen


# --------------------------------------------------------------------------
# Paths + logging
# --------------------------------------------------------------------------
def _app_data_dir():
    base = os.environ.get("APPDATA") or os.path.expanduser("~")
    d = os.path.join(base, "griefAI")
    try:
        os.makedirs(d, exist_ok=True)
    except Exception:
        pass
    return d


APP_DIR = _app_data_dir()
PROFILES_PATH = os.path.join(APP_DIR, "profiles.json")
_LAST_PATH = os.path.join(APP_DIR, "last_profile.txt")
_GEOM_PATH = os.path.join(APP_DIR, "window.txt")
_LOG_PATH = os.path.join(APP_DIR, "griefAI.log")


def _setup_logging():
    log = logging.getLogger("griefAI")
    log.setLevel(logging.INFO)
    if not log.handlers:
        try:
            handler = logging.handlers.RotatingFileHandler(
                _LOG_PATH, maxBytes=256 * 1024, backupCount=2, encoding="utf-8")
            handler.setFormatter(logging.Formatter(
                "%(asctime)s %(levelname)s %(threadName)s: %(message)s"))
            log.addHandler(handler)
        except Exception:
            log.addHandler(logging.NullHandler())
    return log


LOG = _setup_logging()


# --------------------------------------------------------------------------
# Settings: defaults, ranges, validation (pure functions, unit-tested)
# --------------------------------------------------------------------------
DEFAULTS = dict(
    enabled=True, hold=True, debug=False, engine="AUTO",
    backend="SendInput (relative)", trigger="Always on target",
    hotkey_mode="Always active", fov=700, conf=0.45, imgsz=416, iou=0.45,
    aim_h=0.30, aim_x=0.5, lock_mode="Nearest to crosshair",
    speed=14.0, smoothness=0.55, max_step=45.0,
    shake=2.0, bezier=0.35, overshoot=0.15, settle=True,
    deadzone=4.0, fire_radius=70.0, fire_delay=0.05, dwell=0.0,
    target_switch_ms=120.0, predict_ms=35.0, lost_grace_ms=120.0,
    target_fps=120, car_mode=False, class_filter="Person only",
    show_fov_box=True,
)

RANGES = {
    "fov": (120, 2400), "conf": (0.05, 0.95), "imgsz": (224, 1280),
    "iou": (0.05, 0.9), "aim_h": (0.0, 1.0), "aim_x": (0.0, 1.0),
    "speed": (0.5, 60.0), "smoothness": (0.0, 0.98), "max_step": (2.0, 250.0),
    "shake": (0.0, 25.0), "bezier": (0.0, 1.0), "overshoot": (0.0, 0.6),
    "deadzone": (0.0, 40.0), "fire_radius": (5.0, 400.0),
    "fire_delay": (0.0, 1.0), "dwell": (0.0, 1.5),
    "target_switch_ms": (0.0, 800.0), "predict_ms": (0.0, 250.0),
    "lost_grace_ms": (0.0, 600.0), "target_fps": (0, 300),  # 0 = no cap (∞)
}

INT_KEYS = {"fov", "imgsz", "target_fps"}

# Preset capture-rate caps offered next to the FPS slider. A target of 0 (or
# None in a hand-written profile) means "as fast as capture+detection allows".
FPS_PRESETS = (30, 60, 120, 144, 240, 0)


def fps_frame_budget(fps):
    """Seconds allowed per frame for a target FPS; None means uncapped.

    This is the single source of truth for the pacing sleep, so the value the
    user picks in the UI is exactly the value the worker loop waits on.
    """
    try:
        fps = float(fps)
    except (TypeError, ValueError):
        return None
    if not math.isfinite(fps) or fps <= 0:
        return None
    return 1.0 / min(fps, float(RANGES["target_fps"][1]))


def _fps_sleep(fps):
    """Seconds to sleep for this cap (0.03 s floor when uncapped/idle)."""
    budget = fps_frame_budget(fps)
    return budget if budget is not None else 0.03


ENUMS = {
    "engine": {"AUTO", "YOLOv8", "OpenCV HOG"},
    "backend": {"SendInput (relative)", "SendInput (absolute)", "PyAutoGUI"},
    "trigger": {"Always on target", "Hold right mouse", "Hold X1 (side)",
                "Capture-location (F7)"},
    "hotkey_mode": {"Always active", "Only in fullscreen apps"},
    "lock_mode": {"Nearest to crosshair", "Highest confidence",
                  "Largest person", "Stick to first seen"},
    "class_filter": {"Person only", "Person + vehicles"},
}

VEHICLE_CLASSES = ("car", "motorcycle", "bus", "truck", "bicycle", "train")


def snap32(n):
    """YOLO image sizes must be multiples of 32 (rounded up, never down)."""
    n = int(math.ceil(float(n) / 32.0)) * 32
    return max(224, min(1280, n))


def clamp_settings(values):
    """Merge `values` over DEFAULTS, coerce types, clamp to sane ranges.

    Unknown keys are dropped, bad enum values fall back to the default, and
    anything unparseable is ignored. Old profile files (missing newer keys)
    therefore upgrade transparently.
    """
    out = dict(DEFAULTS)
    if not isinstance(values, dict):
        return out
    for key, raw in values.items():
        if key not in out:
            continue
        default = DEFAULTS[key]
        try:
            if isinstance(default, bool):
                out[key] = bool(raw)
            elif isinstance(default, int):
                out[key] = int(round(float(raw)))
            elif isinstance(default, float):
                out[key] = float(raw)
            else:
                out[key] = str(raw)
        except Exception:
            continue
    for key, allowed in ENUMS.items():
        if out.get(key) not in allowed:
            out[key] = DEFAULTS[key]
    for key, (lo, hi) in RANGES.items():
        try:
            out[key] = max(lo, min(hi, float(out[key])))
        except Exception:
            out[key] = DEFAULTS[key]
    for key in INT_KEYS:
        out[key] = int(round(float(out[key])))
    out["imgsz"] = snap32(out["imgsz"])
    return out


def builtin_profiles():
    d = DEFAULTS
    return {
        "Default": dict(d),
        "Fast / Low Latency": {**d, "speed": 24.0, "imgsz": 320, "fov": 550,
                              "target_fps": 180, "shake": 0.0, "overshoot": 0.0,
                              "bezier": 0.0, "predict_ms": 15.0},
        "Smooth / Humanized": {**d, "speed": 9.0, "smoothness": 0.8,
                               "bezier": 0.6, "overshoot": 0.22, "dwell": 0.15,
                               "shake": 3.0},
        "Precision": {**d, "speed": 6.0, "smoothness": 0.7, "max_step": 22.0,
                      "shake": 0.0, "bezier": 0.05, "overshoot": 0.0,
                      "deadzone": 2.0, "conf": 0.55},
        "Vehicle / Car": {**d, "car_mode": True, "class_filter": "Person + vehicles",
                          "speed": 10.0, "smoothness": 0.75, "predict_ms": 80.0,
                          "lost_grace_ms": 200.0},
    }


class ProfileStore:
    """Loads/saves profiles.json atomically; migrates old files."""

    def __init__(self, path=PROFILES_PATH, last_path=_LAST_PATH):
        self.path = path
        self.last_path = last_path
        self.profiles = builtin_profiles()
        self.last_name = "Default"
        self._load()

    def _load(self):
        try:
            if os.path.exists(self.path):
                with open(self.path, encoding="utf-8") as fh:
                    data = json.load(fh)
                if isinstance(data, dict):
                    for name, vals in data.items():
                        if isinstance(vals, dict):
                            self.profiles[str(name)] = clamp_settings(vals)
        except Exception:
            LOG.exception("Failed to load profiles.json; using built-ins")
        try:
            if os.path.exists(self.last_path):
                with open(self.last_path, encoding="utf-8") as fh:
                    name = fh.read().strip()
                if name in self.profiles:
                    self.last_name = name
        except Exception:
            pass

    def defaults_for_last(self):
        return clamp_settings(self.profiles.get(self.last_name, DEFAULTS))

    def save(self, profiles, last_name):
        self.profiles = {str(k): clamp_settings(v) for k, v in profiles.items()}
        if "Default" not in self.profiles:
            self.profiles["Default"] = dict(DEFAULTS)
        self.last_name = last_name if last_name in self.profiles else "Default"
        tmp = self.path + ".tmp"
        try:
            with open(tmp, "w", encoding="utf-8") as fh:
                json.dump(self.profiles, fh, indent=2)
            os.replace(tmp, self.path)
            with open(self.last_path, "w", encoding="utf-8") as fh:
                fh.write(self.last_name)
        except Exception:
            LOG.exception("Failed to save profiles.json")


# --------------------------------------------------------------------------
# Detections + persistent tracks (pure logic)
# --------------------------------------------------------------------------
@dataclass
class Detection:
    x1: float; y1: float; x2: float; y2: float
    conf: float = 0.0
    cls: str = "person"

    @property
    def w(self):
        return max(1.0, self.x2 - self.x1)

    @property
    def h(self):
        return max(1.0, self.y2 - self.y1)

    @property
    def area(self):
        return self.w * self.h


def iou(a, b):
    ix1, iy1 = max(a.x1, b.x1), max(a.y1, b.y1)
    ix2, iy2 = min(a.x2, b.x2), min(a.y2, b.y2)
    iw, ih = max(0.0, ix2 - ix1), max(0.0, iy2 - iy1)
    inter = iw * ih
    union = a.area + b.area - inter
    return inter / union if union > 0 else 0.0


@dataclass
class Track:
    tid: int
    det: Detection
    aim_x: float
    aim_y: float
    vx: float = 0.0
    vy: float = 0.0
    last_seen: float = 0.0
    fresh: bool = True

    @property
    def conf(self):
        return self.det.conf

    @property
    def area(self):
        return self.det.area

    def dist_to(self, cx, cy):
        return math.hypot(self.aim_x - cx, self.aim_y - cy)


_next_track_id = [1]


def _new_track_id():
    _next_track_id[0] += 1
    return _next_track_id[0]


def update_tracks(tracks, dets, now, aim_x_frac, aim_y_frac, grace_s):
    """Match detections to tracks by IoU/distance; keep IDs stable.

    `dets` are in SCREEN coordinates. Returns the surviving track list
    (tracks unseen forer grace_s are pruned; matched ones are fresh).
    """
    aims = [(d.x1 + d.w * aim_x_frac, d.y1 + d.h * aim_y_frac) for d in dets]

    pairs = []  # (score, track_index, det_index)
    for ti, tr in enumerate(tracks):
        for di, det in enumerate(dets):
            overlap = iou(tr.det, det)
            dist = math.hypot(aims[di][0] - tr.aim_x, aims[di][1] - tr.aim_y)
            if overlap > 0.03 or dist < 90.0:
                pairs.append((overlap * 2.0 - dist / 500.0, ti, di))
    pairs.sort(key=lambda p: -p[0])

    used_tracks, used_dets = set(), set()
    assignments = {}
    for _score, ti, di in pairs:
        if ti in used_tracks or di in used_dets:
            continue
        used_tracks.add(ti)
        used_dets.add(di)
        assignments[ti] = di

    survivors = []
    for ti, tr in enumerate(tracks):
        if ti in assignments:
            di = assignments[ti]
            det = dets[di]
            ax, ay = aims[di]
            dt = now - tr.last_seen
            if 0.001 < dt < 0.5:
                vx = (ax - tr.aim_x) / dt
                vy = (ay - tr.aim_y) / dt
                mag = math.hypot(vx, vy)
                if mag > 2500.0:
                    vx *= 2500.0 / mag
                    vy *= 2500.0 / mag
                tr.vx = 0.65 * tr.vx + 0.35 * vx
                tr.vy = 0.65 * tr.vy + 0.35 * vy
            tr.det = det
            tr.aim_x, tr.aim_y = ax, ay
            tr.last_seen = now
            tr.fresh = True
            survivors.append(tr)
        elif now - tr.last_seen <= grace_s:
            tr.fresh = False
            survivors.append(tr)
        # else: pruned

    for di, det in enumerate(dets):
        if di not in used_dets:
            ax, ay = aims[di]
            survivors.append(Track(tid=_new_track_id(), det=det,
                                   aim_x=ax, aim_y=ay, last_seen=now, fresh=True))
    return survivors


def choose_track(tracks, cx, cy, mode, locked_id):
    """Pick a target track by strategy (switch hysteresis applied by caller)."""
    if not tracks:
        return None
    if mode == "Stick to first seen" and locked_id is not None:
        for tr in tracks:
            if tr.tid == locked_id:
                return tr
    if mode == "Highest confidence":
        return max(tracks, key=lambda t: (t.conf, -t.dist_to(cx, cy)))
    if mode == "Largest person":
        return max(tracks, key=lambda t: (t.area, -t.dist_to(cx, cy)))
    return min(tracks, key=lambda t: t.dist_to(cx, cy))


# --------------------------------------------------------------------------
# Humanized movement (pure math; dt-correct so feel is FPS-independent)
# --------------------------------------------------------------------------
class MovementController:
    def __init__(self):
        self.reset()

    def reset(self):
        self.smoothed = None   # [x, y] smoothed aim point
        self.start = None      # cursor pos when this acquisition began
        self.track_id = None
        self.curve_mag = 0.0   # signed lateral curve for this acquisition
        self.overshoot_active = False

    def _begin(self, track_id, cur_x, cur_y):
        self.track_id = track_id
        self.smoothed = [float(cur_x), float(cur_y)]
        self.start = (float(cur_x), float(cur_y))
        self.curve_mag = random.choice([-1.0, 1.0]) * random.uniform(0.5, 1.3)
        self.overshoot_active = True

    def step(self, cur_x, cur_y, goal_x, goal_y, track_id, dt, st):
        """Return (step_x, step_y, dist_to_goal) for this frame."""
        dt = max(0.001, min(0.05, float(dt)))
        if self.smoothed is None or self.track_id != track_id:
            self._begin(track_id, cur_x, cur_y)

        # Overshoot: aim past the goal along the approach vector until close,
        # then settle back onto the true goal (once per acquisition).
        eff_x, eff_y = float(goal_x), float(goal_y)
        overs = float(st.get("overshoot", 0.0))
        if self.overshoot_active and st.get("settle") and overs > 0:
            if math.hypot(goal_x - cur_x, goal_y - cur_y) < 14.0:
                self.overshoot_active = False
            else:
                eff_x = goal_x + (goal_x - self.start[0]) * overs
                eff_y = goal_y + (goal_y - self.start[1]) * overs

        # Exponential smoothing (frame-rate independent).
        sm = float(st.get("smoothness", 0.55))
        rate = 2.5 + (1.0 - sm) * 22.0
        if st.get("car_mode"):
            rate *= 0.55
        alpha = 1.0 - math.exp(-rate * dt)
        self.smoothed[0] += (eff_x - self.smoothed[0]) * alpha
        self.smoothed[1] += (eff_y - self.smoothed[1]) * alpha

        dist_goal = math.hypot(goal_x - cur_x, goal_y - cur_y)
        if dist_goal <= float(st.get("deadzone", 0.0)):
            return 0.0, 0.0, dist_goal

        vec_x = self.smoothed[0] - cur_x
        vec_y = self.smoothed[1] - cur_y
        response = 1.2 + float(st.get("speed", 14.0)) * 0.55
        move_alpha = 1.0 - math.exp(-response * dt)
        step_x, step_y = vec_x * move_alpha, vec_y * move_alpha

        # Fixed-sign lateral Bezier-ish curve per acquisition (shrinks near
        # the goal, so it bends the path instead of oscillating).
        curve = float(st.get("bezier", 0.0))
        if curve > 0 and dist_goal > 12.0:
            nx, ny = -(goal_y - cur_y) / dist_goal, (goal_x - cur_x) / dist_goal
            lat = self.curve_mag * curve * 14.0 * min(1.0, dist_goal / 250.0) * move_alpha
            step_x += nx * lat
            step_y += ny * lat

        # Cap step; max_step is defined at 60 FPS, scaled by real dt.
        cap = float(st.get("max_step", 45.0)) * max(0.2, min(3.0, dt * 60.0))
        length = math.hypot(step_x, step_y)
        if length > cap and length > 0:
            step_x *= cap / length
            step_y *= cap / length

        shake = float(st.get("shake", 0.0))
        if shake > 0:
            near = 0.3 + 0.7 * min(1.0, dist_goal / 120.0)
            step_x += random.gauss(0.0, shake * 0.5) * near
            step_y += random.gauss(0.0, shake * 0.5) * near

        return step_x, step_y, dist_goal


# --------------------------------------------------------------------------
# Mouse input (SendInput with the ctypes bug fixed / tested structure)
# --------------------------------------------------------------------------
class MouseInput:
    """Windows SendInput (relative/absolute) or PyAutoGUI fallback."""

    MOUSEEVENTF_MOVE = 0x0001
    MOUSEEVENTF_ABSOLUTE = 0x8000
    MOUSEEVENTF_LEFTDOWN = 0x0002
    MOUSEEVENTF_LEFTUP = 0x0004

    def __init__(self):
        self.ok = False
        self._user32 = None
        self._INPUT = None
        try:
            class MOUSEINPUT(ctypes.Structure):
                _fields_ = [("dx", ctypes.c_long), ("dy", ctypes.c_long),
                            ("mouseData", ctypes.c_ulong),
                            ("dwFlags", ctypes.c_ulong),
                            ("time", ctypes.c_ulong),
                            ("dwExtraInfo", ctypes.c_void_p)]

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
            self.ok = False
            if pyautogui is not None:
                pyautogui.FAILSAFE = True

    def _send(self, dx, dy, flags):
        inp = self._INPUT()
        inp.type = 0
        inp.mi.dx, inp.mi.dy = int(dx), int(dy)
        inp.mi.mouseData = 0
        inp.mi.dwFlags = flags
        inp.mi.time = 0
        inp.mi.dwExtraInfo = None
        return self._user32.SendInput(1, ctypes.byref(inp),
                                      ctypes.sizeof(self._INPUT))

    def position(self):
        if pyautogui is not None:
            try:
                p = pyautogui.position()
                return int(p.x), int(p.y)
            except Exception:
                pass
        return 0, 0

    def move_rel(self, dx, dy):
        if self.ok:
            self._send(dx, dy, self.MOUSEEVENTF_MOVE)
        elif pyautogui is not None:
            x, y = self.position()
            pyautogui.moveTo(x + dx, y + dy, _pause=False)

    def move_abs(self, x, y):
        if self.ok:
            sw, sh = self.size()
            self._send(int(x) * 65535 // max(1, sw - 1),
                       int(y) * 65535 // max(1, sh - 1),
                       self.MOUSEEVENTF_MOVE | self.MOUSEEVENTF_ABSOLUTE)
        elif pyautogui is not None:
            pyautogui.moveTo(x, y, _pause=False)

    def size(self):
        if pyautogui is not None:
            try:
                s = pyautogui.size()
                return int(s.width), int(s.height)
            except Exception:
                pass
        return 1920, 1080

    def down(self):
        if self.ok:
            self._send(0, 0, self.MOUSEEVENTF_LEFTDOWN)
        elif pyautogui is not None:
            pyautogui.mouseDown(button="left")

    def up(self):
        if self.ok:
            self._send(0, 0, self.MOUSEEVENTF_LEFTUP)
        elif pyautogui is not None:
            pyautogui.mouseUp(button="left")


def _async(vk):
    try:
        return bool(ctypes.windll.user32.GetAsyncKeyState(vk) & 0x8000)
    except Exception:
        return False


def _foreground_is_fullscreen(mon):
    """True if the foreground window covers the monitor (approx. fullscreen)."""
    try:
        user32 = ctypes.windll.user32
        hwnd = user32.GetForegroundWindow()
        if not hwnd:
            return False
        rect = ctypes.create_string_buffer(16)
        if not user32.GetWindowRect(hwnd, rect):
            return False
        left, top, right, bottom = ctypes.cast(
            rect, ctypes.POINTER(ctypes.c_long * 4)).contents
        mw = int(mon.get("width", 0))
        mh = int(mon.get("height", 0))
        return (right - left >= mw - 4 and bottom - top >= mh - 4
                and abs(left - int(mon.get("left", 0))) <= 4
                and abs(top - int(mon.get("top", 0))) <= 4)
    except Exception:
        return True  # fail open: never silently disable tracking on API errors


def choose_monitor(monitors, x, y):
    """Monitor containing (x, y), else the largest, else primary."""
    if not monitors:
        return {"left": 0, "top": 0, "width": 1920, "height": 1080}
    pool = monitors[1:] or monitors[:1]
    for mon in pool:
        if (mon["left"] <= x < mon["left"] + mon["width"]
                and mon["top"] <= y < mon["top"] + mon["height"]):
            return mon
    return max(pool, key=lambda m: m["width"] * m["height"])


def _resource_path(name):
    """Find a bundled/data file next to the script, in models/, or in the EXE."""
    candidates = []
    meipass = getattr(sys, "_MEIPASS", None)
    if meipass:
        candidates.append(os.path.join(meipass, name))
        candidates.append(os.path.join(meipass, "models", name))
    here = os.path.dirname(os.path.abspath(__file__))
    candidates.append(os.path.join(here, name))
    candidates.append(os.path.join(here, "models", name))
    candidates.append(os.path.join(os.getcwd(), name))
    for path in candidates:
        if os.path.exists(path):
            return path
    return name


# Default weights: the project-bundled custom model (models/sunxds_0.8.0.pt),
# with the stock yolov8n.pt as an auto-downloaded fallback.
DEFAULT_MODEL = "sunxds_0.8.0.pt"
FALLBACK_MODEL = "yolov8n.pt"


def resolve_model_path(requested=None):
    """Resolve the weights to load, in priority order.

    1. an existing file for an explicit request (--model / env / ctor arg)
    2. the bundled custom model (models/sunxds_0.8.0.pt, or at the EXE root)
    3. the stock yolov8n.pt name (ultralytics auto-downloads it)
    A requested path that contains a separator and doesn't exist is returned
    unchanged so the load error names exactly what was asked for.
    """
    if requested:
        found = _resource_path(str(requested))
        if found != str(requested) or os.path.exists(found):
            return found
        if os.path.sep in str(requested) or ":" in str(requested):
            return str(requested)
    bundled = _resource_path(DEFAULT_MODEL)
    if os.path.exists(bundled):
        return bundled
    if requested:
        return str(requested)
    return _resource_path(FALLBACK_MODEL)


def _initial_model_name(argv=None):
    """Model selection for the app: --model <path> > $GRIEFYOLO_MODEL > bundled."""
    args = list(sys.argv[1:] if argv is None else argv)
    for i, arg in enumerate(args):
        if arg == "--model" and i + 1 < len(args):
            return args[i + 1]
        if arg.startswith("--model="):
            return arg.split("=", 1)[1]
    env = os.environ.get("GRIEFYOLO_MODEL", "").strip()
    return env or DEFAULT_MODEL


# --------------------------------------------------------------------------
# Detectors (local capture coordinates -> Detection list)
# --------------------------------------------------------------------------
class HogDetector:
    def __init__(self):
        self.hog = None
        if cv2 is not None:
            self.hog = cv2.HOGDescriptor()
            self.hog.setSVMDetector(cv2.HOGDescriptor_getDefaultPeopleDetector())

    def detect(self, shot_bgr, conf):
        if self.hog is None or cv2 is None:
            return []
        h_img, w_img = shot_bgr.shape[:2]
        scale = 0.5 if max(w_img, h_img) > 900 else 1.0
        img = cv2.resize(shot_bgr, None, fx=scale, fy=scale) if scale < 1.0 else shot_bgr
        gray = cv2.cvtColor(img, cv2.COLOR_BGR2GRAY)
        stride = (6, 6) if max(w_img, h_img) <= 800 else (8, 8)
        rects, weights = self.hog.detectMultiScale(
            gray, winStride=stride, padding=(8, 8), scale=1.05)
        dets = []
        threshold = float(conf) * 1.5
        for (x, y, w, h), sc in zip(rects, weights):
            if sc >= threshold and h / scale >= 35:
                dets.append(Detection(x / scale, y / scale,
                                      (x + w) / scale, (y + h) / scale,
                                      float(min(1.0, max(0.0, sc))), "person"))
        return dets


class YoloDetector:
    """Lazy YOLO loader with backoff (never retries every frame).

    Loads the bundled custom model (sunxds_0.8.0.pt) by default. Because a
    fine-tuned model's class names need not include COCO's "person", unknown
    or person-like names fall back to using every class the model knows —
    _wanted_classes() documents the matching rules.
    """

    PERSON_ALIASES = {"person", "people", "human", "man", "woman", "player",
                      "enemy", "target", "character", "soldier"}

    def __init__(self, model_name=None):
        # None -> bundled default (or --model / $GRIEFYOLO_MODEL at app level)
        self.model_name = model_name or DEFAULT_MODEL
        self.model = None
        self.names = {}
        self.last_try = 0.0
        self.last_error = ""
        self.retry_s = 15.0
        self.loaded_path = ""

    def ensure(self, now=None):
        now = time.perf_counter() if now is None else now
        if self.model is not None:
            return True
        if now - self.last_try < self.retry_s:
            return False
        self.last_try = now
        path = resolve_model_path(self.model_name)
        try:
            from ultralytics import YOLO
            self.model = YOLO(path)
            self.names = dict(self.model.names or {})
            self.loaded_path = path
            self.last_error = ""
            LOG.info("YOLO model loaded (%s) classes=%s", path, self.names)
            return True
        except Exception as exc:
            self.last_error = str(exc)
            LOG.warning("YOLO unavailable (%s); will retry in %.0fs", exc, self.retry_s)
            return False

    def _wanted_classes(self, class_filter):
        """Class ids to keep, reconciling the filter with this model's names.

        stock yolov8n (COCO): "person" (+ vehicles when asked). Custom models
        often rename the target class (player/enemy/human...) or ship a single
        class, so:
          * any name in PERSON_ALIASES counts as a person;
          * vehicles are added only when the filter asks for them;
          * if nothing matches, keep every class the model knows — a custom
            single-purpose detector's classes are by definition its targets.
        Names unknown (empty dict) assumed COCO ids, as before.
        """
        want_vehicles = class_filter == "Person + vehicles"
        # A full COCO label set (>=20 names) is the stock model; a small label
        # set is custom-trained, where "bicycle"/"train" etc. may not mean
        # vehicles at all. Only trust vehicle names on a COCO-sized model.
        is_coco_sized = len(self.names) >= 20
        wanted = set()
        for cid, name in self.names.items():
            lname = str(name).lower().strip()
            if lname in self.PERSON_ALIASES:
                wanted.add(int(cid))
            elif want_vehicles and is_coco_sized and lname in VEHICLE_CLASSES:
                wanted.add(int(cid))
        if wanted:
            return sorted(wanted)
        if self.names:  # custom model, no known labels: trust all its classes
            return sorted(int(cid) for cid in self.names)
        # names unknown: COCO ids (person=0, vehicles below)
        return [0] if not want_vehicles else [0, 1, 2, 3, 5, 6, 7]

    def detect(self, rgb, st, now=None):
        """Return detections, or None when YOLO is unavailable (use fallback)."""
        if not self.ensure(now):
            return None
        try:
            res = self.model.predict(
                rgb, conf=float(st["conf"]), iou=float(st["iou"]),
                imgsz=snap32(st["imgsz"]),
                classes=self._wanted_classes(st.get("class_filter")),
                verbose=False)[0]
            dets = []
            for b in res.boxes:
                xyxy = [float(c) for c in b.xyxy[0].tolist()]
                cls_id = int(b.cls[0])
                dets.append(Detection(xyxy[0], xyxy[1], xyxy[2], xyxy[3],
                                      float(b.conf[0]),
                                      str(self.names.get(cls_id, cls_id)).lower()))
            return dets
        except Exception as exc:
            LOG.exception("YOLO predict failed; unloading model")
            self.last_error = str(exc)
            self.model = None
            self.last_try = time.perf_counter()
            return None


# --------------------------------------------------------------------------
# Tk application
# --------------------------------------------------------------------------
class TrackerApp:
    """Tabbed dark UI over a detection + humanized-movement engine (v2)."""

    BG = "#14161c"; PANEL = "#1b1e26"; CARD = "#222634"; FG = "#e8eaf0"
    MUTED = "#9aa3b2"; ACCENT = "#4c8dff"; GREEN = "#2ecc71"; RED = "#e74c3c"
    AMBER = "#f5a623"
    DEBUG_TITLE = "griefAI PRO — debug (ESC to close)"

    def __init__(self, root):
        self.root = root
        self.running = True
        self.mouse_down = False
        self.status_text = "Starting detector..."
        self._fps = 0.0
        self._fps_target_label = "120"  # set from settings; avoids "0 FPS"
        self._det_ms = 0.0
        self._cap_ms = 0.0
        self._n_targets = 0
        self._lock_label = "-"
        self._engine_label = "-"
        self._actions = queue.SimpleQueue()   # worker -> UI toggles
        self._settings_lock = threading.Lock()
        self._snapshot = dict(DEFAULTS)
        self._autosave_after = None
        self.mouse = MouseInput()

        self.store = ProfileStore()
        self.profiles = self.store.profiles
        self._profile_name = self.store.last_name
        self.defaults = self.store.defaults_for_last()

        self.vars = {}
        self._make_vars(self.defaults)
        self._refresh_snapshot()

        self._style()
        self._build_gui()
        self._restore_geometry()

        self.worker = threading.Thread(target=self._loop, daemon=True,
                                       name="tracker-worker")
        self.worker.start()
        self.root.after(150, self._poll_ui)
        self.root.protocol("WM_DELETE_WINDOW", self._close)

    # ---- thread-safe settings snapshot ---------------------------------
    def _make_vars(self, values):
        self.vars = {}
        for k, v in values.items():
            if isinstance(v, bool):
                var = tk.BooleanVar(value=v)
            elif isinstance(v, int):
                var = tk.IntVar(value=v)
            elif isinstance(v, float):
                var = tk.DoubleVar(value=v)
            else:
                var = tk.StringVar(value=v)
            var.trace_add("write", lambda *_a: self._on_var_change())
            self.vars[k] = var

    def _values(self):
        out = {}
        for k, var in self.vars.items():
            try:
                out[k] = var.get()
            except Exception:
                out[k] = self.defaults.get(k, DEFAULTS.get(k))
        return clamp_settings(out)

    def _refresh_snapshot(self):
        snap = self._values()
        with self._settings_lock:
            self._snapshot = snap

    def _get_settings(self):
        with self._settings_lock:
            return dict(self._snapshot)

    def _on_var_change(self):
        try:
            self._refresh_snapshot()
            self._schedule_autosave()
        except Exception:
            pass

    def _schedule_autosave(self):
        if not hasattr(self, "root") or self.root is None:
            return
        if self._autosave_after is not None:
            try:
                self.root.after_cancel(self._autosave_after)
            except Exception:
                pass
        self._autosave_after = self.root.after(1200, self._autosave_now)

    def _autosave_now(self):
        self._autosave_after = None
        if self.running:
            self._save_profiles()

    # ---- theming ---------------------------------------------------------
    def _style(self):
        self.root.title(f"griefAI PRO v{VERSION}")
        self.root.configure(bg=self.BG)
        self.root.minsize(560, 600)
        st = ttk.Style()
        try:
            st.theme_use("clam")
        except Exception:
            pass
        st.configure(".", background=self.BG, foreground=self.FG,
                     fieldbackground=self.PANEL, font=("Segoe UI", 10))
        st.configure("TNotebook", background=self.BG, borderwidth=0)
        st.configure("TNotebook.Tab", background=self.PANEL,
                     foreground=self.MUTED, padding=(14, 7),
                     font=("Segoe UI", 10, "bold"))
        st.map("TNotebook.Tab", background=[("selected", self.ACCENT)],
               foreground=[("selected", "white")])
        st.configure("TFrame", background=self.BG)
        st.configure("Card.TFrame", background=self.CARD)
        st.configure("TLabel", background=self.BG, foreground=self.FG)
        st.configure("Card.TLabel", background=self.CARD, foreground=self.FG)
        st.configure("Muted.TLabel", background=self.BG, foreground=self.MUTED)
        st.configure("TCheckbutton", background=self.BG, foreground=self.FG)
        st.configure("Card.TCheckbutton", background=self.CARD, foreground=self.FG)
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

    # ---- GUI helpers ------------------------------------------------------
    def _section(self, parent, title):
        fr = ttk.Frame(parent, style="Card.TFrame")
        fr.pack(fill="x", padx=10, pady=6)
        ttk.Label(fr, text=title, style="Card.TLabel",
                  font=("Segoe UI", 10, "bold")).pack(anchor="w", padx=10, pady=(8, 2))
        return fr

    def _slider(self, parent, label, key, lo, hi, fmt="{:.2f}"):
        row = ttk.Frame(parent, style="Card.TFrame")
        row.pack(fill="x", padx=10, pady=1)
        ttk.Label(row, text=label, width=30, style="Card.TLabel").pack(side="left")
        var = self.vars[key]
        ttk.Scale(row, from_=lo, to=hi, variable=var, orient="horizontal",
                  length=210).pack(side="left", fill="x", expand=True)
        val = ttk.Label(row, width=7, style="Card.TLabel")
        val.pack(side="left")

        def upd(*_):
            try:
                val.config(text=fmt.format(var.get()))
            except Exception:
                pass
        var.trace_add("write", upd)
        upd()

    def _check(self, parent, label, key):
        ttk.Checkbutton(parent, text=label, variable=self.vars[key],
                        style="Card.TCheckbutton").pack(anchor="w", padx=10, pady=2)

    def _fps_control(self, parent):
        """Target-FPS slider + presets + no-cap toggle (single var: target_fps).

        The slider spans the same range validation allows (15-300); the
        separate 'No cap' checkbox stores 0, which the worker treats as
        uncapped. Presets cover the values people actually pick. Changes land
        in the lock-protected snapshot via the var trace, so the worker picks
        the new rate up on its very next frame with no restart.
        """
        row = ttk.Frame(parent, style="Card.TFrame")
        row.pack(fill="x", padx=10, pady=1)
        ttk.Label(row, text="Target FPS (capture cap)", width=30,
                  style="Card.TLabel").pack(side="left")
        var = self.vars["target_fps"]
        ttk.Scale(row, from_=15, to=300, variable=var, orient="horizontal",
                  length=210).pack(side="left", fill="x", expand=True)
        val = ttk.Label(row, width=7, style="Card.TLabel")
        val.pack(side="left")

        def upd(*_):
            try:
                n = int(round(float(var.get())))
                val.config(text="No cap" if n <= 0 else f"{n}")
            except Exception:
                pass
        var.trace_add("write", upd)
        upd()

        row2 = ttk.Frame(parent, style="Card.TFrame")
        row2.pack(fill="x", padx=10, pady=(0, 2))
        ttk.Label(row2, text="", width=30, style="Card.TLabel").pack(side="left")
        for fps in FPS_PRESETS:
            label = "No cap" if fps == 0 else str(fps)
            ttk.Button(row2, text=label, width=6,
                       command=lambda f=fps: var.set(f)).pack(side="left", padx=2)
        ttk.Label(row2, text="live FPS shown in the header; "
                             "lower = less CPU, higher = lower latency",
                  style="Card.TLabel").pack(side="left", padx=4)

    def _combo(self, parent, label, key, options):
        row = ttk.Frame(parent, style="Card.TFrame")
        row.pack(fill="x", padx=10, pady=2)
        ttk.Label(row, text=label, width=30, style="Card.TLabel").pack(side="left")
        cb = ttk.Combobox(row, textvariable=self.vars[key], values=list(options),
                          state="readonly", width=26)
        cb.pack(side="left")
        return cb

    def _scrollable_tab(self, nb, text):
        tab = ttk.Frame(nb)
        nb.add(tab, text=text)
        canvas = tk.Canvas(tab, bg=self.BG, highlightthickness=0)
        vsb = ttk.Scrollbar(tab, orient="vertical", command=canvas.yview)
        canvas.configure(yscrollcommand=vsb.set)
        vsb.pack(side="right", fill="y")
        canvas.pack(side="left", fill="both", expand=True)
        inner = ttk.Frame(canvas)
        window = canvas.create_window((0, 0), window=inner, anchor="nw")
        inner.bind("<Configure>",
                   lambda _e: canvas.configure(scrollregion=canvas.bbox("all")))
        canvas.bind("<Configure>",
                    lambda e: canvas.itemconfig(window, width=e.width))

        def on_wheel(event):
            delta = -1 if event.delta < 0 else 1
            canvas.yview_scroll(delta * 3, "units")
        canvas.bind_all("<MouseWheel>", on_wheel)
        return inner

    def _build_gui(self):
        head = ttk.Frame(self.root)
        head.pack(fill="x", padx=12, pady=(10, 2))
        ttk.Label(head, text="◉ griefAI PRO", style="Title.TLabel").pack(anchor="w")
        ttk.Label(head, text="Human-outline tracker  •  YOLO + OpenCV  •  humanized mouse",
                  style="Sub.TLabel").pack(anchor="w")

        master = ttk.Frame(self.root)
        master.pack(fill="x", padx=12, pady=6)
        self.btn_enabled = tk.Button(master, text="Tracking: ON", width=18,
                                     relief="flat", font=("Segoe UI", 10, "bold"),
                                     command=self._toggle_enabled_btn)
        self.btn_enabled.pack(side="left", padx=(0, 6))
        self.btn_hold = tk.Button(master, text="Hold-fire: ON", width=18,
                                  relief="flat", font=("Segoe UI", 10, "bold"),
                                  command=self._toggle_hold_btn)
        self.btn_hold.pack(side="left", padx=6)
        tk.Button(master, text="PANIC (F8)", width=14, relief="flat",
                  bg=self.RED, fg="white", font=("Segoe UI", 10, "bold"),
                  command=self._panic_btn).pack(side="left", padx=6)

        self.status_label = ttk.Label(self.root, text=self.status_text,
                                      foreground=self.ACCENT,
                                      font=("Segoe UI", 10, "bold"))
        self.status_label.pack(anchor="w", padx=12, pady=2)
        self.stats_label = ttk.Label(self.root, text="", style="Muted.TLabel")
        self.stats_label.pack(anchor="w", padx=12)

        nb = ttk.Notebook(self.root)
        nb.pack(fill="both", expand=True, padx=8, pady=8)

        tab_main = self._scrollable_tab(nb, "Tracking")
        tab_adv = self._scrollable_tab(nb, "Advanced")
        tab_prof = self._scrollable_tab(nb, "Profiles")
        tab_about = self._scrollable_tab(nb, "About")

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
                    ["Always on target", "Hold right mouse", "Hold X1 (side)",
                     "Capture-location (F7)"])
        self._combo(s, "Hotkey mode", "hotkey_mode",
                    ["Always active", "Only in fullscreen apps"])
        ttk.Label(s, text="Capture-location: press F7 to arm tracking at the "
                          "current spot; X1 also works while armed.",
                  style="Card.TLabel").pack(anchor="w", padx=10, pady=(0, 6))

        s = self._section(tab_main, "Aim")
        self._slider(s, "Aim height (0=top · 1=feet)", "aim_h", 0.05, 0.95, "{:.2f}")
        self._slider(s, "Aim horizontal (0=left · 1=right)", "aim_x", 0.1, 0.9, "{:.2f}")
        self._slider(s, "Confidence", "conf", 0.05, 0.95, "{:.2f}")
        self._slider(s, "YOLO image size (snapped x32)", "imgsz", 320, 960, "{:.0f}")
        self._slider(s, "YOLO NMS IoU", "iou", 0.1, 0.85, "{:.2f}")
        self._slider(s, "FOV search size (px)", "fov", 200, 1600, "{:.0f}")
        self._check(s, "Draw FOV box (debug)", "show_fov_box")
        self._fps_control(s)

        # Advanced tab
        s = self._section(tab_adv, "Movement")
        self._slider(s, "Speed", "speed", 1.0, 40.0, "{:.0f}")
        self._slider(s, "Smoothing", "smoothness", 0.0, 0.95, "{:.2f}")
        self._slider(s, "Max step per frame @60fps (px)", "max_step", 5.0, 120.0, "{:.0f}")
        self._slider(s, "Shake / jitter (px)", "shake", 0.0, 20.0, "{:.1f}")
        self._slider(s, "Curve (Bezier amount)", "bezier", 0.0, 1.0, "{:.2f}")
        self._slider(s, "Overshoot", "overshoot", 0.0, 0.5, "{:.2f}")
        self._slider(s, "Velocity prediction (ms)", "predict_ms", 0.0, 200.0, "{:.0f}")
        self._check(s, "Settle after overshoot", "settle")
        self._check(s, "Car mode (smoother vehicle following)", "car_mode")

        s = self._section(tab_adv, "Firing / Locking")
        self._slider(s, "Deadzone (px)", "deadzone", 0.0, 20.0, "{:.0f}")
        self._slider(s, "Fire radius (px)", "fire_radius", 10.0, 300.0, "{:.0f}")
        self._slider(s, "Delay before firing (s)", "fire_delay", 0.0, 0.5, "{:.2f}")
        self._slider(s, "Dwell before firing (s)", "dwell", 0.0, 1.0, "{:.2f}")
        self._slider(s, "Target-switch delay (ms)", "target_switch_ms", 0.0, 500.0, "{:.0f}")
        self._slider(s, "Lost-target grace (ms)", "lost_grace_ms", 0.0, 500.0, "{:.0f}")
        self._combo(s, "Lock strategy", "lock_mode",
                    ["Nearest to crosshair", "Highest confidence",
                     "Largest person", "Stick to first seen"])
        self._combo(s, "Class filter", "class_filter",
                    ["Person only", "Person + vehicles"])

        # Profiles tab
        s = self._section(tab_prof, "Profiles (saved automatically)")
        row = ttk.Frame(s, style="Card.TFrame"); row.pack(fill="x", padx=10, pady=4)
        ttk.Label(row, text="Profile", width=30, style="Card.TLabel").pack(side="left")
        self.profile_var = tk.StringVar(value=self._profile_name)
        self.profile_cb = ttk.Combobox(row, textvariable=self.profile_var,
                                       values=list(self.profiles),
                                       state="readonly", width=26)
        self.profile_cb.pack(side="left")
        self.profile_cb.bind("<<ComboboxSelected>>", lambda _e: self._apply_profile())
        btns = ttk.Frame(s, style="Card.TFrame"); btns.pack(fill="x", padx=10, pady=6)
        for text, cmd in [("Save current", self._save_current),
                          ("New profile", self._new_profile),
                          ("Duplicate", self._duplicate_profile),
                          ("Delete", self._delete_profile),
                          ("Reset to defaults", self._reset_defaults),
                          ("Export…", self._export_profiles),
                          ("Import…", self._import_profiles)]:
            ttk.Button(btns, text=text, command=cmd).pack(side="left", padx=4, pady=2)
        ttk.Label(s, text="Settings auto-save (debounced) when changed, on "
                          "switch, and on close.",
                  style="Card.TLabel").pack(anchor="w", padx=10, pady=(0, 8))

        # About tab
        s = self._section(tab_about, "About")
        lines = [
            f"griefAI PRO v{VERSION} — detects human outlines and",
            "moves the mouse onto them.",
            "",
            "Engines: AUTO picks YOLOv8 (Ultralytics, AGPL-3.0) if installed,",
            "otherwise the OpenCV HOG people detector (Apache-2.0).",
            "Movement is frame-rate independent and uses persistent target",
            "tracking, velocity prediction and per-acquisition curves.",
            "",
            "Hotkeys:  F9 enable/disable   F10 hold-fire on/off",
            "          F8 panic release    F7 capture-location arm/disarm",
            "Emergency stop: slam the mouse into any screen corner.",
            "",
            f"Profiles: {PROFILES_PATH}",
            f"Log:      {_LOG_PATH}",
            "Check each program's rules — automation may violate its terms.",
        ]
        for ln in lines:
            ttk.Label(s, text=ln, style="Card.TLabel").pack(anchor="w", padx=10, pady=1)
        ttk.Button(s, text="EXIT", style="Danger.TButton",
                   command=self._close).pack(pady=10)

    # ---- header buttons ---------------------------------------------------
    def _toggle_enabled_btn(self):
        self.vars["enabled"].set(not self.vars["enabled"].get())

    def _toggle_hold_btn(self):
        self.vars["hold"].set(not self.vars["hold"].get())

    def _panic_btn(self):
        self.vars["enabled"].set(False)
        self.status_text = "PANIC — released. Press F9 to resume."

    # ---- profile actions (UI thread only) ---------------------------------
    def _save_profiles(self):
        self.profiles[self._profile_name] = self._values()
        self.store.save(self.profiles, self._profile_name)
        self.profiles = self.store.profiles

    def _apply_profile(self):
        name = self.profile_var.get()
        vals = self.profiles.get(name)
        if vals:
            clamped = clamp_settings(vals)
            for k in self.vars:
                if k in clamped:
                    self.vars[k].set(clamped[k])
        self._profile_name = name
        self._save_profiles()
        self.profile_cb["values"] = list(self.profiles)

    def _unique_name(self, base):
        name, n = base, 2
        while name in self.profiles:
            name = f"{base} {n}"
            n += 1
        return name

    def _save_current(self):
        name = self.profile_var.get().strip() or "Untitled"
        self.profile_var.set(name)
        self._profile_name = name
        self._save_profiles()
        self.profile_cb["values"] = list(self.profiles)

    def _new_profile(self):
        name = simpledialog.askstring("New profile", "Profile name:",
                                      initialvalue=self._unique_name("My profile"),
                                      parent=self.root)
        if not name:
            return
        name = self._unique_name(name.strip())
        self.profiles[name] = self._values()
        self.profile_var.set(name)
        self._profile_name = name
        self._save_profiles()
        self.profile_cb["values"] = list(self.profiles)

    def _duplicate_profile(self):
        src = self.profile_var.get()
        name = self._unique_name(f"{src} copy")
        self.profiles[name] = dict(self.profiles.get(src, self._values()))
        self.profile_var.set(name)
        self._profile_name = name
        self._save_profiles()
        self.profile_cb["values"] = list(self.profiles)

    def _delete_profile(self):
        name = self.profile_var.get()
        if name not in self.profiles or len(self.profiles) <= 1:
            return
        if not messagebox.askyesno("Delete profile",
                                   f"Delete profile '{name}'?", parent=self.root):
            return
        del self.profiles[name]
        self.profile_var.set(next(iter(self.profiles)))
        self._profile_name = self.profile_var.get()
        self._save_profiles()
        self.profile_cb["values"] = list(self.profiles)

    def _reset_defaults(self):
        if not messagebox.askyesno("Reset to defaults",
                                   "Reset the current profile to factory "
                                   "defaults?", parent=self.root):
            return
        # Set values on the EXISTING vars (recreating vars would orphan
        # every slider/combo binding — a bug in v1).
        for k, v in DEFAULTS.items():
            if k in self.vars:
                self.vars[k].set(v)
        self._save_profiles()

    def _export_profiles(self):
        path = filedialog.asksaveasfilename(
            parent=self.root, defaultextension=".json",
            filetypes=[("JSON", "*.json")], title="Export profiles")
        if not path:
            return
        try:
            data = {k: clamp_settings(v) for k, v in self.profiles.items()}
            data[self._profile_name] = self._values()
            with open(path, "w", encoding="utf-8") as fh:
                json.dump(data, fh, indent=2)
            messagebox.showinfo("Exported", f"Profiles written to:\n{path}",
                                parent=self.root)
        except Exception as exc:
            messagebox.showerror("Export failed", str(exc), parent=self.root)

    def _import_profiles(self):
        path = filedialog.askopenfilename(
            parent=self.root, filetypes=[("JSON", "*.json")],
            title="Import profiles")
        if not path:
            return
        try:
            with open(path, encoding="utf-8") as fh:
                data = json.load(fh)
            if not isinstance(data, dict):
                raise ValueError("Expected a JSON object of profile name -> settings")
            imported = 0
            for name, vals in data.items():
                if isinstance(vals, dict):
                    self.profiles[self._unique_name(str(name))] = clamp_settings(vals)
                    imported += 1
            self._save_profiles()
            self.profile_cb["values"] = list(self.profiles)
            messagebox.showinfo("Imported", f"Imported {imported} profile(s).",
                                parent=self.root)
        except Exception as exc:
            messagebox.showerror("Import failed", str(exc), parent=self.root)

    # ---- window geometry ----------------------------------------------------
    def _restore_geometry(self):
        try:
            if os.path.exists(_GEOM_PATH):
                with open(_GEOM_PATH, encoding="utf-8") as fh:
                    geom = fh.read().strip()
                if "x" in geom and "+" in geom:
                    self.root.geometry(geom)
        except Exception:
            pass

    def _save_geometry(self):
        try:
            with open(_GEOM_PATH, "w", encoding="utf-8") as fh:
                fh.write(self.root.geometry())
        except Exception:
            pass

    # ---- UI polling ---------------------------------------------------------
    def _poll_ui(self):
        # Drain worker -> UI actions on the main thread.
        try:
            while True:
                key, value = self._actions.get_nowait()
                if key in self.vars:
                    self.vars[key].set(value)
        except queue.Empty:
            pass
        self._refresh_snapshot()

        enabled = bool(self.vars["enabled"].get())
        hold = bool(self.vars["hold"].get())
        self.btn_enabled.config(
            text="Tracking: ON" if enabled else "Tracking: OFF",
            bg=self.GREEN if enabled else self.PANEL,
            fg="white" if enabled else self.MUTED)
        self.btn_hold.config(
            text="Hold-fire: ON" if hold else "Hold-fire: OFF",
            bg=self.ACCENT if hold else self.PANEL,
            fg="white" if hold else self.MUTED)

        text = self.status_text
        if text.startswith("PANIC") or text.startswith("OFF") or text.startswith("Error"):
            color = self.RED if text.startswith(("PANIC", "Error")) else self.MUTED
        elif "tracking" in text or "FIRING" in text:
            color = self.GREEN
        elif "searching" in text or "unavailable" in text or "held off" in text:
            color = self.AMBER
        else:
            color = self.ACCENT
        self.status_label.config(text=text, foreground=color)
        try:
            _t = int(round(float(self.vars["target_fps"].get())))
            self._fps_target_label = "no cap" if _t <= 0 else str(_t)
        except Exception:
            pass
        self.stats_label.config(
            text=f"{self._fps:.0f} FPS (target {self._fps_target_label})  •  "
                 f"capture {self._cap_ms:.0f} ms  •  "
                 f"detect {self._det_ms:.0f} ms  •  targets {self._n_targets}  •  "
                 f"engine {self._engine_label}  •  lock #{self._lock_label}  •  "
                 f"profile: {self._profile_name}")
        if self.running:
            self.root.after(150, self._poll_ui)

    def _press(self, name, vk, state):
        down = _async(vk)
        edge = down and not state.get(name, False)
        state[name] = down
        return edge

    def _close(self):
        self.running = False
        if self._autosave_after is not None:
            try:
                self.root.after_cancel(self._autosave_after)
            except Exception:
                pass
        try:
            self._save_profiles()
            self._save_geometry()
        except Exception:
            pass
        self._release()
        try:
            if cv2 is not None:
                cv2.destroyAllWindows()
        except Exception:
            pass
        try:
            self.root.destroy()
        except Exception:
            pass

    def _release(self):
        if self.mouse_down:
            try:
                self.mouse.up()
            except Exception:
                pass
            self.mouse_down = False

    # ---- main worker loop ---------------------------------------------------
    def _loop(self):
        if cv2 is None or mss is None or np is None:
            self.status_text = f"Error: missing libraries ({_IMPORT_ERROR})"
            return

        hog = HogDetector()
        yolo = YoloDetector(_initial_model_name())
        engine_req = None
        self._engine_label = "OpenCV HOG"
        movement = MovementController()
        tracks = []
        lock_id = None
        last_switch = 0.0
        acquired_at = 0.0
        on_target_since = 0.0
        capture_armed = False
        panic_latched = False
        hot = {}
        pending = {}          # hotkey toggles awaiting UI-thread sync
        debug_open = False
        corner_hits = 0
        fs_cache = (True, 0.0)
        last_frame_t = time.perf_counter()
        fps_start = last_frame_t
        fps_count = 0
        last_error_log = 0.0

        try:
            sct = mss.mss()
        except Exception:
            LOG.exception("mss failed to initialise")
            self.status_text = "Error: screen capture unavailable (mss)"
            return

        while self.running:
            frame_start = time.perf_counter()
            dt = max(0.001, frame_start - last_frame_t)
            last_frame_t = frame_start
            try:
                snap = self._get_settings()
                for key in list(pending):
                    if snap.get(key) == pending[key]:
                        del pending[key]
                v = {**snap, **pending}

                # Hotkeys (edges polled every frame regardless of mode)
                if self._press("f9", 0x78, hot):
                    pending["enabled"] = not bool(v["enabled"])
                    panic_latched = False
                    self._actions.put(("enabled", pending["enabled"]))
                    v = {**snap, **pending}
                if self._press("f10", 0x79, hot):
                    pending["hold"] = not bool(v["hold"])
                    self._actions.put(("hold", pending["hold"]))
                    v = {**snap, **pending}
                if self._press("f8", 0x77, hot):
                    self._release()
                    pending["enabled"] = False
                    self._actions.put(("enabled", False))
                    panic_latched = True
                    v = {**snap, **pending}
                f7_edge = self._press("f7", 0x76, hot)

                budget = fps_frame_budget(v.get("target_fps", 120))
                # Back-compat: some code/tests expect a numeric frame_budget.
                frame_budget = budget if budget is not None else 0.0

                if not v["enabled"]:
                    self._release()
                    tracks = []
                    lock_id = None
                    movement.reset()
                    on_target_since = 0.0
                    if panic_latched:
                        self.status_text = "PANIC — released (F8). Press F9 to resume."
                    elif not self.status_text.startswith("PANIC"):
                        self.status_text = "OFF — press F9 or tick Enable tracking"
                    self._n_targets = 0
                    self._lock_label = "-"
                    if budget is not None:  # idle-pace by the chosen cap, not 33 FPS
                        time.sleep(budget)
                    else:
                        time.sleep(0.03)
                    last_frame_t = time.perf_counter()
                    continue
                panic_latched = False

                # Engine (re)selection — YOLO load retries are backoff-limited
                req = str(v.get("engine", "AUTO"))
                if req != engine_req:
                    engine_req = req
                    tracks = []
                    lock_id = None
                    movement.reset()
                    LOG.info("Engine requested: %s", req)

                cur_x, cur_y = self.mouse.position()
                mon = choose_monitor(sct.monitors, cur_x, cur_y)
                cx = int(mon["left"]) + int(mon["width"]) // 2
                cy = int(mon["top"]) + int(mon["height"]) // 2

                # Corner-slam emergency stop (works for every backend)
                sw, sh = int(mon["width"]), int(mon["height"])
                rel_x, rel_y = cur_x - int(mon["left"]), cur_y - int(mon["top"])
                if (rel_x <= 3 or rel_x >= sw - 4) and (rel_y <= 3 or rel_y >= sh - 4):
                    corner_hits += 1
                else:
                    corner_hits = 0
                if corner_hits >= 3:
                    self._release()
                    pending["enabled"] = False
                    self._actions.put(("enabled", False))
                    panic_latched = True
                    corner_hits = 0
                    continue

                # Fullscreen-only gate (throttled; result cached)
                if v.get("hotkey_mode") == "Only in fullscreen apps":
                    now_fs = time.perf_counter()
                    if now_fs - fs_cache[1] > 0.25:
                        fs_cache = (_foreground_is_fullscreen(mon), now_fs)
                    if not fs_cache[0]:
                        self._release()
                        self.status_text = f"{self._engine_label} — foreground app is not fullscreen"
                        if budget is not None:
                            time.sleep(budget)
                        last_frame_t = time.perf_counter()
                        continue

                # Trigger gating
                trig = str(v.get("trigger", "Always on target"))
                gate = True
                if trig == "Hold right mouse":
                    gate = _async(0x02)  # VK_RBUTTON
                elif trig == "Hold X1 (side)":
                    gate = _async(0x05)  # VK_XBUTTON1
                elif trig == "Capture-location (F7)":
                    if f7_edge:
                        capture_armed = not capture_armed
                        movement.reset()
                    gate = capture_armed or _async(0x05)
                if not gate:
                    self._release()
                    on_target_since = 0.0
                    self.status_text = f"{self._engine_label} — trigger held off ({trig})"
                    if budget is not None:  # poll the trigger at the chosen rate
                        time.sleep(budget)
                    last_frame_t = time.perf_counter()
                    continue

                # Capture the FOV box around the monitor centre (crosshair)
                fov = int(max(100, min(int(v["fov"]), sw, sh)))
                left = int(mon["left"]) + (sw - fov) // 2
                top = int(mon["top"]) + (sh - fov) // 2
                cap0 = time.perf_counter()
                shot = np.array(sct.grab({"left": left, "top": top,
                                           "width": fov, "height": fov}))[:, :, :3]
                self._cap_ms = (time.perf_counter() - cap0) * 1000.0

                # Detection (engine fallback without per-frame retries)
                d0 = time.perf_counter()
                dets_local = None
                engine_name = "OpenCV HOG"
                if req in ("AUTO", "YOLOv8"):
                    rgb = cv2.cvtColor(shot, cv2.COLOR_BGR2RGB)
                    dets_local = yolo.detect(rgb, v)
                    if dets_local is not None:
                        engine_name = "YOLOv8"
                    elif req == "YOLOv8":
                        engine_name = "YOLO unavailable → HOG"
                    else:
                        engine_name = "OpenCV HOG (AUTO)"
                if dets_local is None:
                    dets_local = hog.detect(shot, float(v["conf"]))
                self._engine_label = engine_name
                self._det_ms = (time.perf_counter() - d0) * 1000.0
                self._n_targets = len(dets_local)

                dets_screen = [Detection(d.x1 + left, d.y1 + top,
                                         d.x2 + left, d.y2 + top, d.conf, d.cls)
                               for d in dets_local]

                now = time.perf_counter()
                grace_s = float(v.get("lost_grace_ms", 120)) / 1000.0
                tracks = update_tracks(tracks, dets_screen, now,
                                       float(v["aim_x"]), float(v["aim_h"]), grace_s)

                # Target choice with switch-delay hysteresis
                candidate = choose_track(tracks, cx, cy,
                                         str(v.get("lock_mode")), lock_id)
                target = candidate
                if target is not None and lock_id is not None and target.tid != lock_id:
                    locked = next((t for t in tracks if t.tid == lock_id), None)
                    if locked is not None and (
                            now - last_switch) * 1000.0 < float(v["target_switch_ms"]):
                        target = locked
                if target is not None and target.tid != lock_id:
                    lock_id = target.tid
                    last_switch = now
                    acquired_at = now
                    on_target_since = 0.0
                    movement.reset()
                if target is not None and not target.fresh and lock_id != target.tid:
                    lock_id = target.tid
                self._lock_label = str(target.tid) if target else "-"

                if target is None:
                    self._release()
                    movement.reset()
                    on_target_since = 0.0
                    self.status_text = f"{engine_name} — searching for a human..."
                else:
                    lead = float(v.get("predict_ms", 0.0)) / 1000.0
                    goal_x = target.aim_x + target.vx * lead
                    goal_y = target.aim_y + target.vy * lead

                    step_x, step_y, dist = movement.step(
                        cur_x, cur_y, goal_x, goal_y, target.tid, dt, v)

                    backend = str(v.get("backend", "SendInput (relative)"))
                    if step_x or step_y:
                        if backend.startswith("PyAutoGUI"):
                            if pyautogui is not None:
                                pyautogui.moveTo(cur_x + step_x, cur_y + step_y,
                                                 _pause=False)
                        elif "absolute" in backend:
                            self.mouse.move_abs(cur_x + step_x, cur_y + step_y)
                        else:
                            self.mouse.move_rel(round(step_x), round(step_y))

                    # Firing: only on fresh detections, inside fire radius,
                    # after dwell + initial delay. Button stays held while
                    # all conditions hold (no accidental tap-release cycle).
                    if target.fresh and dist <= float(v["fire_radius"]):
                        if on_target_since == 0.0:
                            on_target_since = now
                    else:
                        on_target_since = 0.0
                    want = (bool(v["hold"]) and target.fresh
                            and on_target_since > 0.0
                            and now - on_target_since >= float(v["dwell"])
                            and now - acquired_at >= float(v["fire_delay"]))
                    if want and not self.mouse_down:
                        self.mouse.down()
                        self.mouse_down = True
                    elif not want:
                        self._release()

                    self.status_text = (
                        f"{engine_name} — tracking ({target.det.cls}, "
                        f"{target.conf:.0%}) · {dist:.0f}px"
                        + (" · FIRING" if self.mouse_down else "")
                        + ("" if target.fresh else " · coasting"))

                # Debug window (created/destroyed only on transitions)
                if v.get("debug"):
                    dbg = shot.copy()
                    if v.get("show_fov_box"):
                        cv2.rectangle(dbg, (0, 0), (fov, fov), (255, 255, 0), 1)
                    for (x1, y1, x2, y2, cf, cn) in [
                            (d.x1, d.y1, d.x2, d.y2, d.conf, d.cls) for d in dets_local]:
                        cv2.rectangle(dbg, (int(x1), int(y1)), (int(x2), int(y2)),
                                      (0, 255, 0), 2)
                        cv2.putText(dbg, f"{cn} {cf:.2f}",
                                    (int(x1), max(12, int(y1) - 4)),
                                    cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 1)
                    for tr in tracks:
                        lx, ly = int(tr.aim_x - left), int(tr.aim_y - top)
                        color = (0, 255, 0) if (target is not None and tr.tid == target.tid) else (255, 255, 0)
                        cv2.drawMarker(dbg, (lx, ly), color, cv2.MARKER_CROSS, 14, 2)
                        cv2.putText(dbg, f"#{tr.tid}", (lx + 8, ly - 8),
                                    cv2.FONT_HERSHEY_SIMPLEX, 0.45, color, 1)
                    if target is not None:
                        cv2.circle(dbg, (int(target.aim_x - left),
                                         int(target.aim_y - top)), 5, (0, 0, 255), -1)
                    cv2.circle(dbg, (fov // 2, fov // 2),
                               int(float(v["fire_radius"])), (0, 0, 255), 1)
                    cv2.circle(dbg, (fov // 2, fov // 2), 3, (0, 0, 255), -1)
                    cv2.putText(dbg, f"{engine_name}  {self._fps:.0f} fps  "
                                     f"det {self._det_ms:.0f}ms  cap {self._cap_ms:.0f}ms",
                                (8, 18), cv2.FONT_HERSHEY_SIMPLEX, 0.55,
                                (255, 255, 255), 1)
                    cv2.imshow(self.DEBUG_TITLE, dbg)
                    debug_open = True
                    if cv2.waitKey(1) & 0xFF == 27:
                        self._actions.put(("debug", False))
                        cv2.destroyWindow(self.DEBUG_TITLE)
                        debug_open = False
                elif debug_open:
                    try:
                        cv2.destroyWindow(self.DEBUG_TITLE)
                    except Exception:
                        pass
                    debug_open = False

            except Exception as exc:  # never let the worker die silently
                self._release()
                now = time.perf_counter()
                if now - last_error_log > 5.0:
                    LOG.exception("Worker iteration failed")
                    last_error_log = now
                self.status_text = f"Error: {exc} (see log)"
                time.sleep(0.05)
                last_frame_t = time.perf_counter()
                continue

            fps_count += 1
            now2 = time.perf_counter()
            if now2 - fps_start >= 0.5:
                self._fps = fps_count / max(0.001, now2 - fps_start)
                fps_count = 0
                fps_start = now2
            elapsed = time.perf_counter() - frame_start
            if frame_budget > 0:
                remaining = frame_budget - elapsed
                if remaining > 0:
                    time.sleep(remaining)  # full wait: low caps (e.g. 15 FPS) must hold


def main():
    if tk is None:  # pragma: no cover
        print("tkinter is not available on this system.", file=sys.stderr)
        raise SystemExit(1)
    if cv2 is None or mss is None or np is None or pyautogui is None:
        root = tk.Tk()
        root.withdraw()
        messagebox.showerror(
            "Missing dependency",
            f"A required library is not installed:\n\n{_IMPORT_ERROR}\n\n"
            "Run:  pip install -r requirements.txt")
        raise SystemExit(1)

    # Match OS coordinates on scaled displays before creating windows.
    try:
        ctypes.windll.shcore.SetProcessDpiAwareness(2)
    except Exception:
        try:
            ctypes.windll.user32.SetProcessDPIAware()
        except Exception:
            pass

    root = tk.Tk()
    try:
        root.tk.call("package", "require", "Tk")  # noqa
    except Exception:
        pass
    TrackerApp(root)
    root.mainloop()


if __name__ == "__main__":
    main()
