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
    def __init__(self, x, y, w, h, cls, detection_index=None, tracker_id=None):
        self.cls = int(cls)
        self.x = x
        self.y = y if is_head_class(self.cls) else (y - cfg.body_y_offset * h)
        self.w = w
        self.h = h
        self.detection_index = detection_index
        self.tracker_id = tracker_id


class FrameParser:
    def __init__(self):
        self._center = None
        self._center_cache_key = None
        self._locked_tracker_id = None
        self.target_available = False

    def parse(self, result):
        self.target_available = False
        if result is None:
            self._handle_no_detections()
            return False

        if isinstance(result, sv.Detections):
            self._process_sv_detections(result)
        else:
            self._process_yolo_detections(result)
        return self.target_available

    def deactivate(self):
        self.target_available = False
        self._locked_tracker_id = None
        mouse.deactivate()

    def _process_sv_detections(self, detections):
        if len(detections) > 0:
            target = self.sort_targets(detections)
            if cfg.show_window or cfg.show_overlay:
                visuals.draw_helpers(detections, target.detection_index if target else None)
            self.target_available = self._handle_target(target)
        else:
            self._handle_no_detections()

    def _process_yolo_detections(self, results):
        frames = (results,) if hasattr(results, "boxes") else results
        processed = False

        for frame in frames:
            processed = True
            boxes = getattr(frame, "boxes", None)
            if boxes is not None and len(boxes) > 0:
                target = self.sort_targets(frame)
                self.target_available = self._handle_target(target)
                self._visualize_frame(frame, target.detection_index if target else None)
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
                return True
        mouse.deactivate()
        return False

    def _visualize_frame(self, frame, selected_index=None):
        if cfg.show_window or cfg.show_overlay:
            if cfg.show_boxes or cfg.overlay_show_boxes:
                visuals.draw_helpers(frame.boxes, selected_index)

            if cfg.show_window and cfg.show_detection_speed:
                speed = frame.speed
                visuals.draw_speed(speed['preprocess'], speed['inference'], speed['postprocess'])

    def _handle_no_detections(self):
        if cfg.show_window or cfg.show_overlay:
            visuals.clear()
        mouse.deactivate()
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
        tracker_ids = None
        if isinstance(frame, sv.Detections):
            xyxy = self._to_numpy(frame.xyxy, np.float32)
            class_ids = frame.class_id
            classes = (
                self._to_numpy(class_ids, np.int64).reshape(-1)
                if class_ids is not None
                else np.zeros(len(xyxy), dtype=np.int64)
            )
            raw_tracker_ids = getattr(frame, "tracker_id", None)
            if raw_tracker_ids is not None:
                tracker_ids = self._to_numpy(raw_tracker_ids, np.int64).reshape(-1)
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

        return self._find_nearest_target(boxes, classes, tracker_ids)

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

    def _find_nearest_target(self, boxes, classes, tracker_ids=None):
        center = self._get_center()

        if hotkeys_watcher.clss is None:
            hotkeys_watcher.active_classes()
        active_class_ids = hotkeys_watcher.clss or []
        candidate_idxs = np.flatnonzero(np.isin(classes, active_class_ids))
        if candidate_idxs.size == 0:
            self._locked_tracker_id = None
            return None

        # Nearest to the configured aim point, not the raw box centre.
        aim_points = self._aim_points(boxes, classes)
        distances_sq = np.sum((aim_points - center) ** 2, axis=1)

        # aim_radius = 0 keeps the whole detection window eligible.
        aim_radius = int(getattr(cfg, "aim_radius", 0))
        if aim_radius > 0:
            within = distances_sq <= float(aim_radius) ** 2
            candidate_idxs = candidate_idxs[within[candidate_idxs]]
            if candidate_idxs.size == 0:
                self._locked_tracker_id = None
                return None

        bodies = candidate_idxs[classes[candidate_idxs] != HEAD_CLASS_ID]
        heads = candidate_idxs[classes[candidate_idxs] == HEAD_CLASS_ID]
        target_idxs = bodies if cfg.disable_headshot or bodies.size else heads
        if target_idxs.size == 0:
            self._locked_tracker_id = None
            return None

        if cfg.mouse_lock_target and tracker_ids is not None and len(tracker_ids) == len(classes):
            if self._locked_tracker_id is not None:
                locked = target_idxs[tracker_ids[target_idxs] == self._locked_tracker_id]
                if locked.size:
                    target_idxs = locked
                else:
                    self._locked_tracker_id = None

        nearest_idx = target_idxs[np.argmin(distances_sq[target_idxs])]
        if not cfg.disable_headshot:
            nearest_idx = self._prefer_head(boxes, heads, nearest_idx)

        track_id = None
        if tracker_ids is not None and len(tracker_ids) == len(classes):
            candidate_id = int(tracker_ids[nearest_idx])
            track_id = candidate_id if candidate_id >= 0 else None
        self._locked_tracker_id = track_id if cfg.mouse_lock_target else None
        return Target(*boxes[nearest_idx, :4], classes[nearest_idx], nearest_idx, track_id)

    @staticmethod
    def _aim_points(boxes, classes):
        points = boxes[:, :2].astype(np.float32, copy=True)
        heads = np.array([is_head_class(cls) for cls in classes], dtype=bool)
        points[:, 1] -= np.where(heads, 0.0, cfg.body_y_offset * boxes[:, 3])
        return points

    @staticmethod
    def _prefer_head(boxes, heads, body_idx):
        # Aim at the head belonging to the closest body rather than at whatever
        # head happens to be closest, which can belong to another player.
        if heads.size == 0:
            return body_idx
        body = boxes[body_idx]
        inside = np.abs(boxes[heads, 0] - body[0]) <= body[2] / 2
        inside &= np.abs(boxes[heads, 1] - body[1]) <= body[3] / 2
        candidates = heads[inside]
        return body_idx if candidates.size == 0 else candidates[0]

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
