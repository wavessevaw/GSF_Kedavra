# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic JSON snapshots only. No Deck or physical timings required."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from capture import Windows, VECTOR, gauges, summarize


def record(t, vector=True):
    s = dict(state="active", steam_ui=False, app_id=20, predictive_version=10,
             sources=t*30, flips=t*90, flip_real=t*30, flip_gen=t*60, flip_ontime=t*90,
             flip_repeat=0, flip_unknown=0, flip_missed=0, flip_uneven=0,
             flip_ns=t*1000000000, refresh_ns=11111111, time_ns=t*1000000000,
             timestamps=True, predict_samples=t*60, predict_us_sum=t*90000., beat_gaps=t)
    if vector:
        s.update(dict.fromkeys(VECTOR, 0))
        s.update(vector_real=t*30, vector_between=t*45, vector_project=t*15,
                 vector_intent=t*5, pulse_joint_pairs=t*29, pulse_joint_uses=t*5,
                 input_source="virtual", input_confidence=81)
    return s


class CaptureTest(unittest.TestCase):
    def setUp(self):
        self.w = Windows()
        self.assertIsNone(self.w.feed(record(1)))

    def test_continuum_is_never_a_flip(self):
        w = Windows()
        w.feed(dict(record(1), continuum_slots=9, continuum_edges=4, continuum_budget_skips=5))
        r = w.feed(dict(record(2), continuum_slots=109, continuum_edges=14, continuum_budget_skips=6,
                        warp_p95_us=754.5, coverage_enabled=True))
        self.assertEqual((r["known_display_fps"], r["pace_pct"]), (90, 100))
        self.assertEqual((r["continuum_slots"], r["continuum_edges"], r["continuum_budget_skips"]), (100,10,1))
        self.assertEqual((r["warp_p95_us"], r["coverage_enabled"]), (754.5,1))
        self.assertIsNone(self.w.feed(record(2))["warp_p95_us"])

    def test_counts(self):
        r = self.w.feed(record(2))
        self.assertEqual((r["source_fps"], r["known_display_fps"], r["pace_pct"]), (30, 90, 100))
        self.assertEqual((r["beat_gaps"], r["predict_ms"]), (1, 1.5))
        self.assertEqual([r[k] for k in VECTOR], [30, 15, 45, 0, 0, 0, 5, 0])
        self.assertEqual((r["pulse_joint_pairs"], r["pulse_joint_uses"], r["input_source"]), (29, 5, "virtual"))
        self.assertNotIn("app_id", r)
        self.assertIsNone(self.w.feed(record(2)))

    def test_repeat_unknown_and_miss(self):
        r = self.w.feed(dict(record(2), flip_gen=119, flip_repeat=1, flip_ontime=179))
        self.assertEqual(r["known_display_fps"], 89)
        self.assertAlmostEqual(r["pace_pct"], 100*89/90)
        r = self.w.feed(dict(record(3), flip_gen=177, flip_repeat=1, flip_ontime=267,
                             flips=268, flip_missed=2))
        self.assertAlmostEqual(r["pace_pct"], 100*88/90)
        r = self.w.feed(dict(record(4), flip_gen=236, flip_repeat=1, flip_ontime=356,
                             flips=358, flip_unknown=1, flip_missed=2))
        self.assertIsNone(r["pace_pct"])
        self.assertEqual(r["known_display_fps"], 89)

    def test_optional(self):
        r = self.w.feed(dict(record(2), vector_project=3, vector_hold=True,
                             flip_ns=1000000000, input_source="private", timestamps=False))
        for key in ("vector_project", "vector_hold", "pace_pct", "predict_ms", "input_source"):
            self.assertIsNone(r[key], key)
        self.assertIsNone(self.w.feed(record(3, False)))
        r = self.w.feed(record(4, False))
        self.assertEqual(r["pace_pct"], 100)
        self.assertTrue(all(r[k] is None for k in VECTOR))

    def test_context_and_bad_data(self):
        for s in (None, {}, dict(record(2), steam_ui=True), record(3),
                  dict(record(4), app_id=30), record(5), record(1),
                  dict(record(2), flip_repeat=-5), record(3), record(10),
                  dict(record(11), transfer="pq"), dict(record(12), refresh_ns=16666667)):
            self.assertIsNone(self.w.feed(s))

    def test_summary(self):
        r = self.w.feed(record(2))
        r["battery_discharge_w"] = 12.5
        r2 = self.w.feed(dict(record(4), flip_ns=2000000000, vector_hold=False))
        r2["battery_discharge_w"] = None
        r2["predict_ms"] = 3.0
        out, empty = summarize([r, r2, dict(r2, segment=2)])
        self.assertEqual(out["pace_coverage_s"], 1)
        self.assertEqual(out["seconds"], 3)
        self.assertEqual(out["vector_between"], 135)
        self.assertIsNone(out["vector_hold"])
        self.assertIsNone(empty["pace_pct"])
        self.assertEqual(out["predict_ms"], 2.5)
        self.assertEqual(out["battery_discharge_w"], 12.5)
        self.assertEqual(out["battery_discharge_w_coverage_s"], 1)

    def test_gauges(self):
        with TemporaryDirectory() as d:
            root = Path(d)
            battery = root / "BAT1"
            battery.mkdir()
            mem = root / "meminfo"
            self.assertIsNone(gauges(root, mem)["battery_discharge_w"])
            mem.write_text("MemAvailable:     8192 kB")
            (battery/"status").write_text("Discharging")
            (battery/"power_now").write_text("12400000")
            self.assertEqual(gauges(root, mem), {"battery_discharge_w": 12.4, "mem_available_mib": 8})
            (battery/"status").write_text("Charging")
            self.assertIsNone(gauges(root, mem)["battery_discharge_w"])


if __name__ == "__main__":
    unittest.main()
