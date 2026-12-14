from __future__ import annotations

import importlib
import os
import sys

import numpy as np

if getattr(sys, "frozen", False):
    os.chdir(os.path.dirname(sys.executable))

from logic.config_watcher import cfg
from logic.checks import run_checks
from logic.logger import logger
from logic.onnx_detector import ONNXDetector


def load_model():
    model_path = os.path.join("models", cfg.AI_model_name)
    if cfg.AI_model_name.lower().endswith(".onnx"):
        return ONNXDetector(model_path)

    # Keep the source-run workflow compatible with .pt weights without making
    # Ultralytics/PyTorch a dependency of the small frozen ONNX release.
    ultralytics = importlib.import_module("ultralytics")
    return ultralytics.YOLO(model_path, task="detect")


def load_tracker():
    if cfg.disable_tracker:
        return None, None

    try:
        supervision = importlib.import_module("supervision")
        tracker_module = importlib.import_module("trackers")
        return tracker_module.ByteTrackTracker(), supervision
    except Exception as exc:
        logger.warning(f"[Tracker] Optional tracker is unavailable; continuing without it: {exc}")
        return None, None


def perform_detection(model, image, tracker=None, supervision=None):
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
        detections = supervision.Detections(
            xyxy=boxes.xyxy,
            confidence=boxes.conf,
            class_id=boxes.cls.astype(np.int64),
        )
    else:
        detections = supervision.Detections.from_ultralytics(result)
    return tracker.update(detections)


def smoke_test():
    run_checks()
    model = load_model()
    sample = np.zeros((cfg.detection_window_height, cfg.detection_window_width, 3), dtype=np.uint8)
    result = perform_detection(model, sample)
    count = len(result.boxes) if result is not None else 0

    if isinstance(model, ONNXDetector):
        class_count = model.class_count or 1
        feature_count = 4 + class_count
        synthetic = np.zeros((1, 601, feature_count), dtype=np.float32)
        synthetic[0, :, 0] = model.input_width / 2
        synthetic[0, :, 1] = model.input_height / 2
        synthetic[0, :, 2:4] = 10
        synthetic[0, 0, 4] = 0.95
        _, scale, pad_x, pad_y = model._preprocess(sample)
        decoded = model._postprocess(
            synthetic, sample.shape[:2], scale, pad_x, pad_y, 0.2, 0.5, 20
        )
        if len(decoded) != 1:
            raise RuntimeError("ONNX post-processing smoke test failed")

    logger.info(f"[Smoke] Model loaded and inference completed successfully ({count} detections).")


def init():
    run_checks()
    from logic.capture import capture
    from logic.visual import visuals
    from logic.frame_parser import frameParser
    from logic.hotkeys_watcher import hotkeys_watcher
    from logic.shooting import shooting

    tracker, supervision = load_tracker()

    try:
        model = load_model()
    except Exception as exc:
        logger.error(f"An error occurred when loading the AI model:\n{exc}")
        raise SystemExit(1)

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

        result = perform_detection(model, image, tracker, supervision)
        frameParser.parse(result)

        if cfg.show_window or cfg.show_overlay:
            visuals.submit_frame(image)


if __name__ == "__main__":
    if "--smoke-test" in sys.argv[1:]:
        smoke_test()
    else:
        init()
