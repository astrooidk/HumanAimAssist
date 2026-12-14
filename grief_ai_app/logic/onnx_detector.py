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
        metadata = self.session.get_modelmeta().custom_metadata_map or {}
        names = metadata.get("names")
        if not names:
            return None
        try:
            parsed = ast.literal_eval(names)
            return len(parsed)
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
        rgb = cv2.cvtColor(padded, cv2.COLOR_BGR2RGB)
        tensor = np.ascontiguousarray(rgb.transpose(2, 0, 1)[None], dtype=np.float32) / 255.0
        return tensor, scale, pad_x, pad_y

    def _postprocess(self, output, original_shape, scale, pad_x, pad_y, conf, iou, max_det):
        predictions = np.asarray(output)
        if predictions.ndim == 3:
            predictions = predictions[0]
        if predictions.ndim != 2:
            raise ValueError(f"Expected a 2D YOLO output after batch removal, got {predictions.shape!r}.")

        # Ultralytics exports YOLOv8 as [features, predictions]; normalize to
        # [predictions, features]. End-to-end exports may already contain NMS.
        if predictions.shape[0] <= 512 and predictions.shape[0] < predictions.shape[1]:
            predictions = predictions.T

        if predictions.shape[0] <= 300 and predictions.shape[1] == 6:
            xyxy = predictions[:, :4].astype(np.float32, copy=True)
            scores = predictions[:, 4].astype(np.float32, copy=False)
            classes = predictions[:, 5].astype(np.int64, copy=False)
            selected = scores >= conf
            xyxy, scores, classes = xyxy[selected], scores[selected], classes[selected]
        else:
            feature_count = predictions.shape[1]
            has_objectness = (
                self.class_count is not None and feature_count == self.class_count + 5
            )
            class_offset = 5 if has_objectness else 4
            if feature_count <= class_offset:
                raise ValueError(f"Unexpected YOLO output shape {predictions.shape!r}.")

            raw_boxes = predictions[:, :4].astype(np.float32, copy=False)
            class_scores = predictions[:, class_offset:].astype(np.float32, copy=False)
            if has_objectness:
                class_scores = class_scores * predictions[:, 4:5]
            classes = np.argmax(class_scores, axis=1).astype(np.int64)
            scores = class_scores[np.arange(len(class_scores)), classes]
            selected = scores >= conf
            raw_boxes, scores, classes = raw_boxes[selected], scores[selected], classes[selected]
            xyxy = np.empty_like(raw_boxes)
            xyxy[:, 0] = raw_boxes[:, 0] - raw_boxes[:, 2] / 2
            xyxy[:, 1] = raw_boxes[:, 1] - raw_boxes[:, 3] / 2
            xyxy[:, 2] = raw_boxes[:, 0] + raw_boxes[:, 2] / 2
            xyxy[:, 3] = raw_boxes[:, 1] + raw_boxes[:, 3] / 2

            # Some ONNX exports use normalized coordinates instead of pixels.
            if xyxy.size and np.max(np.abs(xyxy)) <= 2.0:
                xyxy[:, [0, 2]] *= self.input_width
                xyxy[:, [1, 3]] *= self.input_height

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
        xyxy = xyxy[kept].copy()
        scores = scores[kept]
        classes = classes[kept]

        original_height, original_width = original_shape
        xyxy[:, [0, 2]] = (xyxy[:, [0, 2]] - pad_x) / scale
        xyxy[:, [1, 3]] = (xyxy[:, [1, 3]] - pad_y) / scale
        xyxy[:, [0, 2]] = np.clip(xyxy[:, [0, 2]], 0, original_width)
        xyxy[:, [1, 3]] = np.clip(xyxy[:, [1, 3]], 0, original_height)
        return DetectionBoxes(xyxy, scores, classes)
