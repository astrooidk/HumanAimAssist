import unittest

import numpy as np

from grief_ai_app.logic.onnx_detector import ONNXDetector


class ONNXPostprocessTests(unittest.TestCase):
    def setUp(self):
        self.detector = object.__new__(ONNXDetector)
        self.detector.input_width = 640
        self.detector.input_height = 640
        self.detector.class_count = 2

    def postprocess(self, output, conf=0.2):
        return self.detector._postprocess(output, (320, 320), 2.0, 0.0, 0.0, conf, 0.5, 20)

    def test_small_end_to_end_detection_is_not_transposed(self):
        output = np.asarray([[[320, 320, 100, 120, 0.9, 0]]], dtype=np.float32)
        boxes = self.postprocess(output)

        self.assertEqual(len(boxes), 1)
        np.testing.assert_allclose(boxes.xyxy[0], [135, 130, 185, 190])
        self.assertAlmostEqual(float(boxes.conf[0]), 0.9)
        self.assertEqual(int(boxes.cls[0]), 0)

    def test_empty_output_is_a_valid_empty_result(self):
        output = np.empty((1, 0, 6), dtype=np.float32)
        boxes = self.postprocess(output)

        self.assertEqual(len(boxes), 0)
        self.assertEqual(boxes.xyxy.shape, (0, 4))

    def test_nonfinite_and_degenerate_boxes_are_discarded(self):
        output = np.asarray([[
            [320, 320, 100, 120, 0.9, 0],
            [320, 320, 0, 120, 0.95, 0],
            [np.nan, 320, 100, 120, 0.99, 0],
            [320, 320, 100, 120, np.nan, 0],
            [320, 320, 100, 120, 0.99, np.nan],
            [320, 320, 100, 120, 0.99, 9],
        ]], dtype=np.float32)
        boxes = self.postprocess(output)

        self.assertEqual(len(boxes), 1)
        np.testing.assert_allclose(boxes.xyxy[0], [135, 130, 185, 190])

    def test_confidence_threshold_filters_candidates(self):
        output = np.asarray([[
            [320, 320, 100, 120, 0.19, 0],
            [320, 320, 80, 90, 0.9, 1],
        ]], dtype=np.float32)
        boxes = self.postprocess(output, conf=0.2)

        self.assertEqual(len(boxes), 1)
        self.assertEqual(int(boxes.cls[0]), 1)


if __name__ == "__main__":
    unittest.main()
