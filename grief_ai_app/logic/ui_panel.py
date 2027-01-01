"""Aim Trainer control panel.

A single-file Tk panel for the packaged Windows build: start/stop the worker,
see live capture status, tune aim and capture settings, customise the crosshair
with a live preview, run diagnostics and keep named profiles in ./profiles.

Edits are held in memory and written to config.ini only on "Save & apply",
because the worker restarts capture every time the file changes.
"""
import configparser
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

import tkinter as tk
from tkinter import messagebox, ttk

from logic.buttons import Buttons
from logic.overlay import star_points, STAR_RING_COLOR
from logic.resources import resource_path
from logic.status import read_status

CONFIG_PATH = Path("config.ini")
PROFILES_DIR = Path("profiles")

BG = '#101522'
CARD = '#182136'
ACCENT = '#3374db'
ACCENT_DARK = '#253149'
TEXT = '#e8eefc'
MUTED = '#9fb0cc'
ERROR = '#ff8f8f'

# key, label, section, option, kind, default, low, high, restart_required
NUMERIC_FIELDS = (
    ("sensitivity", "Sensitivity", "Mouse", "mouse_sensitivity", "float", 1.0, 0.05, 20.0, False),
    ("dpi", "Mouse DPI", "Mouse", "mouse_dpi", "int", 800, 100, 3200, False),
    ("fov", "Field of view (deg)", "Mouse", "mouse_fov_width", "int", 200, 10, 360, False),
    ("smoothing", "Smoothing (1 = off)", "Aim", "aim_smoothing", "float", 0.85, 0.05, 1.0, False),
    ("radius", "Aim radius px (0 = off)", "Aim", "aim_radius", "int", 0, 0, 400, False),
    ("body", "Body point above feet", "Aim", "body_y_offset", "float", 0.1, 0.0, 1.0, False),
    ("prediction", "Prediction strength", "Aim", "prediction_interval", "float", 2.0, 0.0, 6.0, False),
    ("confidence", "Detection confidence", "AI", "ai_conf", "float", 0.2, 0.05, 0.95, False),
    ("fps", "Capture FPS", "Capture Methods", "capture_fps", "int", 60, 5, 240, True),
    ("star_radius", "Crosshair size", "overlay", "star_radius", "int", 15, 3, 80, False),
    ("star_width", "Crosshair line width", "overlay", "star_width", "int", 2, 1, 8, False),
    ("star_speed", "Spin seconds (0 = still)", "overlay", "star_speed", "float", 4.0, 0.0, 20.0, False),
)

BOOL_FIELDS = (
    ("overlay", "Show overlay", "overlay", "show_overlay", True, False),
    ("radius_ring", "Show aim radius ring", "overlay", "overlay_show_radius", False, False),
    ("borders", "Capture border", "overlay", "overlay_show_borders", False, False),
    ("boxes", "Detection boxes", "overlay", "overlay_show_boxes", False, False),
    ("labels", "Detection labels", "overlay", "overlay_show_labels", False, False),
    ("target_line", "Target line", "overlay", "overlay_show_target_line", False, False),
    ("no_prediction", "Disable prediction", "Aim", "disable_prediction", False, False),
    ("no_headshot", "Never aim at heads", "Aim", "disable_headshot", False, False),
    ("tracker", "ByteTrack tracking (restart)", "AI", "disable_tracker", False, True),
    ("hideout", "Hideout targets", "Aim", "hideout_targets", True, False),
)

COLOR_OPTION = ("overlay", "star_color", "#338aff")
HOTKEY_OPTION = ("Hotkeys", "hotkey_targeting", "RightMouseButton")
KNOWN_KEYS = sorted(name for name in Buttons.KEY_CODES if name != "None")


def load_config(path=CONFIG_PATH):
    parser = configparser.ConfigParser()
    try:
        parser.read(path, encoding="utf-8")
    except (OSError, configparser.Error):
        parser = configparser.ConfigParser()
    return parser


def save_config(parser, path=CONFIG_PATH):
    backup = Path(str(path) + ".bak")
    if Path(path).exists() and not backup.exists():
        shutil.copyfile(path, backup)
    with open(path, "w", encoding="utf-8") as handle:
        parser.write(handle)


def get_option(parser, section, option, default):
    try:
        return parser.get(section, option)
    except (configparser.NoSectionError, configparser.NoOptionError):
        return str(default)


def set_option(parser, section, option, value):
    if isinstance(value, bool):
        value = "true" if value else "false"
    elif isinstance(value, float):
        value = f"{value:.3f}".rstrip("0").rstrip(".")
    if not parser.has_section(section):
        parser.add_section(section)
    parser.set(section, option, value)


def as_float(parser, section, option, default):
    try:
        return float(get_option(parser, section, option, default))
    except ValueError:
        return float(default)


def as_int(parser, section, option, default):
    try:
        return int(float(get_option(parser, section, option, default)))
    except ValueError:
        return int(default)


def as_bool(parser, section, option, default):
    return get_option(parser, section, option, default).strip().lower() in {"1", "true", "yes", "on"}



class Panel:
    """The control window. Build it with a Tk root, call mainloop yourself."""

    NUMERIC = {spec[0]: spec for spec in NUMERIC_FIELDS}
    BOOLS = {spec[0]: spec for spec in BOOL_FIELDS}
    AIM_KEYS = ("sensitivity", "dpi", "fov", "smoothing", "radius", "body", "prediction", "confidence", "fps")
    LOOK_KEYS = ("star_radius", "star_width", "star_speed")
    AIM_BOOLS = ("no_prediction", "no_headshot", "tracker", "hideout")
    LOOK_BOOLS = ("overlay", "radius_ring", "borders", "boxes", "labels", "target_line")

    def __init__(self, root, worker_cmd=None):
        self.root = root
        self.worker_cmd = worker_cmd
        self.child = None
        self.diag = None
        self.diag_out = None
        self.diag_deadline = 0.0
        self.vars = {}
        self.bools = {}
        self.dirty = tk.BooleanVar(value=False)
        self.status = tk.StringVar(value="Ready")
        self.live = tk.StringVar(value="Worker not running")
        self.profile_name = tk.StringVar(value="")
        self.parser = load_config()

        root.title("Aim Trainer")
        root.configure(bg=BG, padx=18, pady=14)
        root.minsize(560, 720)
        self._styles()
        self._build()
        self._load_widgets()
        self._tick_live()
        self._tick_preview()

    # ---------- chrome ----------

    def _styles(self):
        style = ttk.Style(self.root)
        try:
            style.theme_use("clam")
        except tk.TclError:
            pass
        style.configure("TNotebook", background=BG, borderwidth=0)
        style.configure("TNotebook.Tab", background=CARD, foreground=MUTED, padding=(14, 6))
        style.map("TNotebook.Tab", background=[("selected", ACCENT_DARK)], foreground=[("selected", TEXT)])
        style.configure("TScale", background=BG, troughcolor=CARD)
        style.configure("TCombobox", fieldbackground=CARD, background=CARD, foreground=TEXT)

    def _build(self):
        tk.Label(self.root, text="AIM TRAINER", font=("Segoe UI", 20, "bold"), bg=BG, fg=TEXT).pack(anchor="w")
        tk.Label(self.root, text="Aim assistance control panel", bg=BG, fg=MUTED, font=("Segoe UI", 10)).pack(anchor="w", pady=(0, 2))
        tk.Label(self.root, textvariable=self.live, bg=BG, fg=ACCENT, font=("Segoe UI", 11, "bold"), wraplength=520, justify="left").pack(anchor="w", pady=(6, 10))

        bar = tk.Frame(self.root, bg=BG)
        bar.pack(fill="x", pady=(0, 10))
        self.toggle = tk.Button(bar, text="Start", command=self._toggle_worker, width=12,
                                bg=ACCENT, fg=TEXT, relief="flat", pady=8, font=("Segoe UI", 10, "bold"))
        self.toggle.pack(side="left")
        self.check_button = tk.Button(bar, text="Run diagnostics", command=self._diagnose,
                                      bg=ACCENT_DARK, fg=TEXT, relief="flat", pady=8, padx=12)
        self.check_button.pack(side="left", padx=6)
        tk.Button(bar, text="Copy report", command=self._copy_report, bg=ACCENT_DARK, fg=TEXT,
                  relief="flat", pady=8, padx=12).pack(side="left")

        self.notebook = ttk.Notebook(self.root)
        self.notebook.pack(fill="both", expand=True)
        self._status_tab()
        self._aim_tab()
        self._look_tab()
        self._profiles_tab()
        self._footer()

    def _footer(self):
        footer = tk.Frame(self.root, bg=BG)
        footer.pack(fill="x", pady=(10, 0))
        tk.Label(footer, textvariable=self.status, bg=BG, fg=MUTED, font=("Segoe UI", 10)).pack(side="left")
        tk.Button(footer, text="Restore defaults", command=self._restore_defaults, bg=CARD, fg=TEXT,
                  relief="flat", padx=10, pady=6).pack(side="right", padx=(6, 0))
        tk.Button(footer, text="Reload file", command=self._reload_file, bg=CARD, fg=TEXT,
                  relief="flat", padx=10, pady=6).pack(side="right", padx=(6, 0))
        tk.Button(footer, text="Save & apply", command=self._save, bg=ACCENT, fg=TEXT,
                  relief="flat", padx=12, pady=6, font=("Segoe UI", 10, "bold")).pack(side="right")

    def _tab(self, title):
        frame = tk.Frame(self.notebook, bg=BG, padx=14, pady=12)
        self.notebook.add(frame, text=title)
        return frame

    def _status_tab(self):
        frame = self._tab("Status")
        self.report = tk.Text(frame, height=14, wrap="word", bg="#090f1c", fg=TEXT, relief="flat",
                              padx=12, pady=10, font=("Consolas", 9))
        self.report.pack(fill="both", expand=True)
        self.report.configure(state="disabled")
        self.show_report("Start the process to see capture FPS, detections and whether the aim key is held.\n\n"
                         "Diagnostics checks the launcher, model file and inference, and reports errors here.")

    def _aim_tab(self):
        frame = self._tab("Aim")
        for index, key in enumerate(self.AIM_KEYS):
            self._numeric_row(frame, self.NUMERIC[key], index)
        start = len(self.AIM_KEYS)
        for offset, key in enumerate(self.AIM_BOOLS):
            self._bool_row(frame, self.BOOLS[key], start + offset)
        row = start + len(self.AIM_BOOLS) + 1
        tk.Label(frame, text="Activation key", bg=BG, fg=MUTED, width=22, anchor="w",
                 font=("Segoe UI", 10)).grid(row=row, column=0, sticky="w", pady=4)
        self.hotkey = ttk.Combobox(frame, values=KNOWN_KEYS, width=18, state="normal")
        self.hotkey.grid(row=row, column=1, sticky="w", pady=4)
        self.hotkey.bind("<<ComboboxSelected>>", lambda event: self._mark_dirty())
        self.hotkey.bind("<FocusOut>", lambda event: self._mark_dirty())
        tk.Label(frame, text="Hold it to move the cursor to the closest detection",
                 bg=BG, fg=MUTED, font=("Segoe UI", 9)).grid(row=row, column=2, sticky="w", padx=(8, 0))
        frame.columnconfigure(2, weight=1)


    # ---------- rows ----------

    def _numeric_row(self, parent, spec, row):
        key, label, section, option, kind, default, low, high, restart = spec
        var = tk.DoubleVar(value=as_float(self.parser, section, option, default))
        text = tk.StringVar(value=self._format(kind, var.get()))
        self.vars[key] = var
        tk.Label(parent, text=label, bg=BG, fg=MUTED, width=22, anchor="w",
                 font=("Segoe UI", 10)).grid(row=row, column=0, sticky="w", pady=3)
        entry = tk.Entry(parent, textvariable=text, width=8, bg=CARD, fg=TEXT, relief="flat",
                         insertbackground=TEXT, justify="right")
        entry.grid(row=row, column=1, padx=(0, 8), pady=3, sticky="w")
        scale = ttk.Scale(parent, from_=low, to=high, variable=var,
                          command=lambda _value: self._mark_dirty())
        scale.grid(row=row, column=2, sticky="ew", pady=3)
        if restart:
            tk.Label(parent, text="restart", bg=BG, fg=MUTED, font=("Segoe UI", 8)).grid(
                row=row, column=3, padx=(8, 0), sticky="w")
        var.trace_add("write", lambda *args, k=key, t=text: self._var_changed(k, t))
        entry.bind("<Return>", lambda event, k=key, t=text: self._entry_committed(k, t))
        entry.bind("<FocusOut>", lambda event, k=key, t=text: self._entry_committed(k, t))
        parent.columnconfigure(2, weight=1)

    def _bool_row(self, parent, spec, row):
        key, label, section, option, default, restart = spec
        value = as_bool(self.parser, section, option, default)
        if key == "tracker":
            value = not value
        var = tk.BooleanVar(value=value)
        self.bools[key] = var
        check = tk.Checkbutton(parent, text=label, variable=var, command=self._mark_dirty,
                               bg=BG, fg=TEXT, activebackground=BG, activeforeground=TEXT,
                               selectcolor=CARD, anchor="w", font=("Segoe UI", 10))
        check.grid(row=row, column=0, columnspan=3, sticky="w", pady=2)

    @staticmethod
    def _format(kind, value):
        return str(int(round(value))) if kind == "int" else f"{value:g}"

    def _var_changed(self, key, text):
        spec = self.NUMERIC[key]
        text.set(self._format(spec[4], self.vars[key].get()))
        self._mark_dirty()

    def _entry_committed(self, key, text):
        spec = self.NUMERIC[key]
        low, high = float(spec[6]), float(spec[7])
        try:
            value = float(text.get())
        except ValueError:
            value = self.vars[key].get()
        value = min(max(value, low), high)
        self.vars[key].set(value)
        text.set(self._format(spec[4], value))

    # ---------- appearance ----------

    def _look_tab(self):
        frame = self._tab("Look")
        self.preview = tk.Canvas(frame, width=210, height=210, bg="#090f1c", highlightthickness=0)
        self.preview.grid(row=0, column=0, rowspan=10, padx=(0, 16), pady=4)
        fields = tk.Frame(frame, bg=BG)
        fields.grid(row=0, column=1, sticky="nsew")
        for index, key in enumerate(self.LOOK_KEYS):
            self._numeric_row(fields, self.NUMERIC[key], index)
        row = len(self.LOOK_KEYS)
        tk.Label(fields, text="Crosshair colour", bg=BG, fg=MUTED, width=22, anchor="w",
                 font=("Segoe UI", 10)).grid(row=row, column=0, sticky="w", pady=3)
        self.color_var = tk.StringVar(value=get_option(self.parser, COLOR_OPTION[0], COLOR_OPTION[1], COLOR_OPTION[2]))
        colour = tk.Entry(fields, textvariable=self.color_var, width=10, bg=CARD, fg=TEXT,
                          relief="flat", insertbackground=TEXT)
        colour.grid(row=row, column=1, sticky="w", pady=3)
        colour.bind("<FocusOut>", lambda event: self._mark_dirty())
        for offset, key in enumerate(self.LOOK_BOOLS):
            self._bool_row(fields, self.BOOLS[key], row + 1 + offset)
        tk.Label(frame, text="The preview uses the values above before they are saved.",
                 bg=BG, fg=MUTED, font=("Segoe UI", 9), wraplength=210, justify="left").grid(
            row=1, column=0, sticky="w", pady=(10, 0))

    def _draw_preview(self):
        canvas = self.preview
        canvas.delete("all")
        center = 105
        radius = max(1, int(self.vars["star_radius"].get()))
        width = max(1, int(self.vars["star_width"].get()))
        period = self.vars["star_speed"].get()
        color = self.color_var.get().strip() or STAR_RING_COLOR
        try:
            canvas.winfo_rgb(color)
        except tk.TclError:
            color = "#338aff"

        ring = int(self.vars["radius"].get())
        if self.bools["radius_ring"].get() and ring > 0:
            ring = min(ring, center - 6)
            canvas.create_oval(center - ring, center - ring, center + ring, center + ring,
                               outline=STAR_RING_COLOR, width=1)

        seconds = time.monotonic() if period > 0 else 0.0
        for points in star_points(center, center, seconds, radius, period):
            canvas.create_polygon(*points, fill="", outline=color, width=width)

    def _tick_preview(self):
        try:
            self._draw_preview()
            self.root.after(40, self._tick_preview)
        except tk.TclError:
            pass

    # ---------- profiles ----------

    def _profiles_tab(self):
        frame = self._tab("Profiles")
        tk.Label(frame, text="Profiles are config.ini copies in ./profiles. Saving keeps the panel values, "
                             "loading replaces them, and Save & apply makes them the live settings.",
                 bg=BG, fg=MUTED, wraplength=470, justify="left", font=("Segoe UI", 9)).pack(anchor="w")
        self.profile_list = tk.Listbox(frame, height=8, bg="#090f1c", fg=TEXT, relief="flat",
                                       selectbackground=ACCENT, exportselection=False,
                                       font=("Consolas", 10))
        self.profile_list.pack(fill="both", expand=True, pady=8)
        row = tk.Frame(frame, bg=BG)
        row.pack(fill="x")
        tk.Entry(row, textvariable=self.profile_name, bg=CARD, fg=TEXT, relief="flat",
                 insertbackground=TEXT).pack(side="left", fill="x", expand=True, ipady=4)
        for text, command in (("Save as", self._save_profile), ("Load", self._load_profile),
                              ("Rename", self._rename_profile), ("Delete", self._delete_profile)):
            tk.Button(row, text=text, command=command, bg=ACCENT_DARK, fg=TEXT, relief="flat",
                      padx=8, pady=4).pack(side="left", padx=(6, 0))
        self._refresh_profiles()

    def _refresh_profiles(self):
        self.profile_list.delete(0, "end")
        try:
            for path in sorted(PROFILES_DIR.glob("*.ini")):
                self.profile_list.insert("end", path.stem)
        except OSError:
            pass

    def _selected_profile(self):
        selection = self.profile_list.curselection()
        return self.profile_list.get(selection[0]) if selection else ""

    def _profile_path(self, name):
        name = "".join(ch for ch in name.strip() if ch.isprintable() and ch not in '/\\:*?"<>|')
        return PROFILES_DIR / f"{name}.ini" if name else None

    def _save_profile(self):
        path = self._profile_path(self.profile_name.get() or self._selected_profile())
        if path is None:
            self.status.set("Enter a profile name first")
            return
        try:
            PROFILES_DIR.mkdir(exist_ok=True)
            self._sync_parser()
            save_config(self.parser, path)
        except OSError as exc:
            messagebox.showerror("Profile", str(exc))
            return
        self._refresh_profiles()
        self.status.set(f"Saved profile {path.stem}")

    def _load_profile(self):
        name = self._selected_profile()
        if not name:
            self.status.set("Select a profile to load")
            return
        try:
            self.parser = load_config(PROFILES_DIR / f"{name}.ini")
        except OSError as exc:
            messagebox.showerror("Profile", str(exc))
            return
        self._load_widgets()
        self.dirty.set(True)
        self.status.set(f"Loaded {name} - press Save & apply to use it")


    def _rename_profile(self):
        name = self._selected_profile()
        path = self._profile_path(self.profile_name.get())
        if not name or path is None:
            self.status.set("Select a profile and type a new name")
            return
        try:
            (PROFILES_DIR / f"{name}.ini").rename(path)
        except OSError as exc:
            messagebox.showerror("Profile", str(exc))
            return
        self._refresh_profiles()
        self.status.set(f"Renamed {name} to {path.stem}")

    def _delete_profile(self):
        name = self._selected_profile()
        if not name:
            return
        if messagebox.askyesno("Aim Trainer", f"Delete profile {name}?"):
            try:
                (PROFILES_DIR / f"{name}.ini").unlink()
            except OSError as exc:
                messagebox.showerror("Profile", str(exc))
                return
            self._refresh_profiles()
            self.status.set(f"Deleted {name}")

    # ---------- state ----------

    def _mark_dirty(self):
        self.dirty.set(True)
        if self.status.get() not in {"Worker started", "Worker stopped"}:
            self.status.set("Unsaved changes - press Save & apply")

    def _load_widgets(self):
        for key, spec in self.NUMERIC.items():
            _, _, section, option, kind, default, low, high, _restart = spec
            value = as_float(self.parser, section, option, default) if kind != "int" else as_int(self.parser, section, option, default)
            var = self.vars.get(key)
            if var is None:
                continue
            var.set(value)
        for key, spec in self.BOOLS.items():
            _, _, section, option, default, _restart = spec
            value = as_bool(self.parser, section, option, default)
            if key == "tracker":
                value = not value
            if key in self.bools:
                self.bools[key].set(value)
        if hasattr(self, "hotkey"):
            self.hotkey.set(get_option(self.parser, HOTKEY_OPTION[0], HOTKEY_OPTION[1], HOTKEY_OPTION[2]))
        if hasattr(self, "color_var"):
            self.color_var.set(get_option(self.parser, COLOR_OPTION[0], COLOR_OPTION[1], COLOR_OPTION[2]))
        self.dirty.set(False)

    def _sync_parser(self):
        for key, spec in self.NUMERIC.items():
            _, _, section, option, kind, _default, _low, _high, _restart = spec
            value = self.vars[key].get()
            set_option(self.parser, section, option,
                       int(round(value)) if kind == "int" else round(float(value), 3))
        for key, spec in self.BOOLS.items():
            _, _, section, option, _default, _restart = spec
            value = self.bools[key].get()
            set_option(self.parser, section, option, not value if key == "tracker" else value)
        if hasattr(self, "color_var"):
            set_option(self.parser, *COLOR_OPTION[:2], self.color_var.get().strip() or COLOR_OPTION[2])
        if hasattr(self, "hotkey"):
            set_option(self.parser, HOTKEY_OPTION[0], HOTKEY_OPTION[1],
                       self.hotkey.get().strip() or HOTKEY_OPTION[2])

    def _save(self):
        if not CONFIG_PATH.is_file():
            messagebox.showerror("Aim Trainer", "config.ini is missing - extract the whole ZIP again.")
            return
        self._sync_parser()
        try:
            save_config(self.parser, CONFIG_PATH)
        except OSError as exc:
            messagebox.showerror("Save", str(exc))
            return
        self.dirty.set(False)
        self.status.set("Saved - the worker picks it up within a second")

    def _restore_defaults(self):
        if not messagebox.askyesno("Aim Trainer", "Restore every setting on these tabs to its default?"):
            return
        for key, spec in self.NUMERIC.items():
            self.vars[key].set(float(spec[5]))
        for key, spec in self.BOOLS.items():
            value = bool(spec[4])
            self.bools[key].set(not value if key == "tracker" else value)
        if hasattr(self, "color_var"):
            self.color_var.set(COLOR_OPTION[2])
        if hasattr(self, "hotkey"):
            self.hotkey.set(HOTKEY_OPTION[2])
        self._mark_dirty()

    def _reload_file(self):
        if self.dirty.get() and not messagebox.askyesno("Aim Trainer", "Discard unsaved changes?"):
            return
        self.parser = load_config()
        self._load_widgets()
        self.status.set("Reloaded config.ini")

    # ---------- worker ----------

    def _toggle_worker(self):
        if self.child is not None and self.child.poll() is None:
            self._stop_worker()
            return
        if self.worker_cmd is None:
            messagebox.showerror("Aim Trainer", "No worker command available.")
            return
        try:
            self.child = subprocess.Popen(self.worker_cmd)
        except OSError as exc:
            messagebox.showerror("Aim Trainer", str(exc))
            return
        self.toggle.configure(text="Stop")
        self.status.set("Worker started")

    def _stop_worker(self):
        if self.child is not None and self.child.poll() is None:
            self.child.terminate()
            try:
                self.child.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.child.kill()
        self.child = None
        self.toggle.configure(text="Start")
        self.status.set("Worker stopped")

    def _tick_live(self):
        try:
            running = self.child is not None and self.child.poll() is None
            if self.child is not None and not running:
                self.child = None
                self.toggle.configure(text="Start")
            data = read_status() if running else None
            if not running:
                self.live.set("Worker not running - press Start")
            elif data:
                aim = "aim key held" if data.get("aiming") else "aim key idle"
                paused = " · paused" if data.get("paused") else ""
                self.live.set(f"Running · {data.get('fps', 0):.0f} fps · {data.get('detections', 0)} detections "
                              f"· {aim}{paused} · {data.get('model', '?')}")
            else:
                self.live.set("Running · waiting for the first frames")
            self.root.after(500, self._tick_live)
        except tk.TclError:
            pass

    # ---------- diagnostics ----------

    def show_report(self, text):
        self.report.configure(state="normal")
        self.report.delete("1.0", "end")
        self.report.insert("end", text)
        self.report.see("end")
        self.report.configure(state="disabled")

    def _copy_report(self):
        self.root.clipboard_clear()
        self.root.clipboard_append(self.report.get("1.0", "end-1c"))

    def _missing_files(self):
        model_name = get_option(self.parser, "AI", "AI_model_name", "sunxds_0.8.0.pt")
        model = resource_path(Path("models") / model_name)
        return [str(path) for path in (CONFIG_PATH, model) if not path.is_file()]

    def _diagnose(self):
        if self.diag is not None:
            return
        if self.child is not None:
            messagebox.showinfo("Diagnostics", "Stop the running worker before testing.")
            return
        missing = self._missing_files()
        if missing:
            self.show_report("Missing: " + ", ".join(missing)
                             + "\n\nExtract the whole ZIP into a new folder, then run AimTrainer.exe from there.")
            self.status.set("Missing files")
            return
        if self.worker_cmd is None:
            return
        self._sync_parser()
        try:
            self.diag_out = open("diagnostics.log", "w+", encoding="utf-8")
            self.diag = subprocess.Popen(self.worker_cmd[:-1] + ["--smoke-test"],
                                         stdout=self.diag_out, stderr=subprocess.STDOUT,
                                         env=dict(os.environ, PYTHONIOENCODING="utf-8"))
        except OSError as exc:
            self.diag = None
            self.show_report(str(exc))
            return
        self.diag_deadline = time.monotonic() + 120
        self.toggle.configure(state="disabled")
        self.check_button.configure(state="disabled")
        self.status.set("Running diagnostics")
        self.show_report("Testing the launcher, overlay geometry, model and inference. "
                         "This can take up to two minutes; live capture and mouse input are not tested.")
        self.root.after(200, self._diag_poll)

    def _diag_poll(self):
        if self.diag is None:
            return
        expired = self.diag.poll() is None and time.monotonic() >= self.diag_deadline
        if expired:
            self.diag.kill()
        elif self.diag.returncode is None:
            self.root.after(200, self._diag_poll)
            return
        if expired:
            self.diag.wait()
        code = self.diag.returncode
        self.diag = None
        if self.diag_out is not None:
            self.diag_out.close()
            try:
                text = Path("diagnostics.log").read_text(encoding="utf-8", errors="replace")
                text = text[-12000:].strip()
            except OSError:
                text = ""
            self.diag_out = None
        else:
            text = ""
        self.show_report(text or f"Diagnostics exited with code {code}")
        self.status.set("Diagnostics timed out" if expired else "Diagnostics failed" if code else "Diagnostics passed")
        self.toggle.configure(state="normal")
        self.check_button.configure(state="normal")

    # ---------- teardown ----------

    def close(self):
        try:
            if self.diag is not None:
                if self.diag.poll() is None:
                    self.diag.kill()
                self.diag.wait(timeout=5)
            if self.diag_out is not None:
                self.diag_out.close()
        except (OSError, subprocess.TimeoutExpired):
            pass
        self._stop_worker()
        self.root.destroy()


def self_check():
    """Windows build check: the panel builds, the preview draws, config round-trips."""
    import tempfile

    root = tk.Tk()
    root.withdraw()
    try:
        panel = Panel(root, worker_cmd=None)
        root.update()
        for key in ("sensitivity", "smoothing", "radius", "star_radius"):
            if key not in panel.vars:
                raise RuntimeError(f"Panel is missing the {key} control")
        if len(panel.preview.find_all()) < 2:
            raise RuntimeError("Crosshair preview drew nothing")
        if not PROFILES_DIR.is_dir():
            PROFILES_DIR.mkdir()
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "config.ini"
            parser = configparser.ConfigParser()
            parser["Aim"] = {"aim_radius": "12", "unrelated": "keep"}
            parser["overlay"] = {"star_color": "#ff0000"}
            save_config(parser, path)
            loaded = load_config(path)
            if loaded.get("Aim", "unrelated") != "keep":
                raise RuntimeError("Config round-trip dropped an unrelated setting")
            if loaded.get("Aim", "aim_radius") != "12":
                raise RuntimeError("Config round-trip lost the edited value")
            if loaded.get("overlay", "star_color") != "#ff0000":
                raise RuntimeError("Config round-trip lost the crosshair colour")
    finally:
        root.destroy()


def main():
    command = [sys.executable]
    if not getattr(sys, "frozen", False):
        command.append(os.path.abspath(sys.argv[0]))
    command.append("--worker")
    root = tk.Tk()
    panel = Panel(root, worker_cmd=command)
    root.protocol("WM_DELETE_WINDOW", panel.close)
    root.mainloop()
