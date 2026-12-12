"""Unit tests for the pure logic in grief_ai.py (no Windows/OpenCV/Tk needed).

Run:  python -m unittest discover -s tests -v
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

import grief_ai as aa


def settings(**overrides):
    return aa.clamp_settings(overrides)


class TestClampSettings(unittest.TestCase):
    def test_defaults_when_empty_or_garbage(self):
        self.assertEqual(settings(), aa.DEFAULTS)
        self.assertEqual(aa.clamp_settings(None), aa.DEFAULTS)
        self.assertEqual(aa.clamp_settings("nope"), aa.DEFAULTS)
        self.assertEqual(aa.clamp_settings([1, 2]), aa.DEFAULTS)

    def test_unknown_keys_dropped(self):
        out = settings(bogus_key=123, speed=20.0)
        self.assertNotIn("bogus_key", out)
        self.assertEqual(out["speed"], 20.0)

    def test_numeric_clamping(self):
        out = settings(conf=9.9, fov=10, speed=-5, aim_h=3.0)
        self.assertEqual(out["conf"], 0.95)
        self.assertEqual(out["fov"], 120)
        self.assertEqual(out["speed"], 0.5)
        self.assertEqual(out["aim_h"], 1.0)

    def test_string_numbers_coerced(self):
        out = settings(speed="12.5", fov="800")
        self.assertEqual(out["speed"], 12.5)
        self.assertEqual(out["fov"], 800)

    def test_bad_types_fall_back(self):
        out = settings(speed="fast", conf=None)
        self.assertEqual(out["speed"], aa.DEFAULTS["speed"])
        self.assertEqual(out["conf"], aa.DEFAULTS["conf"])

    def test_bad_enum_falls_back(self):
        out = settings(engine="Banana", backend=42)
        self.assertEqual(out["engine"], "AUTO")
        self.assertEqual(out["backend"], aa.DEFAULTS["backend"])

    def test_imgsz_snapped_to_multiple_of_32(self):
        self.assertEqual(settings(imgsz=416)["imgsz"], 416)
        self.assertEqual(settings(imgsz=400)["imgsz"], 416)
        self.assertEqual(settings(imgsz=9999)["imgsz"], 1280)
        self.assertEqual(aa.snap32(100), 224)

    def test_target_fps_adjustable(self):
        # The user-facing FPS control: in-range values pass through, out-of-
        # range values clamp, and 0 (No cap) is preserved rather than coerced.
        for fps in (15, 30, 60, 120, 144, 240, 300):
            self.assertEqual(settings(target_fps=fps)["target_fps"], fps)
        self.assertEqual(settings(target_fps=0)["target_fps"], 0)
        self.assertEqual(settings(target_fps=9999)["target_fps"], 300)
        self.assertEqual(settings(target_fps=-50)["target_fps"], 0)
        self.assertEqual(settings(target_fps="90")["target_fps"], 90)
        self.assertIn(0, aa.FPS_PRESETS)  # "No cap" preset exists

    def test_fps_frame_budget(self):
        self.assertAlmostEqual(aa.fps_frame_budget(60), 1.0 / 60)
        self.assertAlmostEqual(aa.fps_frame_budget(30), 1.0 / 30)
        self.assertIsNone(aa.fps_frame_budget(0))      # no cap
        self.assertIsNone(aa.fps_frame_budget(None))   # no cap
        self.assertIsNone(aa.fps_frame_budget("fast"))
        # Oversized values are clamped to the validated maximum.
        self.assertAlmostEqual(aa.fps_frame_budget(9999), 1.0 / 300)

    def test_old_profile_missing_new_keys_upgrades(self):
        old = {"speed": 30.0, "fov": 500}  # v1-era profile
        out = aa.clamp_settings(old)
        self.assertEqual(out["speed"], 30.0)
        self.assertEqual(out["predict_ms"], aa.DEFAULTS["predict_ms"])
        self.assertEqual(out["target_fps"], aa.DEFAULTS["target_fps"])


class TestTracks(unittest.TestCase):
    def det(self, x, y, w=40, h=100, conf=0.9, cls="person"):
        return aa.Detection(x, y, x + w, y + h, conf, cls)

    def test_iou(self):
        a = self.det(0, 0)
        self.assertAlmostEqual(aa.iou(a, a), 1.0)
        self.assertAlmostEqual(aa.iou(a, self.det(1000, 1000)), 0.0)
        self.assertGreater(aa.iou(a, self.det(10, 0)), 0.3)

    def test_id_stable_across_frames(self):
        dets = [self.det(100, 100)]
        tracks = aa.update_tracks([], dets, 1.0, 0.5, 0.3, 0.12)
        first = tracks[0].tid
        tracks = aa.update_tracks(tracks, [self.det(105, 100)], 1.016, 0.5, 0.3, 0.12)
        self.assertEqual(tracks[0].tid, first)
        self.assertTrue(tracks[0].fresh)

    def test_id_stable_when_detection_order_swaps(self):
        tracks = aa.update_tracks([], [self.det(100, 100), self.det(400, 100)],
                                  1.0, 0.5, 0.3, 0.12)
        left_id = min(tracks, key=lambda t: t.aim_x).tid
        right_id = max(tracks, key=lambda t: t.aim_x).tid
        tracks = aa.update_tracks(tracks, [self.det(405, 100), self.det(105, 100)],
                                  1.016, 0.5, 0.3, 0.12)
        self.assertEqual(min(tracks, key=lambda t: t.aim_x).tid, left_id)
        self.assertEqual(max(tracks, key=lambda t: t.aim_x).tid, right_id)

    def test_new_detection_gets_new_id(self):
        tracks = aa.update_tracks([], [self.det(100, 100)], 1.0, 0.5, 0.3, 0.12)
        tracks = aa.update_tracks(tracks, [self.det(100, 100), self.det(600, 100)],
                                  1.016, 0.5, 0.3, 0.12)
        self.assertEqual(len(tracks), 2)
        self.assertNotEqual(tracks[0].tid, tracks[1].tid)

    def test_grace_period_then_prune(self):
        tracks = aa.update_tracks([], [self.det(100, 100)], 1.0, 0.5, 0.3, 0.12)
        tracks = aa.update_tracks(tracks, [], 1.05, 0.5, 0.3, 0.12)
        self.assertEqual(len(tracks), 1)
        self.assertFalse(tracks[0].fresh)  # coasting
        tracks = aa.update_tracks(tracks, [], 1.20, 0.5, 0.3, 0.12)
        self.assertEqual(len(tracks), 0)

    def test_velocity_estimated_and_capped(self):
        tracks = aa.update_tracks([], [self.det(100, 100)], 1.0, 0.5, 0.3, 0.12)
        # Move 60px in 16ms -> raw velocity 3750 px/s (above the 2500 cap),
        # blended 35% into the track and clamped inside update_tracks.
        tracks = aa.update_tracks(tracks, [self.det(160, 100)], 1.016, 0.5, 0.3, 0.12)
        self.assertEqual(len(tracks), 1)
        self.assertLessEqual(abs(tracks[0].vx), 2500.0)
        self.assertGreater(tracks[0].vx, 0)


class TestChooseTrack(unittest.TestCase):
    def mk(self, tid, ax, ay, conf=0.9, area=4000):
        d = aa.Detection(0, 0, 10, area / 10, conf, "person")
        return aa.Track(tid=tid, det=d, aim_x=ax, aim_y=ay, last_seen=0.0)

    def test_nearest(self):
        tracks = [self.mk(1, 900, 500), self.mk(2, 510, 500)]
        pick = aa.choose_track(tracks, 500, 500, "Nearest to crosshair", None)
        self.assertEqual(pick.tid, 2)

    def test_stick_to_first_seen(self):
        tracks = [self.mk(1, 510, 500), self.mk(2, 505, 500)]
        pick = aa.choose_track(tracks, 500, 500, "Stick to first seen", 1)
        self.assertEqual(pick.tid, 1)

    def test_stick_falls_back_when_locked_gone(self):
        tracks = [self.mk(2, 505, 500)]
        pick = aa.choose_track(tracks, 500, 500, "Stick to first seen", 99)
        self.assertEqual(pick.tid, 2)

    def test_empty(self):
        self.assertIsNone(aa.choose_track([], 0, 0, "Nearest to crosshair", None))


class TestMovement(unittest.TestCase):
    def simulate(self, st, start=(960, 540), goal=(1200, 600), tid=1, seconds=1.5):
        mc = aa.MovementController()
        x, y = start
        dt = 1.0 / 60.0
        steps = int(seconds / dt)
        dists = []
        for _ in range(steps):
            sx, sy, dist = mc.step(x, y, goal[0], goal[1], tid, dt, st)
            x += sx
            y += sy
            dists.append(dist)
        return x, y, dists

    def test_reaches_goal(self):
        x, y, _ = self.simulate(settings(deadzone=3.0))
        self.assertLess(abs(x - 1200), 12)
        self.assertLess(abs(y - 600), 12)

    def test_deadzone_produces_no_movement(self):
        mc = aa.MovementController()
        sx, sy, dist = mc.step(1000, 500, 1002, 500, 1, 1 / 60,
                               settings(deadzone=5.0))
        self.assertEqual((sx, sy), (0.0, 0.0))
        self.assertEqual(dist, 2.0)

    def test_step_capped(self):
        mc = aa.MovementController()
        st = settings(speed=60.0, smoothness=0.0, max_step=20.0, shake=0.0)
        sx, sy, _ = mc.step(0, 0, 1500, 0, 1, 1 / 60, st)
        self.assertLessEqual(abs(sx), 20.0 + 1e-9)

    def test_dt_independence(self):
        # Same start/goal at 30 FPS vs 120 FPS should land in a similar place
        # after the same simulated time (no 4x difference like a fixed gain).
        def run(fps):
            mc = aa.MovementController()
            x, y = 0.0, 0.0
            dt = 1.0 / fps
            for _ in range(int(0.5 * fps)):
                sx, sy, _ = mc.step(x, y, 600, 0, 1, dt,
                                    settings(shake=0.0, bezier=0.0, overshoot=0.0))
                x += sx
                y += sy
            return x
        x30, x120 = run(30), run(120)
        self.assertGreater(x30, 300)
        self.assertLess(abs(x30 - x120), 120)

    def test_new_track_resets_state(self):
        mc = aa.MovementController()
        st = settings(overshoot=0.0)
        mc.step(0, 0, 500, 0, track_id=1, dt=1 / 60, st=st)
        self.assertIsNotNone(mc.smoothed)
        first_smoothed = mc.smoothed[0]
        self.assertGreater(first_smoothed, 0)
        mc.step(0, 0, 500, 0, track_id=2, dt=1 / 60, st=st)
        self.assertEqual(mc.track_id, 2)
        # Smoothed point restarted at the cursor for the new acquisition, so
        # one step toward the same goal lands at the same place as the first.
        self.assertAlmostEqual(mc.smoothed[0], first_smoothed, places=6)

    def test_overshoot_settles_on_goal(self):
        x, y, _ = self.simulate(settings(overshoot=0.3, settle=True,
                                         deadzone=2.0, shake=0.0),
                                seconds=2.0)
        self.assertLess(abs(x - 1200), 10)
        self.assertLess(abs(y - 600), 10)


class TestProfileStore(unittest.TestCase):
    def test_roundtrip_and_migration(self):
        import json
        import tempfile
        with tempfile.TemporaryDirectory() as td:
            path = os.path.join(td, "profiles.json")
            last = os.path.join(td, "last.txt")
            with open(path, "w", encoding="utf-8") as fh:
                json.dump({"Mine": {"speed": 33.0, "conf": 2.0}}, fh)
            store = aa.ProfileStore(path=path, last_path=last)
            self.assertEqual(store.profiles["Mine"]["speed"], 33.0)
            self.assertEqual(store.profiles["Mine"]["conf"], 0.95)  # clamped
            self.assertIn("predict_ms", store.profiles["Mine"])     # upgraded
            store.save(store.profiles, "Mine")
            with open(path, encoding="utf-8") as fh:
                data = json.load(fh)
            self.assertIn("Mine", data)
            self.assertIn("Default", data)
            with open(last, encoding="utf-8") as fh:
                self.assertEqual(fh.read().strip(), "Mine")


class TestMonitorChoice(unittest.TestCase):
    def test_picks_containing_monitor(self):
        mons = [{"left": 0, "top": 0, "width": 1920, "height": 1080},
                {"left": 1920, "top": 0, "width": 2560, "height": 1440},
                {"left": -1920, "top": 0, "width": 1920, "height": 1080}]
        self.assertEqual(aa.choose_monitor(mons, 2500, 100)["width"], 2560)
        self.assertEqual(aa.choose_monitor(mons, -100, 100)["left"], -1920)
        self.assertEqual(aa.choose_monitor([], 0, 0)["width"], 1920)


class TestYoloClasses(unittest.TestCase):
    """_wanted_classes must cope with COCO and with a custom-trained model
    whose class names/label count differ from the stock yolov8n."""

    def detector(self, names):
        d = aa.YoloDetector("sunxds_0.8.0.pt")
        d.names = names
        return d

    def test_stock_coco_person_only(self):
        # A COCO-sized (80-class) label set: person only, or person+vehicles.
        coco = {0: "person", 1: "bicycle", 2: "car", 3: "motorcycle",
                5: "bus", 6: "train", 7: "truck"}
        coco.update({i: f"thing{i}" for i in range(8, 80)})
        d = self.detector(coco)
        self.assertEqual(d._wanted_classes("Person only"), [0])
        self.assertEqual(d._wanted_classes("Person + vehicles"),
                         [0, 1, 2, 3, 5, 6, 7])

    def test_small_custom_model_vehicles_not_trusted(self):
        # A 4-class custom model naming a class "bicycle" must NOT treat it
        # as a vehicle: custom label sets are trusted as targets instead.
        d = self.detector({0: "person", 1: "bicycle", 2: "car", 3: "motorcycle"})
        self.assertEqual(d._wanted_classes("Person + vehicles"), [0])

    def test_custom_single_class_model(self):
        # A fine-tuned model may have just its target class, named anything.
        d = self.detector({0: "enemy"})
        self.assertEqual(d._wanted_classes("Person only"), [0])

    def test_custom_unknown_labels_fall_back_to_all(self):
        d = self.detector({0: "head", 1: "body"})
        self.assertEqual(d._wanted_classes("Person only"), [0, 1])

    def test_custom_person_alias(self):
        d = self.detector({0: "player", 1: "weapon"})
        self.assertEqual(d._wanted_classes("Person only"), [0])

    def test_unknown_names_use_coco_ids(self):
        d = self.detector({})
        self.assertEqual(d._wanted_classes("Person only"), [0])
        self.assertEqual(d._wanted_classes("Person + vehicles"),
                         [0, 1, 2, 3, 5, 6, 7])


class TestModelResolution(unittest.TestCase):
    def test_default_model_is_bundled_custom_weights(self):
        self.assertEqual(aa.DEFAULT_MODEL, "sunxds_0.8.0.pt")

    def test_initial_model_name_precedence(self):
        self.assertEqual(aa._initial_model_name([]), aa.DEFAULT_MODEL)
        self.assertEqual(aa._initial_model_name(["--model", "x.pt"]), "x.pt")
        self.assertEqual(aa._initial_model_name(["--model=y.pt"]), "y.pt")

    def test_resolve_explicit_missing_path_passes_through(self):
        missing = os.path.join("no", "such", "model.pt")
        self.assertEqual(aa.resolve_model_path(missing), missing)

    def test_resolve_bundled_model_found_next_to_project(self):
        # models/sunxds_0.8.0.pt ships in the repo; resolution must find it.
        path = aa.resolve_model_path(aa.DEFAULT_MODEL)
        self.assertTrue(os.path.exists(path), path)
        self.assertTrue(path.endswith("sunxds_0.8.0.pt"))


if __name__ == "__main__":
    unittest.main()
