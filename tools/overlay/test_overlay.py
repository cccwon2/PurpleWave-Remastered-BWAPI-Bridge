#!/usr/bin/env python3
"""Offline unit tests for tools/overlay/overlay_state.py (no GUI / network)."""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path

import overlay_state as ov


SAMPLE_LOG = """
{"stage":"initializing","pid":1}
{"stage":"jbwapi_unit_commands_result","revision":"jbwapi_server_v2_rc6_apm_rate_limit","frame":24,"ingress":10,"encoded":4,"rejected":0,"unsupported":0,"packets_submitted":8,"translate_rejects":0,"coords_patched":0,"sentinel_filtered":0,"deduped":5,"rate_limited":1,"select_groups":2,"dedup_window":48,"hot_rate_limit":24}
{"command_frame":24,"queued_frame":24,"source":"jbwapi_client","packet_hex":"6301cc2c0000","submitted":true}
{"stage":"jbwapi_unit_commands_result","revision":"jbwapi_server_v2_rc6_apm_rate_limit","frame":48,"ingress":20,"encoded":6,"rejected":0,"unsupported":0,"packets_submitted":12,"translate_rejects":0,"coords_patched":0,"sentinel_filtered":0,"deduped":12,"rate_limited":2,"select_groups":3,"dedup_window":48,"hot_rate_limit":24}
{"stage":"match_end","frame":48,"winner":true,"packets_submitted":20}
""".strip()

SAMPLE_API = {
    "demo": False,
    "revision": "jbwapi_server_v2_rc6_apm_rate_limit",
    "max_frame": 1440,
    "apm": {
        "current": 900.0,
        "series": [
            {"frame": 24, "apm": 480.0},
            {"frame": 48, "apm": 600.0},
            {"frame": 1440, "apm": 900.0},
        ],
    },
    "drops": {
        "ingress": 100,
        "deduped": 60,
        "rate_limited": 5,
        "packets_submitted": 35,
        "dedup_rate": 0.6,
        "rate_limit_rate": 0.05,
    },
    "log_missing": False,
    "alerts": [],
}


class GameTimeTests(unittest.TestCase):
    def test_zero(self) -> None:
        self.assertEqual(ov.format_game_time(0), "00:00")

    def test_one_minute(self) -> None:
        self.assertEqual(ov.format_game_time(24 * 60), "01:00")

    def test_mm_ss(self) -> None:
        # 90 seconds of game time
        self.assertEqual(ov.format_game_time(24 * 90), "01:30")


class ApmMathTests(unittest.TestCase):
    def test_bridge_apm_at_one_minute(self) -> None:
        self.assertAlmostEqual(ov.bridge_apm(900, 24 * 60), 900.0)
        self.assertAlmostEqual(ov.bridge_apm(900, 12 * 60), 1800.0)


class ParseLogTests(unittest.TestCase):
    def test_result_line(self) -> None:
        line = (
            '{"stage":"jbwapi_unit_commands_result","revision":"rc6","frame":100,'
            '"ingress":10,"encoded":3,"deduped":6,"rate_limited":1,'
            '"packets_submitted":4}'
        )
        parsed = ov.parse_result_line(line)
        assert parsed is not None
        self.assertEqual(parsed["frame"], 100)
        self.assertEqual(parsed["deduped"], 6)
        self.assertEqual(parsed["rate_limited"], 1)

    def test_ignores_non_result(self) -> None:
        self.assertIsNone(ov.parse_result_line('{"stage":"match_end","frame":10}'))

    def test_aggregate(self) -> None:
        agg = ov.parse_bridge_log(SAMPLE_LOG)
        self.assertEqual(agg["revision"], "jbwapi_server_v2_rc6_apm_rate_limit")
        self.assertEqual(agg["max_frame"], 48)
        self.assertEqual(agg["drops"]["ingress"], 30)
        self.assertEqual(agg["drops"]["deduped"], 17)
        self.assertEqual(agg["drops"]["rate_limited"], 3)
        self.assertAlmostEqual(agg["drops"]["dedup_rate"], 17 / 30, places=4)
        self.assertTrue(len(agg["apm"]["series"]) >= 1)
        self.assertTrue(agg["apm"]["current"] > 0)

    def test_read_log_tail(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "bridge.log"
            path.write_text(SAMPLE_LOG + "\n", encoding="utf-8")
            text = ov.read_log_tail(path, tail_kb=64)
            self.assertIn("jbwapi_unit_commands_result", text)
            missing = ov.read_log_tail(Path(td) / "nope.log")
            self.assertEqual(missing, "")


class ParseApiSnapshotTests(unittest.TestCase):
    def test_dashboard_shape(self) -> None:
        snap = ov.parse_api_snapshot(SAMPLE_API)
        self.assertEqual(snap["max_frame"], 1440)
        self.assertEqual(snap["apm"]["current"], 900.0)
        self.assertEqual(len(snap["apm"]["series"]), 3)
        self.assertAlmostEqual(snap["drops"]["dedup_rate"], 0.6)
        self.assertAlmostEqual(snap["drops"]["rate_limit_rate"], 0.05)

    def test_json_text(self) -> None:
        snap = ov.parse_api_snapshot(json.dumps(SAMPLE_API))
        self.assertEqual(snap["max_frame"], 1440)

    def test_flat_fallback(self) -> None:
        snap = ov.parse_api_snapshot(
            {
                "frame": 240,
                "apm_current": 120.5,
                "dedup_rate": 0.4,
                "rate_limit_rate": 0.01,
            }
        )
        self.assertEqual(snap["max_frame"], 240)
        self.assertEqual(snap["apm"]["current"], 120.5)
        self.assertAlmostEqual(snap["drops"]["dedup_rate"], 0.4)


class ConnectionAndAlertTests(unittest.TestCase):
    def test_idle_then_live(self) -> None:
        tr = ov.ConnectionTracker(stall_seconds=10.0)
        self.assertEqual(tr.observe(0, now=100.0), "IDLE")
        self.assertEqual(tr.observe(24, now=101.0), "LIVE")
        self.assertEqual(tr.observe(48, now=102.0), "LIVE")

    def test_stall_after_timeout(self) -> None:
        tr = ov.ConnectionTracker(stall_seconds=10.0)
        self.assertEqual(tr.observe(100, now=0.0), "LIVE")
        self.assertEqual(tr.observe(100, now=5.0), "LIVE")
        self.assertEqual(tr.observe(100, now=11.0), "STALL")
        # Frame advances → LIVE again
        self.assertEqual(tr.observe(101, now=12.0), "LIVE")

    def test_rematch_frame_reset_stays_live(self) -> None:
        # After a long match (frame 18000), a rematch starts near frame 24.
        # Wall clock may already exceed stall_seconds since the last advance —
        # rematch must still report LIVE (not STALL).
        tr = ov.ConnectionTracker(stall_seconds=10.0)
        self.assertEqual(tr.observe(18000, now=0.0), "LIVE")
        self.assertEqual(tr.observe(18000, now=5.0), "LIVE")
        # 10s+ later, frames jump backward → rematch
        self.assertEqual(tr.observe(24, now=15.0), "LIVE")
        self.assertEqual(tr.last_frame, 24)
        self.assertTrue(tr.seen_live)
        # Still advancing in the new match
        self.assertEqual(tr.observe(48, now=16.0), "LIVE")

    def test_apm_spike_alert(self) -> None:
        alert, reasons = ov.judge_alerts(6000.0, "LIVE")
        self.assertTrue(alert)
        self.assertIn("apm_spike", reasons)

    def test_stall_alert(self) -> None:
        alert, reasons = ov.judge_alerts(100.0, "STALL")
        self.assertTrue(alert)
        self.assertIn("stall", reasons)

    def test_no_alert_when_healthy(self) -> None:
        alert, reasons = ov.judge_alerts(900.0, "LIVE")
        self.assertFalse(alert)
        self.assertEqual(reasons, [])

    def test_snapshot_to_metrics_alert(self) -> None:
        tr = ov.ConnectionTracker(stall_seconds=10.0)
        snap = dict(SAMPLE_API)
        snap["apm"] = dict(SAMPLE_API["apm"])
        snap["apm"]["current"] = 5500.0
        m = ov.snapshot_to_metrics(snap, tr, now=1.0, source="api")
        self.assertEqual(m.connection, "LIVE")
        self.assertTrue(m.alert)
        self.assertIn("apm_spike", m.alert_reasons)
        self.assertEqual(m.game_time, "01:00")  # 1440 / 24 = 60s


class DemoDataTests(unittest.TestCase):
    def test_generate_advances(self) -> None:
        a = ov.generate_demo_snapshot(0)
        b = ov.generate_demo_snapshot(5)
        self.assertTrue(a["demo"])
        self.assertGreater(b["max_frame"], a["max_frame"])
        self.assertIn("series", a["apm"])
        self.assertGreater(len(a["apm"]["series"]), 0)
        self.assertIn("dedup_rate", a["drops"])

    def test_demo_feed_ticks(self) -> None:
        feed = ov.DemoFeed(start_tick=0)
        s0 = feed.next_snapshot()
        s1 = feed.next_snapshot()
        self.assertGreater(s1["max_frame"], s0["max_frame"])

    def test_periodic_apm_spike(self) -> None:
        # tick % 20 == 19 triggers spike
        spiked = ov.generate_demo_snapshot(19)
        self.assertGreater(spiked["apm"]["current"], ov.APM_SPIKE_THRESHOLD)
        self.assertTrue(spiked["alerts"])


class SparklineTests(unittest.TestCase):
    def test_empty(self) -> None:
        self.assertEqual(len(ov.sparkline_bars([])), 12)

    def test_values(self) -> None:
        bars = ov.sparkline_bars([1, 2, 3, 4, 5], width=5)
        self.assertEqual(len(bars), 5)


if __name__ == "__main__":
    unittest.main()
