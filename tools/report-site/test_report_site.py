#!/usr/bin/env python3
"""Offline unit tests for tools/report-site (no network, no real SCR)."""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path

import build_report as br


SAMPLE_HISTORY_EXPORT = """exported_utc,bot_name,bot_type,result,duration_frames,duration_minutes,packets_submitted,bridge_apm_est,ingress,deduped,dedup_ratio_pct,rate_limited,rate_limit_ratio_pct,top_opcodes,report_file,bridge_log,revision
2026-11-28T15:10:00Z,PurpleWave,JavaJar,loss,8700,6.042,44000,436800.0,60000,36000,60.0,300,0.5,Select:2000;Train:40,match_20261128_151000.md,bridge.log,rc5
2026-11-28T16:40:00Z,PurpleWave,JavaJar,win,16200,11.25,91000,485333.3,90000,58500,65.0,450,0.5,Select:4000;Move_RC_Position:1200,match_20261128_164000.md,bridge.log,rc5
2026-11-28T18:01:00Z,krasi0,NativeExe,win,14500,10.069,82000,488400.0,80000,48000,60.0,400,0.5,Select:3500;Train:90,match_20261128_180100.md,bridge.log,rc6
2026-11-28T18:30:00Z,krasi0,NativeExe,draw,100,0.069,10,8640.0,20,5,25.0,0,0.0,,match_20261128_183000.md,bridge.log,rc6
"""

SAMPLE_HISTORY_DASHBOARD = """timestamp,map,opponent,result,frames,packets_submitted,revision,notes
2026-11-28T15:10:00,Python,Terran,loss,8700,44000,rc5,
2026-11-28T18:01:00,Fighting Spirit,Zerg,win,14500,82000,rc6,demo
"""

SAMPLE_SERIES = {
    "SeriesName": "PurpleWave-vs-Computer",
    "GeneratedAtUtc": "2026-11-28T20:00:00Z",
    "StartedAtUtc": "2026-11-28T12:00:00Z",
    "EndedAtUtc": "2026-11-28T20:00:00Z",
    "Scenario": {
        "BotName": "PurpleWave",
        "BotType": "JavaJar",
        "BotRace": "Protoss",
        "Opponent": "Computer",
        "OpponentRace": "Terran",
        "Description": "PurpleWave (Protoss) vs Computer (Terran)",
    },
    "PlannedGames": 5,
    "CompletedGames": 4,
    "Wins": 2,
    "Losses": 1,
    "Incomplete": 1,
    "AvgDurationMinutes": 9.1,
    "AvgBridgeApm": 470000.0,
    "MaxBridgeApm": 490000.0,
    "AvgDedupRatioPct": 61.2,
    "Games": [
        {"Game": 1, "Status": "completed", "Result": "win"},
        {"Game": 2, "Status": "completed", "Result": "loss"},
    ],
}

SAMPLE_MATCH_MD = """# Match report — PurpleWave

| Field | Value |
|---|---|
| Result | win |
| Bridge APM est. | 485333.3 |

## Top opcodes (from `packet_hex`)

| Rank | Opcode | Count |
|---:|---|---:|
| 1 | Select | 4000 |
"""


class HistoryParseTests(unittest.TestCase):
    def test_export_schema(self) -> None:
        matches = br.parse_history_csv(SAMPLE_HISTORY_EXPORT)
        self.assertEqual(len(matches), 4)
        self.assertEqual(matches[0]["bot_name"], "PurpleWave")
        self.assertEqual(matches[0]["result"], "loss")
        self.assertEqual(matches[2]["bot_name"], "krasi0")
        self.assertTrue(matches[0]["top_opcodes"])
        self.assertEqual(matches[0]["top_opcodes"][0]["name"], "Select")
        summary = br.summarize_matches(matches)
        self.assertEqual(summary["wins"], 2)
        self.assertEqual(summary["losses"], 1)
        self.assertEqual(summary["draws"], 1)
        self.assertAlmostEqual(summary["win_rate"], 2 / 3, places=4)

    def test_dashboard_schema(self) -> None:
        matches = br.parse_history_csv(SAMPLE_HISTORY_DASHBOARD)
        self.assertEqual(len(matches), 2)
        self.assertEqual(matches[0]["map"], "Python")
        self.assertEqual(matches[1]["result"], "win")
        self.assertGreater(matches[0]["bridge_apm_est"], 0)


class SeriesParseTests(unittest.TestCase):
    def test_series_json(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            path = root / "series_20261128_200000.json"
            path.write_text(json.dumps(SAMPLE_SERIES), encoding="utf-8")
            loaded = br.load_series_json(path)
            assert loaded is not None
            self.assertEqual(loaded["series_name"], "PurpleWave-vs-Computer")
            self.assertEqual(loaded["wins"], 2)
            self.assertEqual(loaded["bot_name"], "PurpleWave")
            all_series = br.load_all_series(root)
            self.assertEqual(len(all_series), 1)


class CollectAndHtmlTests(unittest.TestCase):
    def test_collect_reports_and_html(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            reports = root / "reports"
            reports.mkdir()
            (reports / "history.csv").write_text(SAMPLE_HISTORY_EXPORT, encoding="utf-8")
            (reports / "match_20261128_164000.md").write_text(SAMPLE_MATCH_MD, encoding="utf-8")
            (reports / "series_demo.json").write_text(json.dumps(SAMPLE_SERIES), encoding="utf-8")
            (reports / "replay_demo.json").write_text(
                json.dumps(
                    {
                        "map": "Python",
                        "loader": "fallback",
                        "apm": {"replay_apm": 100, "bridge_apm": 200, "apm_ratio": 2.0},
                        "suspect_totals": {},
                    }
                ),
                encoding="utf-8",
            )
            payload = br.collect_reports(reports)
            self.assertFalse(payload["demo"])
            self.assertFalse(payload["history_missing"])
            self.assertEqual(payload["summary"]["total_games"], 4)
            self.assertEqual(len(payload["series"]), 1)
            self.assertEqual(len(payload["replays"]), 1)
            attached = [m for m in payload["matches"] if m["report_file"] == "match_20261128_164000.md"]
            self.assertTrue(attached)
            self.assertIn("Top opcodes", attached[0]["markdown"])

            out = reports / "index.html"
            br.write_report(payload, out)
            html = out.read_text(encoding="utf-8")
            self.assertIn("<!DOCTYPE html>", html)
            self.assertIn("Match report site", html)
            self.assertIn("summary-cards", html)
            self.assertIn("chart-results", html)
            self.assertIn("chart-apm", html)
            self.assertIn("chart-drops", html)
            self.assertIn("match-tbody", html)
            self.assertIn("report-data", html)
            self.assertIn("PurpleWave", html)
            self.assertIn("krasi0", html)
            # Embedded JSON must parse.
            start = html.index('id="report-data"')
            start = html.index(">", start) + 1
            end = html.index("</script>", start)
            embedded = json.loads(html[start:end])
            self.assertEqual(embedded["summary"]["total_games"], 4)

    def test_missing_history(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            reports = Path(td) / "reports"
            reports.mkdir()
            payload = br.collect_reports(reports)
            self.assertTrue(payload["history_missing"])
            self.assertEqual(payload["summary"]["total_games"], 0)


class DemoTests(unittest.TestCase):
    def test_demo_fifteen_games(self) -> None:
        payload = br.demo_dataset()
        self.assertTrue(payload["demo"])
        self.assertEqual(payload["summary"]["total_games"], 15)
        self.assertGreaterEqual(len(payload["bots"]), 2)
        self.assertGreaterEqual(len(payload["series"]), 1)
        bots = {m["bot_name"] for m in payload["matches"]}
        self.assertIn("PurpleWave", bots)
        self.assertIn("krasi0", bots)
        html = br.render_html(payload)
        self.assertIn("pill demo", html)
        self.assertIn("application/json", html)
        self.assertGreater(html.count("canvas"), 2)

    def test_cli_demo(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "out" / "index.html"
            code = br.main(["--demo", "--output", str(out), "--repo-root", td])
            self.assertEqual(code, 0)
            self.assertTrue(out.is_file())
            text = out.read_text(encoding="utf-8")
            self.assertIn("Match report site", text)
            self.assertIn('"demo":true', text.replace(" ", ""))


class OpcodeHelperTests(unittest.TestCase):
    def test_parse_top_opcodes(self) -> None:
        ops = br.parse_top_opcodes("Select:12;Train:3")
        self.assertEqual(ops[0], {"name": "Select", "count": 12})
        self.assertEqual(ops[1], {"name": "Train", "count": 3})


if __name__ == "__main__":
    unittest.main()
