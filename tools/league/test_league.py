#!/usr/bin/env python3
"""Offline tests for tools/league (stdlib unittest, no SCR)."""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path

import league_engine as league


class ConfigTests(unittest.TestCase):
    def test_load_packaged_config(self) -> None:
        path = Path(__file__).resolve().parent / "config.json"
        cfg = league.load_config(path)
        self.assertGreaterEqual(len(cfg.bots), 4)
        self.assertEqual(cfg.elo_initial, 1500)
        self.assertEqual(cfg.elo_k, 32)
        self.assertEqual(cfg.winrate_drop_pp, 15)
        self.assertEqual(cfg.apm_multiplier, 2.0)
        self.assertEqual(cfg.games_per_pairing, 20)
        self.assertIn("purplewave", cfg.baseline)

    def test_demo_config_shape(self) -> None:
        cfg = league.demo_config()
        self.assertEqual(len(cfg.bots), 4)
        self.assertEqual(cfg.games_per_pairing, 20)


class ScheduleTests(unittest.TestCase):
    def test_round_robin_counts(self) -> None:
        cfg = league.demo_config()
        schedule = league.round_robin_schedule(
            cfg.bots, cfg.games_per_pairing, cfg.maps
        )
        # C(4,2) = 6 pairings × 20 = 120
        self.assertEqual(len(schedule), 120)
        self.assertEqual(len({s.pairing_index for s in schedule}), 6)
        ids = {b.id for b in cfg.bots}
        for s in schedule:
            self.assertIn(s.bot_a, ids)
            self.assertIn(s.bot_b, ids)
            self.assertNotEqual(s.bot_a, s.bot_b)

    def test_needs_two_bots(self) -> None:
        with self.assertRaises(ValueError):
            league.round_robin_schedule(
                [league.BotConfig("a", "A")], 1, ["map"]
            )


class EloTests(unittest.TestCase):
    def test_expected_score_equal(self) -> None:
        self.assertAlmostEqual(league.expected_score(1500, 1500), 0.5, places=6)

    def test_update_elo_k32_equal_win(self) -> None:
        # Equal ratings, A wins → +16 / -16
        na, nb = league.update_elo(1500, 1500, 1.0, k=32)
        self.assertAlmostEqual(na, 1516.0, places=6)
        self.assertAlmostEqual(nb, 1484.0, places=6)

    def test_apply_elo_sequence(self) -> None:
        bots = [
            league.BotConfig("a", "A"),
            league.BotConfig("b", "B"),
        ]
        ratings = league.initial_ratings(bots, 1500)
        results = [
            league.MatchResult(
                0, 0, 0, "a", "b", "m", "a", 1.0, 1000, 100.0, 100.0
            )
        ]
        out = league.apply_elo(ratings, results, 32)
        self.assertAlmostEqual(out["a"], 1516.0, places=6)
        self.assertAlmostEqual(out["b"], 1484.0, places=6)


class AggregateTests(unittest.TestCase):
    def test_winrate_and_apm(self) -> None:
        bots = [
            league.BotConfig("a", "A"),
            league.BotConfig("b", "B"),
        ]
        results = [
            league.MatchResult(
                0, 0, 0, "a", "b", "m", "a", 1.0, 1000, 200.0, 100.0
            ),
            league.MatchResult(
                1, 0, 1, "a", "b", "m", "b", 0.0, 1000, 220.0, 110.0
            ),
        ]
        ratings = {"a": 1500.0, "b": 1500.0}
        standings = league.aggregate_standings(bots, results, ratings)
        by_id = {s["id"]: s for s in standings}
        self.assertEqual(by_id["a"]["wins"], 1)
        self.assertEqual(by_id["a"]["losses"], 1)
        self.assertAlmostEqual(by_id["a"]["winrate"], 0.5)
        self.assertAlmostEqual(by_id["a"]["avgApm"], 210.0)


class RegressionTests(unittest.TestCase):
    def test_winrate_drop_15pp(self) -> None:
        standings = [
            {
                "id": "pw",
                "winrate": 0.40,
                "avgApm": 1000.0,
                "regression": [],
            }
        ]
        baseline = {"pw": {"winrate": 0.55, "avgApm": 1000.0}}
        flags = league.detect_regressions(
            standings, baseline, winrate_drop_pp=15, apm_multiplier=2.0
        )
        self.assertEqual(len(flags), 1)
        self.assertEqual(flags[0]["kind"], "REGRESSION")
        self.assertEqual(flags[0]["metric"], "winrate")
        self.assertEqual(standings[0]["regression"][0]["kind"], "REGRESSION")

    def test_apm_2x(self) -> None:
        standings = [
            {
                "id": "pw",
                "winrate": 0.55,
                "avgApm": 2400.0,
                "regression": [],
            }
        ]
        baseline = {"pw": {"winrate": 0.55, "avgApm": 1200.0}}
        flags = league.detect_regressions(
            standings, baseline, winrate_drop_pp=15, apm_multiplier=2.0
        )
        self.assertEqual(len(flags), 1)
        self.assertEqual(flags[0]["metric"], "apm")

    def test_no_false_positive(self) -> None:
        standings = [
            {
                "id": "pw",
                "winrate": 0.50,
                "avgApm": 1300.0,
                "regression": [],
            }
        ]
        baseline = {"pw": {"winrate": 0.55, "avgApm": 1200.0}}
        flags = league.detect_regressions(
            standings, baseline, winrate_drop_pp=15, apm_multiplier=2.0
        )
        self.assertEqual(flags, [])


class DemoReportTests(unittest.TestCase):
    def test_demo_writes_json_csv_html(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out = Path(td)
            code = league.main(
                ["--demo", "--output-dir", str(out), "--seed", "42"]
            )
            self.assertEqual(code, 0)
            for name in ("league.json", "league.csv", "league.html"):
                path = out / name
                self.assertTrue(path.is_file(), name)
                self.assertGreater(path.stat().st_size, 50)

            report = json.loads((out / "league.json").read_text(encoding="utf-8"))
            self.assertTrue(report["demo"])
            self.assertEqual(report["schedule"]["botCount"], 4)
            self.assertEqual(report["schedule"]["gamesPerPairing"], 20)
            self.assertEqual(report["schedule"]["matchCount"], 120)
            self.assertEqual(len(report["matches"]), 120)
            self.assertEqual(report["elo"]["initial"], 1500)
            self.assertEqual(report["elo"]["k"], 32)
            self.assertGreaterEqual(len(report["standings"]), 4)
            # Demo tunes simplicity for APM flood and weak winrate.
            reg_bots = {r["bot"] for r in report["regressions"]}
            self.assertIn("simplicity", reg_bots)
            html = (out / "league.html").read_text(encoding="utf-8")
            self.assertIn("REGRESSION", html)
            csv_text = (out / "league.csv").read_text(encoding="utf-8")
            self.assertIn("elo", csv_text.splitlines()[0])

    def test_what_if_exits_zero(self) -> None:
        cfg = Path(__file__).resolve().parent / "config.json"
        code = league.main(["--config", str(cfg), "--what-if"])
        self.assertEqual(code, 0)

    def test_emit_schedule(self) -> None:
        cfg = Path(__file__).resolve().parent / "config.json"
        with tempfile.TemporaryDirectory() as td:
            out = Path(td)
            code = league.main(
                ["--config", str(cfg), "--output-dir", str(out), "--emit-schedule"]
            )
            self.assertEqual(code, 0)
            payload = json.loads((out / "schedule.json").read_text(encoding="utf-8"))
            self.assertEqual(len(payload["matches"]), 120)


class ResultsIngestTests(unittest.TestCase):
    def test_results_jsonl_roundtrip(self) -> None:
        cfg_path = Path(__file__).resolve().parent / "config.json"
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            results = root / "results.jsonl"
            rows = [
                {
                    "match_index": 0,
                    "pairing_index": 0,
                    "game_in_pairing": 0,
                    "bot_a": "purplewave",
                    "bot_b": "krasi0",
                    "map_name": "(2)Benzene",
                    "winner": "purplewave",
                    "score_a": 1.0,
                    "duration_frames": 10000,
                    "apm_a": 1100.0,
                    "apm_b": 900.0,
                    "status": "completed",
                }
            ]
            results.write_text(
                "\n".join(json.dumps(r) for r in rows) + "\n", encoding="utf-8"
            )
            out = root / "out"
            code = league.main(
                [
                    "--config",
                    str(cfg_path),
                    "--output-dir",
                    str(out),
                    "--results",
                    str(results),
                ]
            )
            self.assertEqual(code, 0)
            report = json.loads((out / "league.json").read_text(encoding="utf-8"))
            self.assertEqual(report["mode"], "results")
            self.assertEqual(len(report["matches"]), 1)


if __name__ == "__main__":
    unittest.main()
