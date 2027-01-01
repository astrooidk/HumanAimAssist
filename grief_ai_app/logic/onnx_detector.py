import ast
import time

import cv2
import numpy as np
import onnxruntime as ort


class DetectionBoxes:
    def __init__(self, xyxy, confidence, class_ids):
        self.xyxy = np.asarray(xyxy, dtype=np.float32).reshape(-1, 4)
        self.conf = np.asarray(confidence, dtype=np.float32).reshape(-1)
        self.cls = np.asarray(class_ids, dtype=np.float32).reshape(-1)

    @property
    def xywh(self):
        if len(self.xyxy) == 0:
            return np.empty((0, 4), dtype=np.float32)
        return np.column_stack((
            (self.xyxy[:, 0] + self.xyxy[:, 2]) / 2,
            (self.xyxy[:, 1] + self.xyxy[:, 3]) / 2,
            self.xyxy[:, 2] - self.xyxy[:, 0],
            self.xyxy[:, 3] - self.xyxy[:, 1],
        )).astype(np.float32, copy=False)

    def __len__(self):
        return len(self.xyxy)


class DetectionResult:
    def __init__(self, boxes, speed):
        self.boxes = boxes
        self.speed = speed


class ONNXDetector:
    def __init__(self, model_path):
        options = ort.SessionOptions()
        options.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_ALL
        self.session = ort.InferenceSession(
            model_path,
            sess_options=options,
            providers=["CPUExecutionProvider"],
        )
        self.input = self.session.get_inputs()[0]
        self.output_name = self.session.get_outputs()[0].name
        self.input_height, self.input_width = self._input_size(self.input.shape)
        self.class_count = self._read_class_count()

    @staticmethod
    def _input_size(shape):
        if len(shape) != 4:
            raise ValueError(f"Expected a 4D YOLO ONNX input, got {shape!r}.")
        height = shape[2] if isinstance(shape[2], int) else 640
        width = shape[3] if isinstance(shape[3], int) else 640
        return int(height), int(width)

    def _read_class_count(self):
        names = (self.session.get_modelmeta().custom_metadata_map or {}).get("names")
        if not names:
            return None
        try:
            return len(ast.literal_eval(names))
        except (ValueError, SyntaxError, TypeError):
            return None

    def predict(self, image, conf=0.2, iou=0.5, max_det=20):
        start = time.perf_counter()
        tensor, scale, pad_x, pad_y = self._preprocess(image)
        preprocess_ms = (time.perf_counter() - start) * 1000

        inference_start = time.perf_counter()
        output = self.session.run([self.output_name], {self.input.name: tensor})[0]
        inference_ms = (time.perf_counter() - inference_start) * 1000

        postprocess_start = time.perf_counter()
        boxes = self._postprocess(output, image.shape[:2], scale, pad_x, pad_y, conf, iou, max_det)
        postprocess_ms = (time.perf_counter() - postprocess_start) * 1000
        return DetectionResult(boxes, {
            "preprocess": preprocess_ms,
            "inference": inference_ms,
            "postprocess": postprocess_ms,
        })

    def _preprocess(self, image):
        height, width = image.shape[:2]
        scale = min(self.input_width / width, self.input_height / height)
        resized_width = max(1, int(round(width * scale)))
        resized_height = max(1, int(round(height * scale)))
        pad_x = (self.input_width - resized_width) / 2
        pad_y = (self.input_height - resized_height) / 2

        resized = cv2.resize(image, (resized_width, resized_height), interpolation=cv2.INTER_LINEAR)
        left = int(round(pad_x - 0.1))
        right = self.input_width - resized_width - left
        top = int(round(pad_y - 0.1))
        bottom = self.input_height - resized_height - top
        padded = cv2.copyMakeBorder(
            resized,
            top,
            bottom,
            left,
            right,
            cv2.BORDER_CONSTANT,
            value=(114, 114, 114),
        )
        # Letterboxed BGR -> RGB -> /255 -> NCHW in a single buffer.
        tensor = cv2.dnn.blobFromImage(
            padded,
            1.0 / 255.0,
            (self.input_width, self.input_height),
            swapRB=True,
            crop=False,
        )
        return tensor, scale, pad_x, pad_y

    def _postprocess(self, output, original_shape, scale, pad_x, pad_y, conf, iou, max_det):
        if not np.isfinite(conf) or not 0.0 <= conf <= 1.0:
            raise ValueError("Confidence threshold must be between 0 and 1.")
        if not np.isfinite(iou) or not 0.0 <= iou <= 1.0:
            raise ValueError("IoU threshold must be between 0 and 1.")
        if max_det <= 0:
            raise ValueError("max_det must be greater than zero.")
        if not np.isfinite(scale) or scale <= 0:
            raise ValueError("Letterbox scale must be finite and greater than zero.")

        predictions = np.asarray(output, dtype=np.float32)
        if predictions.ndim == 3:
            predictions = predictions[0]
        if predictions.ndim != 2:
            raise ValueError(f"Expected a 2D YOLO output after batch removal, got {predictions.shape!r}.")
        if predictions.size == 0:
            return DetectionBoxes([], [], [])

        # Exported YOLOv8 models are usually [features, predictions], while
        # end-to-end exports can return [detections, 6]. Do not transpose a
        # small [N, 6] result just because N is less than six.
        end_to_end_output = predictions.shape[1] == 6 and predictions.shape[0] <= 300
        if not end_to_end_output and predictions.shape[0] <= 512 and predictions.shape[0] < predictions.shape[1]:
            predictions = predictions.T
            end_to_end_output = predictions.shape[1] == 6 and predictions.shape[0] <= 300

        if end_to_end_output:
            xyxy = predictions[:, :4].copy()
            scores = predictions[:, 4].copy()
            raw_classes = predictions[:, 5]
            valid_classes = np.isfinite(raw_classes) & (raw_classes >= 0)
            valid_classes &= np.equal(raw_classes, np.floor(np.where(np.isfinite(raw_classes), raw_classes, 0)))
            if self.class_count is not None:
                valid_classes &= raw_classes < self.class_count
            classes = np.where(valid_classes, raw_classes, -1).astype(np.int64)
        else:
            feature_count = predictions.shape[1]
            has_objectness = self.class_count is not None and feature_count == self.class_count + 5
            class_offset = 5 if has_objectness else 4
            if feature_count <= class_offset:
                raise ValueError(f"Unexpected YOLO output shape {predictions.shape!r}.")
            if self.class_count is not None and feature_count not in (self.class_count + 4, self.class_count + 5):
                raise ValueError(f"YOLO output has {feature_count} features, but model metadata describes {self.class_count} classes.")

            raw_boxes = predictions[:, :4]
            class_scores = predictions[:, class_offset:]
            if has_objectness:
                class_scores = class_scores * predictions[:, 4:5]
            classes = np.argmax(class_scores, axis=1).astype(np.int64)
            scores = class_scores[np.arange(len(class_scores)), classes]
            xyxy = np.empty_like(raw_boxes)
            xyxy[:, 0] = raw_boxes[:, 0] - raw_boxes[:, 2] / 2
            xyxy[:, 1] = raw_boxes[:, 1] - raw_boxes[:, 3] / 2
            xyxy[:, 2] = raw_boxes[:, 0] + raw_boxes[:, 2] / 2
            xyxy[:, 3] = raw_boxes[:, 1] + raw_boxes[:, 3] / 2

            if xyxy.size and np.max(np.abs(xyxy)) <= 2.0:
                xyxy[:, [0, 2]] *= self.input_width
                xyxy[:, [1, 3]] *= self.input_height

        valid = np.all(np.isfinite(xyxy), axis=1)
        valid &= np.isfinite(scores) & (scores >= conf) & (scores <= 1.0)
        valid &= classes >= 0
        if self.class_count is not None:
            valid &= classes < self.class_count
        xyxy, scores, classes = xyxy[valid], scores[valid], classes[valid]
        if len(scores) == 0:
            return DetectionBoxes([], [], [])

        original_height, original_width = original_shape
        xyxy[:, [0, 2]] = (xyxy[:, [0, 2]] - pad_x) / scale
        xyxy[:, [1, 3]] = (xyxy[:, [1, 3]] - pad_y) / scale
        xyxy[:, [0, 2]] = np.clip(xyxy[:, [0, 2]], 0, original_width)
        xyxy[:, [1, 3]] = np.clip(xyxy[:, [1, 3]], 0, original_height)
        valid = (xyxy[:, 2] > xyxy[:, 0]) & (xyxy[:, 3] > xyxy[:, 1])
        xyxy, scores, classes = xyxy[valid], scores[valid], classes[valid]
        if len(scores) == 0:
            return DetectionBoxes([], [], [])

        kept = []
        for class_id in np.unique(classes):
            class_indices = np.flatnonzero(classes == class_id)
            class_boxes = [
                [float(x1), float(y1), float(x2 - x1), float(y2 - y1)]
                for x1, y1, x2, y2 in xyxy[class_indices]
            ]
            indices = cv2.dnn.NMSBoxes(
                class_boxes,
                scores[class_indices].astype(float).tolist(),
                float(conf),
                float(iou),
            )
            if len(indices):
                kept.extend(class_indices[np.asarray(indices).reshape(-1)].tolist())

        if not kept:
            return DetectionBoxes([], [], [])

        kept = np.asarray(kept, dtype=np.int64)
        kept = kept[np.argsort(scores[kept])[::-1][:max_det]]
        return DetectionBoxes(xyxy[kept], scores[kept], classes[kept])
