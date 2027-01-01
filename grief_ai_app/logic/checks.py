import os
import sys
import importlib
import importlib.util

from logic.config_watcher import cfg
from logic.logger import logger
from logic.platform import IS_WINDOWS, IS_LINUX
from logic.resources import resource_path


def Warnings():
    # Capture
    if cfg.capture_fps >= 120:
        logger.warning("A large number of frames per second can affect the behavior of automatic aiming. (Shaking).")
    if cfg.detection_window_width >= 600:
        logger.warning("The object detector window is more than 600 pixels wide, and a large object detector window can have a bad effect on performance.")
    if cfg.detection_window_height >= 600:
        logger.warning("The object detector window is more than 600 pixels in height, a large object detector window can have a bad effect on performance.")

    # AI
    if _is_cpu_device():
        logger.warning("AI_device is set to CPU. This is stable, but much slower than CUDA for realtime detection.")
    if cfg.AI_model_name.endswith(".pt"):
        logger.warning("Export the model to `.engine` for better performance! (In Aim Trainer: use the Helper Export tab, or ultralytics `model.export(format='engine')`.)")
    if cfg.AI_conf <= 0.10:
        logger.warning("A small value of `AI_conf ` can lead to a large number of false positives.")

    if IS_LINUX and importlib.util.find_spec("pynput") is None:
        logger.warning("pynput is not installed. Hotkeys and standard mouse input will be unavailable.")

    # Debug
    if cfg.show_window:
        logger.warning("An open debug window can affect performance.")


def _is_cpu_device():
    return str(cfg.AI_device).strip().lower().startswith("cpu")


def _cuda_device_index():
    raw = str(cfg.AI_device).strip().lower()
    if raw.startswith("cuda:"):
        raw = raw.split(":", 1)[1]
    return int(raw) if raw.isdigit() else None


def _validate_capture_config():
    selected = [
        name for name, enabled in (
            ("bettercam_capture", cfg.Bettercam_capture),
            ("obs_capture", cfg.Obs_capture),
            ("mss_capture", cfg.mss_capture),
        )
        if enabled
    ]

    if len(selected) < 1:
        logger.error("Use at least one image capture method: bettercam_capture, obs_capture, or mss_capture.")
        raise SystemExit(1)

    if len(selected) > 1:
        logger.error(f"Only one capture method is possible. Enabled now: {', '.join(selected)}.")
        raise SystemExit(1)

    if cfg.capture_fps <= 0:
        logger.error("capture_fps must be greater than 0.")
        raise SystemExit(1)

    if cfg.detection_window_width <= 0 or cfg.detection_window_height <= 0:
        logger.error("Detection window width and height must be greater than 0.")
        raise SystemExit(1)

    if cfg.Bettercam_capture and not IS_WINDOWS:
        logger.error("BetterCam capture is Windows-only. Use mss_capture or obs_capture on Ubuntu.")
        raise SystemExit(1)

    if cfg.mouse_ghub and not IS_WINDOWS:
        logger.error("mouse_ghub is Windows-only. Disable mouse_ghub on Ubuntu.")
        raise SystemExit(1)

    if cfg.mouse_rzr and not IS_WINDOWS:
        logger.error("mouse_rzr is Windows-only. Disable mouse_rzr on Ubuntu.")
        raise SystemExit(1)


def _validate_safe_input_config():
    unsupported = [
        name for name, enabled in (
            ("mouse_auto_aim", cfg.mouse_auto_aim),
            ("auto_shoot", cfg.auto_shoot),
            ("triggerbot", cfg.triggerbot),
            ("force_click", cfg.force_click),
            ("mouse_ghub", cfg.mouse_ghub),
            ("mouse_rzr", cfg.mouse_rzr),
            ("arduino_move", cfg.arduino_move),
            ("arduino_shoot", cfg.arduino_shoot),
        )
        if enabled
    ]
    if unsupported:
        options = ", ".join(unsupported)
        logger.error(
            f"Unsupported input options are enabled: {options}. Set them to false. "
            "This build only moves the cursor while a configured activation key is held; "
            "automatic clicks and hardware-specific input are disabled."
        )
        raise SystemExit(1)

    if not cfg.hotkey_targeting_list:
        logger.error("Set at least one hotkey_targeting key to enable hold-to-activate cursor assistance.")
        raise SystemExit(1)


def _validate_torch_device():
    if cfg.AI_model_name.lower().endswith(".onnx") or _is_cpu_device() or cfg.AI_enable_AMD:
        return

    try:
        torch = importlib.import_module("torch")
    except ModuleNotFoundError:
        logger.error("The selected .pt model requires PyTorch. Install the app requirements or select a CPU ONNX model.")
        raise SystemExit(1)

    if not torch.cuda.is_available():
        torch_details = (
            f"Python executable: {sys.executable}\n"
            f"Torch version: {getattr(torch, '__version__', 'unknown')}\n"
            f"Torch CUDA build: {getattr(torch.version, 'cuda', None) or 'none'}\n"
            f"Torch file: {getattr(torch, '__file__', 'unknown')}\n"
            f"CUDA device count: {torch.cuda.device_count()}"
        )
        logger.error(
            "AI_device requires CUDA, but CUDA is not available in this Python environment.\n"
            f"{torch_details}\n"
            "For CPU mode set AI_device = cpu. For CUDA reinstall torch with a CUDA build."
        )
        raise SystemExit(1)

    device_index = _cuda_device_index()
    if device_index is not None and device_index >= torch.cuda.device_count():
        logger.error(f"AI_device points to CUDA device {device_index}, but only {torch.cuda.device_count()} CUDA device(s) are available.")
        raise SystemExit(1)


def run_checks():
    os.makedirs("screenshots", exist_ok=True)

    _validate_safe_input_config()
    _validate_capture_config()
    _validate_torch_device()

    model_path = resource_path(os.path.join("models", cfg.AI_model_name))
    if not model_path.is_file():
        logger.error(f"The AI model {cfg.AI_model_name} has not been found at {model_path}! Check the AI_model_name option and the extracted model files.")
        raise SystemExit(1)

    Warnings()
