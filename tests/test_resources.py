import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from grief_ai_app.logic.resources import ensure_runtime_config, resource_path


class ResourcePathTests(unittest.TestCase):
    def setUp(self):
        self.original_cwd = Path.cwd()
        self.temporary = tempfile.TemporaryDirectory()
        self.root = Path(self.temporary.name)
        self.external = self.root / "app"
        self.bundle = self.root / "bundle"
        self.external.mkdir()
        self.bundle.mkdir()
        os.chdir(self.external)
        self.bundle_patch = patch.object(sys, "_MEIPASS", str(self.bundle), create=True)
        self.bundle_patch.start()

    def tearDown(self):
        os.chdir(self.original_cwd)
        self.bundle_patch.stop()
        self.temporary.cleanup()

    def test_resolves_bundled_assets_when_not_external(self):
        asset = self.bundle / "models" / "detector.onnx"
        asset.parent.mkdir()
        asset.write_bytes(b"model")

        self.assertEqual(resource_path("models/detector.onnx"), asset)

    def test_external_asset_overrides_bundled_default(self):
        external_asset = self.external / "models" / "detector.onnx"
        external_asset.parent.mkdir()
        external_asset.write_bytes(b"custom")
        bundled_asset = self.bundle / "models" / "detector.onnx"
        bundled_asset.parent.mkdir()
        bundled_asset.write_bytes(b"default")

        self.assertEqual(resource_path("models/detector.onnx"), external_asset)

    def test_config_is_copied_once_beside_the_executable(self):
        bundled_config = self.bundle / "config.ini"
        bundled_config.write_text("model = bundled\n", encoding="utf-8")
        destination = ensure_runtime_config()
        self.assertEqual(destination.read_text(encoding="utf-8"), "model = bundled\n")

        destination.write_text("model = user\n", encoding="utf-8")
        ensure_runtime_config()
        self.assertEqual(destination.read_text(encoding="utf-8"), "model = user\n")


if __name__ == "__main__":
    unittest.main()
