import numpy as np
import supervision as sv

from logic.hotkeys_watcher import hotkeys_watcher
from logic.config_watcher import cfg
from logic.capture import capture
from logic.visual import visuals
from logic.mouse import mouse
from logic.shooting import shooting
from logic.model_classes import HEAD_CLASS_ID, is_head_class


class Target:
    def __init__(self, x, y, w, h, cls):
        self.cls = int(cls)
        self.x = x
        self.y = y if is_head_class(self.cls) else (y - cfg.body_y_offset * h)
        self.w = w
        self.h = h


class FrameParser:
    def __init__(self):
        self._center = None
        self._center_cache_key = None

    def parse(self, result):
        if result is None:
            self._handle_no_detections()
            return

        if isinstance(result, sv.Detections):
            self._process_sv_detections(result)
        else:
            self._process_yolo_detections(result)

    def _process_sv_detections(self, detections):
        if len(detections) > 0:
            if cfg.show_window or cfg.show_overlay:
                visuals.draw_helpers(detections)
            self._handle_target(self.sort_targets(detections))
        else:
            self._handle_no_detections()

    def _process_yolo_detections(self, results):
        frames = (results,) if hasattr(results, "boxes") else results
        processed = False

        for frame in frames:
            processed = True
            boxes = getattr(frame, "boxes", None)
            if boxes is not None and len(boxes) > 0:
                self._handle_target(self.sort_targets(frame))
                self._visualize_frame(frame)
            else:
                self._handle_no_detections()

        if not processed:
            self._handle_no_detections()

    def _handle_target(self, target):
        if target:
            if hotkeys_watcher.clss is None:
                hotkeys_watcher.active_classes()

            if target.cls in hotkeys_watcher.clss:
                mouse.process_data((target.x, target.y, target.w, target.h, target.cls))

    def _visualize_frame(self, frame):
        if cfg.show_window or cfg.show_overlay:
            if cfg.show_boxes or cfg.overlay_show_boxes:
                visuals.draw_helpers(frame.boxes)

            if cfg.show_window and cfg.show_detection_speed:
                speed = frame.speed
                visuals.draw_speed(speed['preprocess'], speed['inference'], speed['postprocess'])

    def _handle_no_detections(self):
        if cfg.show_window or cfg.show_overlay:
            visuals.clear()
        if cfg.auto_shoot or cfg.triggerbot:
            shooting.shoot(False, False)

    @staticmethod
    def _to_numpy(value, dtype):
        if hasattr(value, "detach"):
            value = value.detach()
        if hasattr(value, "cpu"):
            value = value.cpu()
        if hasattr(value, "numpy"):
            value = value.numpy()
        return np.asarray(value, dtype=dtype)

    def sort_targets(self, frame):
        if isinstance(frame, sv.Detections):
            xyxy = self._to_numpy(frame.xyxy, np.float32)
            class_ids = frame.class_id
            classes = (
                self._to_numpy(class_ids, np.int64).reshape(-1)
                if class_ids is not None
                else np.zeros(len(xyxy), dtype=np.int64)
            )
            boxes = self._xyxy_to_xywh(xyxy)
        else:
            detections = frame.boxes
            if detections is None or len(detections) == 0:
                return None
            xywh = getattr(detections, "xywh", None)
            if xywh is None:
                boxes = self._xyxy_to_xywh(self._to_numpy(detections.xyxy, np.float32))
            else:
                boxes = self._to_numpy(xywh, np.float32)
            classes = self._to_numpy(detections.cls, np.int64).reshape(-1)

        if len(classes) == 0:
            return None

        return self._find_nearest_target(boxes, classes)

    @staticmethod
    def _xyxy_to_xywh(xyxy):
        if len(xyxy) == 0:
            return np.empty((0, 4), dtype=np.float32)
        return np.column_stack((
            (xyxy[:, 0] + xyxy[:, 2]) / 2,
            (xyxy[:, 1] + xyxy[:, 3]) / 2,
            xyxy[:, 2] - xyxy[:, 0],
            xyxy[:, 3] - xyxy[:, 1],
        )).astype(np.float32, copy=False)

    def _find_nearest_target(self, boxes, classes):
        center = self._get_center()
        distances_sq = np.sum((boxes[:, :2] - center) ** 2, axis=1)

        if hotkeys_watcher.clss is None:
            hotkeys_watcher.active_classes()
        active_class_ids = hotkeys_watcher.clss or []
        candidate_idxs = np.flatnonzero(np.isin(classes, active_class_ids))
        if candidate_idxs.size == 0:
            return None

        head_candidates = classes[candidate_idxs] == HEAD_CLASS_ID
        if cfg.disable_headshot:
            candidate_idxs = candidate_idxs[~head_candidates]
            if candidate_idxs.size == 0:
                return None
            size_factor = np.maximum(boxes[:, 2] * boxes[:, 3], 1.0)
            distances_sq = distances_sq / size_factor
        elif np.any(head_candidates):
            candidate_idxs = candidate_idxs[head_candidates]

        nearest_idx = candidate_idxs[np.argmin(distances_sq[candidate_idxs])]
        return Target(*boxes[nearest_idx, :4], classes[nearest_idx])

    def _get_center(self):
        key = (capture.screen_x_center, capture.screen_y_center)
        if self._center is None or self._center_cache_key != key:
            self._center = np.asarray(key, dtype=np.float32)
            self._center_cache_key = key
        return self._center

    def update_settings(self):
        self._center = None
        self._center_cache_key = None


frameParser = FrameParser()
