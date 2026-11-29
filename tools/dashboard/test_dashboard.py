#!/usr/bin/env python3
"""Offline tests for tools/dashboard (no network, no real bridge.log)."""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path

import server as dash


SAMPLE_LOG = """
{"stage":"initializing","pid":1}
{"stage":"jbwapi_unit_commands_result","revision":"jbwapi_server_v2_rc6_apm_rate_limit","frame":24,"ingress":10,"encoded":4,"rejected":0,"unsupported":0,"packets_submitted":8,"translate_rejects":0,"coords_patched":0,"sentinel_filtered":0,"deduped":5,"rate_limited":1,"select_groups":2,"dedup_window":48,"hot_rate_limit":24}
{"command_frame":24,"queued_frame":24,"source":"jbwapi_client","packet_hex":"6301cc2c0000","submitted":true}
{"command_frame":24,"queued_frame":24,"source":"jbwapi_client","packet_hex":"60007d207d08","submitted":true}
{"command_frame":24,"queued_frame":24,"source":"jbwapi_client","packet_hex":"610000000000","submitted":true}
{"command_frame":24,"queued_frame":24,"source":"jbwapi_client","packet_hex":"1f4000","submitted":true}
{"stage":"jbwapi_unit_commands_result","revision":"jbwapi_server_v2_rc6_apm_rate_limit","frame":48,"ingress":20,"encoded":6,"rejected":0,"unsupported":0,"packets_submitted":12,"translate_rejects":0,"coords_patched":0,"sentinel_filtered":0,"deduped":12,"rate_limited":2,"select_groups":3,"dedup_window":48,"hot_rate_limit":24}
{"command_frame":48,"packet_hex":"6301aabb","submitted":true}
{"command_frame":48,"packet_hex":"0c1234","submitted":true}
{"stage":"match_end","frame":48,"winner":true,"packets_submitted":20}
""".strip()

SAMPLE_HISTORY = """timestamp,map,opponent,result,frames,packets_submitted,revision,notes
2026-11-28T15:10:00,Python,Terran,loss,8700,44000,rc5,
2026-11-28T15:55:00,Heartbreak Ridge,Zerg,win,12100,70000,rc5,
2026-11-28T16:40:00,Destination,Protoss,win,16200,91000,rc5,
2026-11-28T17:20:00,Benzene,Terran,loss,9800,51000,rc6,
2026-11-28T18:01:00,Fighting Spirit,Zerg,win,14500,82000,rc6,demo
2026-11-28T18:30:00,Python,Zerg,draw,100,10,rc6,
"""


class OpcodeTests(unittest.TestCase):
    def test_known_labels(self) -> None:
        self.assertEqual(dash.opcode_label(0x63), "Select")
        self.assertEqual(dash.opcode_label(0x60), "Move / RC_Position")
        self.assertEqual(dash.opcode_label(0x1F), "Train")
        self.assertEqual(dash.opcode_label(0x99), "0x99")


class ApmMathTests(unittest.TestCase):
    def test_bridge_apm_at_one_minute(self) -> None:
        # 24*60 frames = 1 game minute → APM == packets_submitted
        self.assertAlmostEqual(dash.bridge_apm(900, 24 * 60), 900.0)
        # half minute, same packets → 2× APM
        self.assertAlmostEqual(dash.bridge_apm(900, 12 * 60), 1800.0)


class ParseLogTests(unittest.TestCase):
    def test_result_line(self) -> None:
        line = (
            '{"stage":"jbwapi_unit_commands_result","revision":"rc6","frame":100,'
            '"ingress":10,"encoded":3,"deduped":6,"rate_limited":1,'
            '"packets_submitted":4}'
        )
        parsed = dash.parse_result_line(line)
        assert parsed is not None
        self.assertEqual(parsed["frame"], 100)
        self.assertEqual(parsed["deduped"], 6)
        self.assertEqual(parsed["rate_limited"], 1)
        self.assertEqual(parsed["revision"], "rc6")

    def test_packet_opcode(self) -> None:
        self.assertEqual(
            dash.parse_packet_opcode(
                '{"packet_hex":"6301aa","submitted":true}'
            ),
            0x63,
        )
        self.assertIsNone(
            dash.parse_packet_opcode(
                '{"packet_hex":"6301aa","submitted":false}'
            )
        )

    def test_aggregate(self) -> None:
        agg = dash.parse_bridge_log(SAMPLE_LOG)
        self.assertEqual(agg["revision"], "jbwapi_server_v2_rc6_apm_rate_limit")
        self.assertEqual(agg["max_frame"], 48)
        self.assertEqual(agg["drops"]["ingress"], 30)
        self.assertEqual(agg["drops"]["deduped"], 17)
        self.assertEqual(agg["drops"]["rate_limited"], 3)
        self.assertAlmostEqual(agg["drops"]["dedup_rate"], 17 / 30, places=4)
        self.assertGreater(agg["opcodes"]["total"], 0)
        labels = {c["label"] for c in agg["opcodes"]["counts"]}
        self.assertIn("Select", labels)
        self.assertIn("Move / RC_Position", labels)
        self.assertTrue(len(agg["apm"]["series"]) >= 1)
        self.assertTrue(agg["apm"]["current"] > 0)


class HistoryTests(unittest.TestCase):
    def test_win_rate_and_recent(self) -> None:
        hist = dash.parse_history_csv(SAMPLE_HISTORY)
        self.assertEqual(hist["wins"], 3)
        self.assertEqual(hist["losses"], 2)
        self.assertEqual(hist["draws"], 1)
        self.assertAlmostEqual(hist["win_rate"], 0.6)
        self.assertEqual(hist["recent"][0]["map"], "Python")  # last row first
        self.assertEqual(hist["recent"][0]["result"], "draw")
        self.assertEqual(hist["recent"][1]["result"], "win")

    def test_empty(self) -> None:
        hist = dash.parse_history_csv("")
        self.assertEqual(hist["wins"], 0)
        self.assertEqual(hist["recent"], [])


class DemoSnapshotTests(unittest.TestCase):
    def test_demo_keys(self) -> None:
        snap = dash.demo_snapshot()
        for key in (
            "demo",
            "generated_at",
            "revision",
            "max_frame",
            "apm",
            "opcodes",
            "drops",
            "history",
            "replay",
            "replay_missing",
        ):
            self.assertIn(key, snap)
        self.assertTrue(snap["demo"])
        self.assertGreaterEqual(len(snap["apm"]["series"]), 2)
        self.assertGreaterEqual(len(snap["opcodes"]["counts"]), 3)
        self.assertGreaterEqual(len(snap["history"]["recent"]), 5)
        self.assertIn("dedup_rate", snap["drops"])
        self.assertIn("rate_limit_rate", snap["drops"])
        self.assertFalse(snap["replay_missing"])
        self.assertIn("apm", snap["replay"])
        self.assertIn("suspect_totals", snap["replay"])


class BuildSnapshotTests(unittest.TestCase):
    def test_from_temp_files(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            log = root / "bridge.log"
            hist = root / "history.csv"
            log.write_text(SAMPLE_LOG, encoding="utf-8")
            hist.write_text(SAMPLE_HISTORY, encoding="utf-8")
            snap = dash.build_snapshot(log, hist, tail_kb=64, demo=False)
            self.assertFalse(snap["demo"])
            self.assertFalse(snap["log_missing"])
            self.assertFalse(snap["history_missing"])
            self.assertEqual(snap["history"]["wins"], 3)
            self.assertTrue(snap["replay_missing"])
            self.assertIsNone(snap["replay"])
            # Round-trip JSON for API shape
            json.dumps(snap)

    def test_missing_files(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            snap = dash.build_snapshot(
                root / "missing.log",
                root / "missing.csv",
                tail_kb=64,
                demo=False,
            )
            self.assertTrue(snap["log_missing"])
            self.assertTrue(snap["history_missing"])
            self.assertEqual(snap["apm"]["series"], [])
            self.assertTrue(snap["replay_missing"])

    def test_replay_report_loaded(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            reports = root / "reports"
            reports.mkdir()
            rep = {
                "map": "Python",
                "player_id": 0,
                "loader": "fallback",
                "apm": {
                    "replay_apm": 100,
                    "replay_eapm": 90,
                    "bridge_apm": 200,
                    "apm_ratio": 2.0,
                },
                "suspect_totals": {
                    "0x1f": {"name": "Train", "replay": 2, "bridge": 1, "miss": 1}
                },
                "suspects": [],
                "build_order": [],
                "opcode_diff": [],
            }
            path = reports / "replay_python.json"
            path.write_text(json.dumps(rep), encoding="utf-8")
            found = dash.resolve_replay_report_path(None, root)
            self.assertEqual(found, path.resolve())
            snap = dash.build_snapshot(
                root / "missing.log",
                root / "missing.csv",
                tail_kb=64,
                demo=False,
                replay_path=found,
            )
            self.assertFalse(snap["replay_missing"])
            self.assertEqual(snap["replay"]["map"], "Python")
            self.assertEqual(snap["replay"]["apm"]["replay_apm"], 100)


if __name__ == "__main__":
    unittest.main()
