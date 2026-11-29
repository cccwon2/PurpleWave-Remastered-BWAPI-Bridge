#!/usr/bin/env python3
"""Offline tests for tools/dashboard (no network, no real bridge.log)."""

from __future__ import annotations

import json
import os
import socket
import tempfile
import unittest
from http.server import BaseHTTPRequestHandler
from pathlib import Path
from unittest import mock

import server as dash


SAMPLE_LOG = """
{"stage":"initializing","pid":1}
{"stage":"jbwapi_unit_commands_result","revision":"jbwapi_server_v2_rc6_apm_rate_limit","frame":24,"ingress":10,"encoded":4,"rejected":0,"unsupported":0,"packets_submitted":8,"translate_rejects":0,"coords_patched":0,"sentinel_filtered":0,"deduped":5,"rate_limited":1,"select_groups":2,"dedup_window":48,"hot_rate_limit":24,"latency_ms":10}
{"command_frame":24,"queued_frame":24,"source":"jbwapi_client","packet_hex":"6301cc2c0000","submitted":true}
{"command_frame":24,"queued_frame":24,"source":"jbwapi_client","packet_hex":"60007d207d08","submitted":true}
{"command_frame":24,"queued_frame":24,"source":"jbwapi_client","packet_hex":"610000000000","submitted":true}
{"command_frame":24,"queued_frame":24,"source":"jbwapi_client","packet_hex":"1f4000","submitted":true}
{"stage":"jbwapi_unit_commands_result","revision":"jbwapi_server_v2_rc6_apm_rate_limit","frame":48,"ingress":20,"encoded":6,"rejected":0,"unsupported":0,"packets_submitted":12,"translate_rejects":0,"coords_patched":0,"sentinel_filtered":0,"deduped":12,"rate_limited":2,"select_groups":3,"dedup_window":48,"hot_rate_limit":24,"latency_ms":40}
{"command_frame":48,"packet_hex":"6301aabb","submitted":true}
{"command_frame":48,"packet_hex":"0c1234","submitted":true}
{"stage":"native_fault","frame":48,"note":"demo fault"}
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

SAMPLE_INI = """[pluto]
speed_ms=0
dedup_window_frames=36
hot_rate_limit_frames=12
log_verbosity=2
pause_bot_commands=0
log_max_kb=8192

[other]
keep=yes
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
        self.assertIn(24, agg["prod_frames"])
        self.assertIn(48, agg["prod_frames"])
        kinds = {e["kind"] for e in agg["events"]}
        self.assertIn("prod", kinds)
        self.assertIn("error", kinds)
        self.assertIsNotNone(agg["latency"])
        assert agg["latency"] is not None
        self.assertEqual(agg["latency"]["count"], 2)
        self.assertEqual(agg["latency"]["max"], 40.0)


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


class AlertTests(unittest.TestCase):
    def test_apm_high(self) -> None:
        alerts = dash.compute_alerts(6120.5, 100, [], 0.0)
        ids = {a["id"] for a in alerts}
        self.assertIn("apm_high", ids)
        self.assertNotIn("frame_stall", ids)
        self.assertNotIn("prod_stall", ids)

    def test_frame_stall(self) -> None:
        alerts = dash.compute_alerts(100.0, 100, [], 10.5)
        ids = {a["id"] for a in alerts}
        self.assertIn("frame_stall", ids)

    def test_prod_stall_after_minute_five(self) -> None:
        max_frame = dash.PROD_STALL_AFTER_FRAME + 100
        # Prod only early — outside last 2 minutes.
        early = [100, 200]
        alerts = dash.compute_alerts(100.0, max_frame, early, 0.0)
        ids = {a["id"] for a in alerts}
        self.assertIn("prod_stall", ids)

    def test_no_prod_stall_when_recent_train(self) -> None:
        max_frame = dash.PROD_STALL_AFTER_FRAME + 100
        recent = [max_frame - 10]
        alerts = dash.compute_alerts(100.0, max_frame, recent, 0.0)
        ids = {a["id"] for a in alerts}
        self.assertNotIn("prod_stall", ids)

    def test_no_prod_stall_before_minute_five(self) -> None:
        alerts = dash.compute_alerts(100.0, 1000, [], 0.0)
        ids = {a["id"] for a in alerts}
        self.assertNotIn("prod_stall", ids)


class LatencyTests(unittest.TestCase):
    def test_percentiles(self) -> None:
        samples = [{"frame": i, "latency_ms": float(i)} for i in range(1, 21)]
        stats = dash.latency_stats(samples)
        assert stats is not None
        self.assertEqual(stats["count"], 20)
        self.assertEqual(stats["max"], 20.0)
        self.assertGreaterEqual(stats["p95"], stats["p50"])
        self.assertIsNone(dash.latency_stats([]))


class ConfigTests(unittest.TestCase):
    def test_api_to_ini_mapping(self) -> None:
        self.assertEqual(
            dash.API_TO_INI["hot_command_rate_limit_frames"], "hot_rate_limit_frames"
        )
        self.assertEqual(dash.API_TO_INI["log_verbose"], "log_verbosity")
        self.assertEqual(dash.API_TO_INI["dedup_window_frames"], "dedup_window_frames")
        self.assertEqual(dash.API_TO_INI["pause_bot_commands"], "pause_bot_commands")

    def test_read_write_ini(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "bridge.ini"
            path.write_text(SAMPLE_INI, encoding="utf-8")
            cfg = dash.read_bridge_ini(path)
            self.assertEqual(cfg["hot_command_rate_limit_frames"], 12)
            self.assertEqual(cfg["dedup_window_frames"], 36)
            self.assertEqual(cfg["log_verbose"], 2)
            self.assertFalse(cfg["pause_bot_commands"])
            self.assertFalse(cfg["missing"])

            updated = dash.write_bridge_ini(
                path,
                {
                    "hot_command_rate_limit_frames": 24,
                    "dedup_window_frames": 48,
                    "log_verbose": 1,
                    "pause_bot_commands": True,
                },
            )
            self.assertEqual(updated["hot_command_rate_limit_frames"], 24)
            self.assertEqual(updated["log_verbose"], 1)
            self.assertTrue(updated["pause_bot_commands"])
            text = path.read_text(encoding="utf-8")
            self.assertIn("hot_rate_limit_frames=24", text)
            self.assertIn("log_verbosity=1", text)
            self.assertIn("pause_bot_commands=1", text)
            self.assertIn("dedup_window_frames=48", text)
            self.assertIn("[other]", text)
            self.assertIn("keep=yes", text)
            self.assertIn("log_max_kb=8192", text)

    def test_missing_ini_defaults(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "missing.ini"
            cfg = dash.read_bridge_ini(path)
            self.assertTrue(cfg["missing"])
            self.assertEqual(cfg["dedup_window_frames"], 48)
            self.assertEqual(cfg["hot_command_rate_limit_frames"], 24)

    def test_validate_rejects_unknown(self) -> None:
        updates, err = dash.validate_config_updates({"nope": 1})
        self.assertIsNone(updates)
        self.assertIn("unknown", err or "")

    def test_demo_config_memory_only(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            cfg_path = Path(td) / "should_not_create.ini"
            state = dash.DashboardState(
                Path(td) / "log",
                Path(td) / "hist",
                tail_kb=64,
                demo=True,
                config_path=cfg_path,
            )
            before = state.get_config()
            self.assertTrue(before["demo"])
            after = state.set_config(
                {
                    "hot_command_rate_limit_frames": 99,
                    "log_verbose": 2,
                    "pause_bot_commands": True,
                }
            )
            self.assertEqual(after["hot_command_rate_limit_frames"], 99)
            self.assertTrue(after["pause_bot_commands"])
            self.assertFalse(cfg_path.exists())


class EventFeedTests(unittest.TestCase):
    def test_event_cap_and_kinds(self) -> None:
        lines = ['{"stage":"initializing","pid":1}']
        for i in range(60):
            lines.append(
                '{"stage":"jbwapi_unit_commands_result","frame":%d,"ingress":1,'
                '"encoded":1,"deduped":0,"rate_limited":0,"packets_submitted":1}'
                % (i + 1)
            )
        agg = dash.parse_bridge_log("\n".join(lines))
        self.assertLessEqual(len(agg["events"]), dash.EVENT_LIMIT)
        self.assertTrue(all(e["kind"] in ("info", "prod", "error") for e in agg["events"]))


class FrameStallStateTests(unittest.TestCase):
    def test_stall_accumulates_with_clock(self) -> None:
        times = iter([100.0, 105.0, 111.0])

        def clock() -> float:
            return next(times)

        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            log = root / "bridge.log"
            hist = root / "history.csv"
            log.write_text(SAMPLE_LOG, encoding="utf-8")
            hist.write_text(SAMPLE_HISTORY, encoding="utf-8")
            state = dash.DashboardState(
                log, hist, tail_kb=64, demo=False, clock=clock
            )
            s1 = state.snapshot()
            self.assertNotIn("frame_stall", {a["id"] for a in s1["alerts"]})
            s2 = state.snapshot()
            self.assertNotIn("frame_stall", {a["id"] for a in s2["alerts"]})
            s3 = state.snapshot()
            self.assertIn("frame_stall", {a["id"] for a in s3["alerts"]})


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
            "alerts",
            "events",
            "latency",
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
        self.assertGreaterEqual(len(snap["alerts"]), 1)
        self.assertGreaterEqual(len(snap["events"]), 1)
        self.assertIsNotNone(snap["latency"])
        assert snap["latency"] is not None
        self.assertIn("p50", snap["latency"])
        self.assertIn("p95", snap["latency"])
        self.assertIn("max", snap["latency"])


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
            self.assertIn("alerts", snap)
            self.assertIn("events", snap)
            self.assertIsNotNone(snap["latency"])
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
            self.assertEqual(snap["events"], [])
            self.assertIsNone(snap["latency"])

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


class _QuietHandler(BaseHTTPRequestHandler):
    def do_GET(self) -> None:  # noqa: N802
        self.send_response(200)
        self.end_headers()

    def log_message(self, fmt: str, *args) -> None:  # noqa: ARG002
        return


class ServerBindTests(unittest.TestCase):
    def test_allow_reuse_address_matches_platform(self) -> None:
        self.assertEqual(dash.DashboardHTTPServer.allow_reuse_address, os.name != "nt")

    def test_create_dashboard_server_binds_requested_port(self) -> None:
        probe = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
        probe.close()
        server, bound = dash.create_dashboard_server(
            "127.0.0.1", port, _QuietHandler, max_tries=1
        )
        try:
            self.assertEqual(bound, port)
        finally:
            server.server_close()

    def test_create_dashboard_server_falls_back_when_busy(self) -> None:
        occupied = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        occupied.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 0)
        occupied.bind(("127.0.0.1", 0))
        occupied.listen(1)
        port = occupied.getsockname()[1]
        prev = dash.DashboardHTTPServer.allow_reuse_address
        dash.DashboardHTTPServer.allow_reuse_address = False
        try:
            server, bound = dash.create_dashboard_server(
                "127.0.0.1", port, _QuietHandler, max_tries=10
            )
            try:
                self.assertNotEqual(bound, port)
                self.assertGreaterEqual(bound, port + 1)
                self.assertLessEqual(bound, port + 9)
            finally:
                server.server_close()
        finally:
            dash.DashboardHTTPServer.allow_reuse_address = prev
            occupied.close()

    def test_create_dashboard_server_raises_when_all_ports_busy(self) -> None:
        with mock.patch.object(
            dash,
            "DashboardHTTPServer",
            side_effect=OSError(98, "Address already in use"),
        ):
            with self.assertRaises(OSError):
                dash.create_dashboard_server(
                    "127.0.0.1", 8765, _QuietHandler, max_tries=10
                )


if __name__ == "__main__":
    unittest.main()
