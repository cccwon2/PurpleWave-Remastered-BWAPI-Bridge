#!/usr/bin/env python3
"""Offline tests for tools/replay-analyzer (no network, screp optional)."""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path

import compare_bridge as cmp
import replay_loader as rl

FIX = Path(__file__).resolve().parent / "fixtures"


class ScrepJsonTests(unittest.TestCase):
    def test_load_fixture_json(self) -> None:
        data = rl.load_screp_json_file(FIX / "sample_screp.json")
        self.assertEqual(data["loader"], "screp_json")
        self.assertEqual(data["frames"], 1440)
        self.assertEqual(data["map"], "Fighting Spirit")
        self.assertGreaterEqual(len(data["commands"]), 7)
        trains = [c for c in data["commands"] if c["opcode"] == 0x1F and c["player_id"] == 0]
        self.assertEqual(len(trains), 2)
        self.assertEqual(data["player_apm"][0]["apm"], 280)
        self.assertEqual(data["player_apm"][0]["eapm"], 250)


class FallbackRepTests(unittest.TestCase):
    def test_parse_modern_fixture(self) -> None:
        data = rl.load_modern_rep_file(FIX / "sample_modern.rep")
        self.assertEqual(data["loader"], "fallback")
        self.assertEqual(data["frames"], 1440)
        self.assertIn("Fighting", data["map"])
        ops = {c["opcode"] for c in data["commands"]}
        self.assertTrue({0x0C, 0x1F, 0x27, 0x30, 0x32}.issubset(ops))
        # APM estimate present for player 0
        self.assertIn(0, data["player_apm"])
        self.assertGreater(data["player_apm"][0]["apm"], 0)

    def test_build_roundtrip(self) -> None:
        raw = rl.build_modern_rep_bytes(
            frames=240,
            map_name="Python",
            title="T",
            players=[{"player_id": 0, "name": "A", "type": 2, "race": 1, "team": 1}],
            commands=[
                {"frame": 24, "player_id": 0, "opcode": 0x1F, "unit_id": 64},
                {"frame": 48, "player_id": 0, "opcode": 0x0C, "unit_id": 156},
            ],
        )
        self.assertEqual(raw[12:16], b"seRS")
        parsed = rl.parse_modern_rep_bytes(raw)
        self.assertEqual(parsed["frames"], 240)
        self.assertEqual(len(parsed["commands"]), 2)


class LoadReplayOrderTests(unittest.TestCase):
    def test_prefers_json_path(self) -> None:
        data = rl.load_replay(FIX / "sample_screp.json")
        self.assertEqual(data["loader"], "screp_json")

    def test_fallback_when_no_screp(self) -> None:
        # Point SCREP at missing binary via explicit empty + no sidecar for .rep
        data = rl.load_replay(
            FIX / "sample_modern.rep",
            screp="/nonexistent/screp-binary-for-tests",
            prefer_json=False,
            allow_fallback=True,
        )
        self.assertEqual(data["loader"], "fallback")


class CompareTests(unittest.TestCase):
    def setUp(self) -> None:
        self.replay = rl.load_screp_json_file(FIX / "sample_screp.json")
        log_text = (FIX / "sample_bridge.jsonl").read_text(encoding="utf-8")
        self.bridge = cmp.parse_bridge_events(log_text)

    def test_bridge_parse(self) -> None:
        self.assertEqual(self.bridge["revision"], "jbwapi_server_v2_rc6_apm_rate_limit")
        self.assertEqual(self.bridge["max_frame"], 1440)
        ops = [p["opcode"] for p in self.bridge["packets"]]
        self.assertIn(0x0C, ops)
        self.assertIn(0x1F, ops)
        self.assertNotIn(0x32, ops)  # upgrade missing on purpose

    def test_suspects_and_apm(self) -> None:
        compared = cmp.compare_replay_to_bridge(
            self.replay, self.bridge, player_id=0, window_frames=24
        )
        self.assertEqual(compared["apm"]["replay_apm"], 280)
        self.assertEqual(compared["apm"]["replay_eapm"], 250)
        self.assertGreater(compared["apm"]["bridge_apm"], 0)
        totals = compared["suspect_totals"]
        self.assertGreaterEqual(totals["0x1f"]["miss"], 1)
        self.assertGreaterEqual(totals["0x32"]["miss"], 1)
        self.assertEqual(totals["0x0c"]["miss"], 0)
        self.assertTrue(any(s["opcode"] == "0x1f" for s in compared["suspects"]))
        self.assertTrue(any(e["name"] == "Build" for e in compared["build_order"]))
        self.assertTrue(any(d["opcode"] == "0x32" and d["delta"] > 0 for d in compared["opcode_diff"]))

    def test_write_reports(self) -> None:
        compared = cmp.compare_replay_to_bridge(
            self.replay, self.bridge, player_id=0, window_frames=24
        )
        report = cmp.build_report(
            self.replay,
            self.bridge,
            compared,
            replay_path=str(FIX / "sample_screp.json"),
            log_path=str(FIX / "sample_bridge.jsonl"),
        )
        with tempfile.TemporaryDirectory() as td:
            md, js = cmp.write_reports(report, Path(td), "fixture")
            self.assertTrue(md.is_file())
            self.assertTrue(js.is_file())
            loaded = json.loads(js.read_text(encoding="utf-8"))
            self.assertIn("apm", loaded)
            self.assertIn("suspects", loaded)
            self.assertIn("build_order", loaded)
            self.assertIn("opcode_diff", loaded)
            body = md.read_text(encoding="utf-8")
            self.assertIn("APM / EAPM", body)
            self.assertIn("Build-order", body)

    def test_cli_main(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            rc = cmp.main(
                [
                    "--rep",
                    str(FIX / "sample_screp.json"),
                    "--log",
                    str(FIX / "sample_bridge.jsonl"),
                    "--out-dir",
                    td,
                    "--name",
                    "cli_fixture",
                    "--player-id",
                    "0",
                ]
            )
            self.assertEqual(rc, 0)
            self.assertTrue((Path(td) / "replay_cli_fixture.json").is_file())


class ApmMathTests(unittest.TestCase):
    def test_bridge_apm(self) -> None:
        self.assertAlmostEqual(cmp.bridge_apm(900, 24 * 60), 900.0)


if __name__ == "__main__":
    unittest.main()
