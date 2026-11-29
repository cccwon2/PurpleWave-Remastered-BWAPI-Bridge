#!/usr/bin/env python3
"""Offline tests for tools/replay-analyzer (no network, screp optional)."""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path

import analytics as adv
import compare_bridge as cmp
import replay_loader as rl

FIX = Path(__file__).resolve().parent / "fixtures"
FPS = 24


def _synthetic_replay(
    *,
    frames: int,
    commands: list,
    eapm: int = 100,
    apm: int = 120,
) -> dict:
    return {
        "loader": "synthetic",
        "frames": frames,
        "map": "Test",
        "title": "T",
        "players": [{"player_id": 0, "name": "PW", "race": "Protoss", "type": "Human", "team": 1}],
        "commands": [
            rl._normalize_cmd(
                int(c["frame"]),
                int(c.get("player_id", 0)),
                int(c["opcode"]),
                name=c.get("name"),
                unit_id=c.get("unit_id"),
                tech_id=c.get("tech_id"),
                upgrade_id=c.get("upgrade_id"),
                x=c.get("x"),
                y=c.get("y"),
                target_tag=c.get("target_tag"),
            )
            for c in commands
        ],
        "player_apm": {
            0: {
                "player_id": 0,
                "apm": apm,
                "eapm": eapm,
                "cmd_count": len(commands),
                "effective_cmd_count": len(commands),
            }
        },
    }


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

    def test_extracts_rightclick_coords(self) -> None:
        data = rl.load_screp_json_file(FIX / "sample_screp.json")
        clicks = [
            c
            for c in data["commands"]
            if c["opcode"] == 0x60 and c["player_id"] == 0
        ]
        self.assertEqual(len(clicks), 1)
        self.assertEqual(clicks[0]["x"], 1200)
        self.assertEqual(clicks[0]["y"], 800)
        self.assertEqual(clicks[0]["target_tag"], 42)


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
                {"frame": 48, "player_id": 0, "opcode": 0x0C, "unit_id": 156, "x": 50, "y": 60},
                {
                    "frame": 60,
                    "player_id": 0,
                    "opcode": 0x14,
                    "x": 100,
                    "y": 110,
                    "target_tag": 7,
                    "unit_id": 0,
                },
            ],
        )
        self.assertEqual(raw[12:16], b"seRS")
        parsed = rl.parse_modern_rep_bytes(raw)
        self.assertEqual(parsed["frames"], 240)
        self.assertEqual(len(parsed["commands"]), 3)
        build = next(c for c in parsed["commands"] if c["opcode"] == 0x0C)
        self.assertEqual(build["x"], 50)
        self.assertEqual(build["y"], 60)
        click = next(c for c in parsed["commands"] if c["opcode"] == 0x14)
        self.assertEqual(click["x"], 100)
        self.assertEqual(click["y"], 110)
        self.assertEqual(click["target_tag"], 7)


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
            self.assertIn("stuck_commands", loaded)
            self.assertIn("macro", loaded)
            body = md.read_text(encoding="utf-8")
            self.assertIn("APM / EAPM", body)
            self.assertIn("Build-order", body)
            self.assertIn("Stuck-command", body)
            self.assertIn("Macro scorecard", body)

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


class StuckCommandTests(unittest.TestCase):
    def test_detects_spam_same_target(self) -> None:
        cmds = [
            {
                "frame": 10 + i,
                "opcode": 0x14,
                "x": 500,
                "y": 500,
                "target_tag": 99,
            }
            for i in range(35)
        ]
        replay = _synthetic_replay(frames=400, commands=cmds)
        stuck = adv.detect_stuck_commands(replay, player_id=0)
        self.assertGreaterEqual(len(stuck), 1)
        ep = stuck[0]
        self.assertEqual(ep["count"], 35)
        self.assertEqual(ep["start_frame"], 10)
        self.assertEqual(ep["end_frame"], 10 + 34)
        self.assertEqual(ep["opcode"], "0x14")
        self.assertEqual(ep["x"], 500)
        self.assertEqual(ep["y"], 500)
        self.assertEqual(ep["target_tag"], 99)

    def test_near_coords_group_within_tile(self) -> None:
        cmds = []
        for i in range(30):
            cmds.append(
                {
                    "frame": i * 2,
                    "opcode": 0x60,
                    "x": 1000 + (i % 3),  # within same 32px cell
                    "y": 2000 + (i % 2),
                }
            )
        replay = _synthetic_replay(frames=200, commands=cmds)
        stuck = adv.detect_stuck_commands(replay, player_id=0)
        self.assertEqual(len(stuck), 1)
        self.assertEqual(stuck[0]["count"], 30)

    def test_below_threshold_ignored(self) -> None:
        cmds = [
            {"frame": i, "opcode": 0x14, "x": 10, "y": 10, "target_tag": 1}
            for i in range(29)
        ]
        replay = _synthetic_replay(frames=100, commands=cmds)
        self.assertEqual(adv.detect_stuck_commands(replay, player_id=0), [])

    def test_outside_240_window_not_stuck(self) -> None:
        # 30 cmds spaced so span > 240f
        cmds = [
            {"frame": i * 10, "opcode": 0x14, "x": 10, "y": 10, "target_tag": 1}
            for i in range(30)
        ]  # span = 290
        replay = _synthetic_replay(frames=400, commands=cmds)
        self.assertEqual(adv.detect_stuck_commands(replay, player_id=0), [])


class MacroScorecardTests(unittest.TestCase):
    def test_milestones_and_gap(self) -> None:
        # 10+ minutes: early builds, then long Train silence after 3min
        cmds = [
            {"frame": 48, "opcode": 0x0C, "unit_id": 156},  # pylon
            {"frame": 96, "opcode": 0x0C, "unit_id": 160},  # gateway
            {"frame": 200, "opcode": 0x0C, "unit_id": 164},  # cyber
            {"frame": 300, "opcode": 0x1F, "unit_id": 65},  # zealot before 3min
            # next train at 3min + 90s → 60s+ gap after 3min
            {"frame": adv.MACRO_GAP_AFTER_FRAMES + 90 * FPS, "opcode": 0x1F, "unit_id": 66},
        ]
        frames = adv.MACRO_GAP_AFTER_FRAMES + 120 * FPS
        replay = _synthetic_replay(frames=frames, commands=cmds, eapm=180)
        card = adv.macro_scorecard(replay, player_id=0)
        by_key = {m["key"]: m for m in card["milestones"]}
        self.assertTrue(by_key["first_pylon"]["hit"])
        self.assertEqual(by_key["first_pylon"]["frame"], 48)
        self.assertTrue(by_key["first_gateway"]["hit"])
        self.assertTrue(by_key["first_cyber_core"]["hit"])
        self.assertTrue(by_key["first_zealot"]["hit"])
        self.assertTrue(by_key["first_dragoon"]["hit"])
        self.assertFalse(by_key["first_stargate"]["hit"])
        self.assertGreaterEqual(card["gap_count"], 1)
        gap = card["production_gaps"][0]
        self.assertEqual(gap["start_frame"], adv.MACRO_GAP_AFTER_FRAMES)
        self.assertGreaterEqual(gap["silence_frames"], adv.MACRO_GAP_SILENCE_FRAMES)

    def test_no_gap_when_continuous_train(self) -> None:
        cmds = []
        # Train every 20s from frame 0 through 8 minutes
        for i in range(0, 8 * 60 * FPS, 20 * FPS):
            cmds.append({"frame": i, "opcode": 0x1F, "unit_id": 64})
        replay = _synthetic_replay(frames=8 * 60 * FPS, commands=cmds)
        card = adv.macro_scorecard(replay, player_id=0)
        self.assertEqual(card["gap_count"], 0)


class BatchCompareTests(unittest.TestCase):
    def _write_screp(self, path: Path, *, frames: int, eapm: int, cmds: list) -> None:
        payload = {
            "Header": {
                "Frames": frames,
                "Title": path.stem,
                "Map": "Map",
                "Slots": [
                    {
                        "ID": 0,
                        "Name": "PW",
                        "Race": {"ID": 1, "Name": "Protoss"},
                        "Type": {"ID": 2, "Name": "Human"},
                        "Team": 1,
                    }
                ],
            },
            "Commands": {"Cmds": cmds},
            "Computed": {
                "PlayerDescs": [
                    {
                        "PlayerID": 0,
                        "APM": eapm + 20,
                        "EAPM": eapm,
                        "CmdCount": len(cmds),
                        "EffectiveCmdCount": len(cmds),
                    }
                ]
            },
        }
        path.write_text(json.dumps(payload), encoding="utf-8")

    def test_batch_and_compare_cli(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            dir_a = root / "A"
            dir_b = root / "B"
            out = root / "reports"
            dir_a.mkdir()
            dir_b.mkdir()

            # A: sticky spam + gap → high stuck/gap
            spam = [
                {
                    "Frame": 10 + i,
                    "PlayerID": 0,
                    "Type": {"ID": 20, "Name": "Right Click"},
                    "Pos": {"X": 100, "Y": 100},
                    "UnitTag": 5,
                }
                for i in range(35)
            ]
            spam.append(
                {
                    "Frame": 48,
                    "PlayerID": 0,
                    "Type": {"ID": 12, "Name": "Build"},
                    "Unit": {"ID": 156, "Name": "Pylon"},
                }
            )
            # long match with no late trains → gap
            self._write_screp(
                dir_a / "match_a.json",
                frames=10 * 60 * FPS,
                eapm=200,
                cmds=spam,
            )

            # B: clean short match with continuous trains
            clean = []
            for i in range(0, 6 * 60 * FPS, 15 * FPS):
                clean.append(
                    {
                        "Frame": i,
                        "PlayerID": 0,
                        "Type": {"ID": 31, "Name": "Train"},
                        "Unit": {"ID": 64, "Name": "Probe"},
                    }
                )
            clean.insert(
                0,
                {
                    "Frame": 24,
                    "PlayerID": 0,
                    "Type": {"ID": 12, "Name": "Build"},
                    "Unit": {"ID": 156, "Name": "Pylon"},
                },
            )
            self._write_screp(
                dir_b / "match_b.json",
                frames=6 * 60 * FPS,
                eapm=260,
                cmds=clean,
            )

            rc = cmp.main(["--batch", str(dir_a), "--out-dir", str(out), "--player-id", "0"])
            self.assertEqual(rc, 0)
            self.assertTrue((out / "batch_summary.md").is_file())
            self.assertTrue((out / "batch_summary.csv").is_file())
            csv_body = (out / "batch_summary.csv").read_text(encoding="utf-8")
            self.assertIn("replay_eapm", csv_body)
            self.assertIn("stuck_count", csv_body)
            self.assertIn("gap_count", csv_body)

            out2 = root / "compare_out"
            rc2 = cmp.main(
                [
                    "--compare",
                    str(dir_a),
                    str(dir_b),
                    "--out-dir",
                    str(out2),
                    "--player-id",
                    "0",
                ]
            )
            self.assertEqual(rc2, 0)
            md = (out2 / "compare_summary.md").read_text(encoding="utf-8")
            self.assertIn("Avg EAPM", md)
            self.assertIn("Avg duration", md)
            self.assertIn("Avg production gaps", md)
            self.assertIn("stuck", md.lower())
            data = json.loads((out2 / "compare_summary.json").read_text(encoding="utf-8"))
            by_key = {row["key"]: row for row in data["table"]}
            self.assertGreater(by_key["avg_eapm"]["b"], by_key["avg_eapm"]["a"])
            self.assertGreater(by_key["avg_stuck_count"]["a"], by_key["avg_stuck_count"]["b"])
            self.assertGreater(by_key["avg_gap_count"]["a"], by_key["avg_gap_count"]["b"])


if __name__ == "__main__":
    unittest.main()
