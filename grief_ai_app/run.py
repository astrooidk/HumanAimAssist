from __future__ import annotations

import os
import sys

if getattr(sys, "frozen", False):
    os.chdir(os.path.dirname(sys.executable))

import numpy as np
from ultralytics import YOLO
import torch
import supervision as sv
from trackers import ByteTrackTracker

from logic.config_watcher import cfg
from logic.checks import run_checks
from logic.logger import logger


@torch.inference_mode()
def perform_detection(model, image, tracker: ByteTrackTracker | None = None):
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
    )

    kwargs["cfg"] = "logic/tracker.yaml" if tracker else "logic/game.yaml"

    results = model.predict(**kwargs)

    if tracker:
        for res in results:
            detections = sv.Detections.from_ultralytics(res)
            return tracker.update(detections)
    else:
        return next(results, None)


def smoke_test():
    run_checks()
    import tkinter

    tkinter.Tcl()
    model = YOLO(f"models/{cfg.AI_model_name}", task="detect")
    sample = np.zeros((cfg.detection_window_height, cfg.detection_window_width, 3), dtype=np.uint8)
    tracker = ByteTrackTracker() if not cfg.disable_tracker else None
    result = perform_detection(model, sample, tracker)
    if result is None:
        raise RuntimeError("PyTorch inference smoke test returned no result")
    logger.info("[Smoke] PyTorch model and detection pipeline loaded and inference completed successfully.")


def init():
    run_checks()
    from logic.capture import capture
    from logic.visual import visuals
    from logic.frame_parser import frameParser
    from logic.hotkeys_watcher import hotkeys_watcher
    from logic.shooting import shooting

    tracker = ByteTrackTracker() if not cfg.disable_tracker else None

    try:
        model = YOLO(f"models/{cfg.AI_model_name}", task="detect")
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

        result = perform_detection(model, image, tracker)
        frameParser.parse(result)

        if cfg.show_window or cfg.show_overlay:
            visuals.submit_frame(image)


if __name__ == "__main__":
    if "--smoke-test" in sys.argv[1:]:
        smoke_test()
    else:
        init()
