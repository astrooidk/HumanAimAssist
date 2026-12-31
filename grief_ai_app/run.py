from __future__ import annotations

import importlib
import os
import sys
import time

if getattr(sys, "frozen", False):
    os.chdir(os.path.dirname(sys.executable))

import numpy as np
import supervision as sv
from trackers import ByteTrackTracker

from logic.config_watcher import cfg
from logic.checks import run_checks
from logic.logger import logger
from logic.onnx_detector import ONNXDetector


def load_model():
    model_path = os.path.join("models", cfg.AI_model_name)
    if cfg.AI_model_name.lower().endswith(".onnx"):
        model = ONNXDetector(model_path)
        logger.info(
            f"[AI] Loaded {cfg.AI_model_name} for CPU ONNX inference "
            f"({model.input_width}x{model.input_height} input, "
            f"{model.class_count or 'unknown'} classes)."
        )
        if cfg.ai_model_image_size != model.input_width or cfg.ai_model_image_size != model.input_height:
            logger.warning(
                f"ai_model_image_size = {cfg.ai_model_image_size} is ignored: {cfg.AI_model_name} "
                f"has a fixed {model.input_width}x{model.input_height} input."
            )
        return model

    # Keep the Python workflow compatible with the original PyTorch weights.
    ultralytics = importlib.import_module("ultralytics")
    return ultralytics.YOLO(model_path, task="detect")


def perform_detection(model, image, tracker: ByteTrackTracker | None = None):
    if isinstance(model, ONNXDetector):
        result = model.predict(image, conf=cfg.AI_conf, iou=0.50, max_det=20)
    else:
        ai_device = str(cfg.AI_device).lower()
        kwargs = dict(
            source=image,
            imgsz=cfg.ai_model_image_size,
            conf=cfg.AI_conf,
            iou=0.50,
            device=cfg.AI_device,
            half="cpu" not in ai_device,
            max_det=20,
            agnostic_nms=False,
            augment=False,
            vid_stride=1,
            visualize=False,
            verbose=False,
            show_boxes=False,
            show_labels=False,
            show_conf=False,
            save=False,
            show=False,
            stream=True,
            cfg="logic/tracker.yaml" if tracker else "logic/game.yaml",
        )
        result = next(model.predict(**kwargs), None)

    if result is None or tracker is None:
        return result

    if isinstance(model, ONNXDetector):
        boxes = result.boxes
        detections = sv.Detections(
            xyxy=boxes.xyxy,
            confidence=boxes.conf,
            class_id=boxes.cls.astype(np.int64),
        )
    else:
        detections = sv.Detections.from_ultralytics(result)
    return tracker.update(detections)


def count_detections(result):
    if result is None:
        return 0
    if isinstance(result, sv.Detections):
        return len(result)
    boxes = getattr(result, "boxes", None)
    return 0 if boxes is None else len(boxes)


def smoke_tracker(tracker):
    """Run ByteTrack association on synthetic detections for the smoke test."""
    for _ in range(3):
        tracked = tracker.update(
            sv.Detections(
                xyxy=np.array([[120.0, 120.0, 200.0, 200.0]], dtype=np.float32),
                confidence=np.array([0.9], dtype=np.float32),
                class_id=np.array([0], dtype=np.int64),
            )
        )
        if not isinstance(tracked, sv.Detections):
            raise RuntimeError("ByteTrack smoke test returned no detections object")


def smoke_test():
    run_checks()
    import tkinter

    from logic.overlay import draw_star, star_points

    first = star_points(50, 50, 0.0)
    later = star_points(50, 50, 0.1)
    if len(first) != 2 or any(len(triangle) != 6 for triangle in first):
        raise RuntimeError("Reticle is not two triangles")
    if first == later:
        raise RuntimeError("Reticle does not rotate")

    try:
        root = tkinter.Tk()
    except tkinter.TclError as exc:
        logger.warning(f"[Smoke] No display for the overlay window: {exc}")
        tkinter.Tcl()
        root = None
    if root is not None:
        root.withdraw()
        try:
            canvas = tkinter.Canvas(root)
            draw_star(canvas, 50, 50, 0.0)
            stars = [item for item in canvas.find_withtag('reticle') if canvas.type(item) == 'polygon']
            if len(stars) != 2:
                raise RuntimeError("Overlay canvas did not draw the reticle")
        finally:
            root.destroy()

    model = load_model()
    sample = np.zeros((cfg.detection_window_height, cfg.detection_window_width, 3), dtype=np.uint8)
    tracker = ByteTrackTracker() if not cfg.disable_tracker else None
    result = perform_detection(model, sample, tracker)
    if result is None:
        raise RuntimeError("ONNX inference smoke test returned no result")

    if isinstance(model, ONNXDetector):
        class_count = model.class_count or 1
        synthetic = np.zeros((1, 601, 4 + class_count), dtype=np.float32)
        synthetic[0, 0, :4] = [model.input_width / 2, model.input_height / 2, 20, 20]
        synthetic[0, 0, 4] = 0.95
        _, scale, pad_x, pad_y = model._preprocess(sample)
        decoded = model._postprocess(
            synthetic, sample.shape[:2], scale, pad_x, pad_y, 0.2, 0.5, 20
        )
        if len(decoded) != 1:
            raise RuntimeError("ONNX post-processing smoke test failed")

    if tracker is not None:
        smoke_tracker(tracker)

    logger.info("[Smoke] ONNX model and detection pipeline loaded and inference completed successfully.")


def init():
    run_checks()
    from logic.capture import capture
    from logic.visual import visuals
    from logic.frame_parser import frameParser
    from logic.hotkeys_watcher import hotkeys_watcher
    from logic.shooting import shooting
    from logic.platform import input_backend
    from logic.status import write_status

    tracker = ByteTrackTracker() if not cfg.disable_tracker else None

    try:
        model = load_model()
    except Exception as exc:
        logger.error(f"An error occurred when loading the AI model:\n{exc}")
        raise SystemExit(1)

    fps = 0.0
    last_frame_at = time.monotonic()
    next_status_at = 0.0

    while True:
        image = capture.get_new_frame()

        if image is None:
            continue

        if cfg.circle_capture:
            image = capture.convert_to_circle(image)

        if hotkeys_watcher.app_pause != 0:
            visuals.clear()
            shooting.shoot(False, False)
            if cfg.show_window or cfg.show_overlay:
                visuals.submit_frame(image)
            continue

        result = perform_detection(model, image, tracker)
        frameParser.parse(result)

        if cfg.show_window or cfg.show_overlay:
            visuals.submit_frame(image)

        # Live status for the launcher window, at most twice a second.
        now = time.monotonic()
        elapsed = now - last_frame_at
        last_frame_at = now
        if elapsed > 0:
            fps = fps * 0.8 + (1 / elapsed) * 0.2
        if now >= next_status_at:
            next_status_at = now + 0.5
            aiming = any(input_backend.is_pressed(name) for name in cfg.hotkey_targeting_list)
            write_status(running=True, fps=round(fps, 1), detections=int(count_detections(result)),
                         aiming=bool(aiming), paused=bool(hotkeys_watcher.app_pause),
                         model=cfg.AI_model_name)


def hold_console_open():
    """Keep the console window visible when the frozen app stops on an error."""
    if not getattr(sys, "frozen", False):
        return
    try:
        input("\nPress Enter to close this window...")
    except (EOFError, RuntimeError):
        pass


def run_worker():
    try:
        init()
    except SystemExit as exc:
        if exc.code not in (0, None):
            hold_console_open()
        raise
    except Exception:
        logger.exception("Aim Trainer stopped after an unexpected error.")
        hold_console_open()
        raise


if __name__ == "__main__":
    if "--smoke-test" in sys.argv[1:]:
        if sys.platform == "win32":
            from logic.ui_panel import self_check
            self_check()
        smoke_test()
    elif "--worker" in sys.argv[1:]:
        run_worker()
    elif sys.platform == "win32":
        from logic.ui_panel import main
        main()
    else:
        run_worker()
