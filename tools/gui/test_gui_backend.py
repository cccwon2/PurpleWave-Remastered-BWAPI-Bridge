#!/usr/bin/env python3
"""Unit tests for tools/gui/gui_backend.py (headless; no tkinter required)."""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

_HERE = Path(__file__).resolve().parent
if str(_HERE) not in sys.path:
    sys.path.insert(0, str(_HERE))

import gui_backend as gb  # noqa: E402


class PresetTests(unittest.TestCase):
    def test_fallback_when_missing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "tools").mkdir()
            (root / "scripts").mkdir()
            data = gb.load_presets(presets_path=root / "missing.json", repo_root=root)
            self.assertTrue(data["_fallback"])
            self.assertIn("purplewave", data["presets"])
            self.assertIn("stardust", data["presets"])
            self.assertIn("bananabrain", data["presets"])
            choices = gb.list_preset_choices(data)
            self.assertEqual(len(choices), 3)
            self.assertEqual([c["id"].lower() for c in choices], list(gb.GUI_PRESET_IDS))
            self.assertEqual(choices[0]["name"], "PurpleWave")
            self.assertEqual(choices[1]["name"], "Stardust")
            self.assertEqual(choices[2]["name"], "BananaBrain")

    def test_load_from_json(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            path = root / "presets.json"
            path.write_text(
                json.dumps(
                    {
                        "schemaVersion": 1,
                        "presets": {
                            "krasi0": {
                                "name": "krasi0",
                                "race": "Terran",
                                "botType": "NativeExe",
                                "defaultPath": r"C:\Bots\krasi0\krasi0.exe",
                            }
                        },
                    }
                ),
                encoding="utf-8",
            )
            data = gb.load_presets(presets_path=path, repo_root=root)
            self.assertFalse(data["_fallback"])
            # krasi0-only JSON → GUI fills PurpleWave/Stardust/BananaBrain from FALLBACK.
            choices = gb.list_preset_choices(data)
            self.assertEqual(len(choices), 3)
            self.assertEqual([c["id"].lower() for c in choices], list(gb.GUI_PRESET_IDS))
            self.assertEqual(choices[0]["botType"], "JavaJar")
            self.assertEqual(choices[1]["botType"], "NativeExe")
            self.assertEqual(choices[2]["botType"], "NativeExe")

    def test_preset_choices_gui_trio(self) -> None:
        data = {
            "schemaVersion": 1,
            "presets": {
                "PurpleWave": {
                    "name": "PurpleWave",
                    "botType": "JavaJar",
                    "defaultPath": r"C:\Bots\PW\PurpleWave.jar",
                },
                "stardust": {
                    "name": "Stardust",
                    "botType": "NativeExe",
                    "defaultPath": r"native\build-win32\Release\bwapi-dll-host.exe",
                },
                "bananabrain": {
                    "name": "BananaBrain",
                    "botType": "NativeExe",
                    "defaultPath": r"native\build-win32\Release\bwapi-dll-host.exe",
                },
                "krasi0": {
                    "name": "krasi0",
                    "botType": "NativeExe",
                    "defaultPath": r"C:\Bots\krasi0\krasi0.exe",
                },
                "monster": {"name": "Monster", "botType": "JavaJar"},
            },
            "_fallback": False,
        }
        choices = gb.list_preset_choices(data)
        self.assertEqual(len(choices), 3)
        self.assertEqual([c["id"].lower() for c in choices], list(gb.GUI_PRESET_IDS))
        self.assertEqual(choices[0]["name"], "PurpleWave")
        self.assertEqual(choices[1]["name"], "Stardust")
        self.assertEqual(choices[2]["name"], "BananaBrain")

        with tempfile.TemporaryDirectory() as tmp:
            be_root = Path(tmp)
            (be_root / "tools").mkdir()
            (be_root / "scripts").mkdir()
            be = gb.GuiBackend(repo_root=be_root, demo=True)
            be.presets = data
            ui = be.preset_choices()
            self.assertEqual(len(ui), 3)
            self.assertEqual(ui[0]["id"].lower(), "purplewave")
            self.assertEqual(ui[1]["id"].lower(), "stardust")
            self.assertEqual(ui[2]["id"].lower(), "bananabrain")


class BridgeIniTests(unittest.TestCase):
    def test_read_defaults_when_missing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "bridge.ini"
            payload = gb.read_bridge_ini(path)
            self.assertTrue(payload["missing"])
            self.assertEqual(payload["dedup_window_frames"], 48)
            self.assertEqual(payload["hot_command_rate_limit_frames"], 24)
            self.assertEqual(payload["log_verbosity"], 0)
            self.assertFalse(payload["pause_bot_commands"])

    def test_write_and_read_roundtrip(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "bridge.ini"
            path.write_text(
                "[pluto]\n"
                "hot_rate_limit_frames=10\n"
                "dedup_window_frames=20\n"
                "log_verbosity=1\n"
                "pause_bot_commands=0\n"
                "other_key=keep_me\n",
                encoding="utf-8",
            )
            before = gb.read_bridge_ini(path)
            self.assertEqual(before["hot_command_rate_limit_frames"], 10)
            self.assertEqual(before["dedup_window_frames"], 20)

            updated = gb.write_bridge_ini(
                path,
                {
                    "hot_command_rate_limit_frames": 33,
                    "dedup_window_frames": 44,
                    "log_verbosity": 2,
                    "pause_bot_commands": True,
                },
            )
            self.assertEqual(updated["hot_command_rate_limit_frames"], 33)
            self.assertEqual(updated["dedup_window_frames"], 44)
            self.assertEqual(updated["log_verbosity"], 2)
            self.assertTrue(updated["pause_bot_commands"])
            text = path.read_text(encoding="utf-8")
            self.assertIn("hot_rate_limit_frames=33", text)
            self.assertIn("other_key=keep_me", text)
            self.assertIn("pause_bot_commands=1", text)

    def test_validate_rejects_bad_values(self) -> None:
        ok, err = gb.validate_config_updates({"log_verbosity": 9})
        self.assertIsNone(ok)
        self.assertIn("log_verbosity", err or "")
        ok, err = gb.validate_config_updates({"unknown_key": 1})
        self.assertIsNone(ok)
        ok, err = gb.validate_config_updates(
            {"dedup_window_frames": 12, "pause_bot_commands": True}
        )
        self.assertIsNotNone(ok)
        self.assertIsNone(err)

    def test_create_pluto_section_when_absent(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "bridge.ini"
            path.write_text("[other]\nfoo=1\n", encoding="utf-8")
            gb.write_bridge_ini(path, {"dedup_window_frames": 99})
            text = path.read_text(encoding="utf-8")
            self.assertIn("[pluto]", text)
            self.assertIn("dedup_window_frames=99", text)
            self.assertIn("foo=1", text)


class HistoryCsvTests(unittest.TestCase):
    def test_parse_and_win_rate(self) -> None:
        csv_text = (
            "timestamp,map,opponent,result,frames,packets_submitted,revision,notes\n"
            "2026-11-28T10:00:00,MapA,Zerg,win,100,50,r1,\n"
            "2026-11-28T11:00:00,MapB,Terran,loss,200,80,r1,\n"
            "2026-11-28T12:00:00,MapC,Protoss,draw,300,90,r1,\n"
            "2026-11-28T13:00:00,MapD,Zerg,win,400,100,r1,note\n"
        )
        parsed = gb.parse_history_csv(csv_text, recent_n=3)
        self.assertEqual(parsed["wins"], 2)
        self.assertEqual(parsed["losses"], 1)
        self.assertEqual(parsed["draws"], 1)
        self.assertAlmostEqual(parsed["win_rate"], 2 / 3, places=4)
        self.assertEqual(len(parsed["recent"]), 3)
        # newest first (reverse file order)
        self.assertEqual(parsed["recent"][0]["map"], "MapD")

    def test_empty_and_missing_result(self) -> None:
        self.assertEqual(gb.parse_history_csv("")["recent"], [])
        bad = "a,b,c\n1,2,3\n"
        self.assertEqual(gb.parse_history_csv(bad)["recent"], [])

    def test_load_history_missing_file(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "history.csv"
            payload = gb.load_history(path)
            self.assertTrue(payload["history_missing"])


class CommandAssemblyTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        (self.root / "tools" / "bot-presets").mkdir(parents=True)
        (self.root / "scripts").mkdir()
        (self.root / "tools" / "dashboard").mkdir(parents=True)
        (self.root / "tools" / "overlay").mkdir(parents=True)
        (self.root / "tools" / "report-site").mkdir(parents=True)
        for name in (
            "scripts/Start-RemasterBot.ps1",
            "scripts/Run-MatchSeries.ps1",
            "tools/dashboard/Start-Dashboard.ps1",
            "tools/overlay/Start-Overlay.ps1",
            "tools/report-site/Build-ReportSite.ps1",
        ):
            p = self.root / name
            p.write_text("# stub\n", encoding="utf-8")
        (self.root / "tools" / "bot-presets" / "presets.json").write_text(
            json.dumps(
                {
                    "schemaVersion": 1,
                    "presets": {
                        "purplewave": {
                            "name": "PurpleWave",
                            "botType": "JavaJar",
                            "defaultPath": r"C:\Bots\PW\PurpleWave.jar",
                            "javaArgs": ["-Xmx1024m", "-Dpurplewave.jbwapi.sync=true"],
                        },
                        "stardust": {
                            "name": "Stardust",
                            "botType": "NativeExe",
                            "defaultPath": r"native\build-win32\Release\bwapi-dll-host.exe",
                            "exeArgs": [
                                "--dll",
                                r"C:\Bots\Stardust\Stardust.dll",
                                "--cwd",
                                r"C:\Bots\Stardust",
                            ],
                        },
                        "bananabrain": {
                            "name": "BananaBrain",
                            "botType": "NativeExe",
                            "defaultPath": r"native\build-win32\Release\bwapi-dll-host.exe",
                            "exeArgs": [
                                "--dll",
                                r"C:\Bots\BananaBrain\BananaBrain.dll",
                                "--cwd",
                                r"C:\Bots\BananaBrain",
                            ],
                        },
                        "krasi0": {
                            "name": "krasi0",
                            "botType": "NativeExe",
                            "defaultPath": r"C:\Bots\krasi0\krasi0.exe",
                            "exeArgs": ["--quiet", "--flag-b"],
                        },
                    },
                }
            ),
            encoding="utf-8",
        )

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def test_assemble_java_jar_with_flags(self) -> None:
        presets = gb.load_presets(
            presets_path=self.root / "tools" / "bot-presets" / "presets.json",
            repo_root=self.root,
        )
        opts = gb.LaunchOptions(
            preset_id="purplewave",
            bot_path="",
            game_working_directory=r"C:\SCR",
            bridge_dir=r"C:\bridge",
            force=True,
            single_match=True,
            skip_attach=True,
            skip_match_report=True,
        )
        argv = gb.assemble_remaster_bot_command(
            opts, repo_root=self.root, presets=presets
        )
        joined = " ".join(argv)
        self.assertIn("Start-RemasterBot.ps1", joined)
        self.assertIn("-BotType", argv)
        self.assertIn("JavaJar", argv)
        self.assertIn("-JarPath", argv)
        self.assertIn(r"C:\Bots\PW\PurpleWave.jar", argv)
        self.assertIn("-Force", argv)
        self.assertIn("-SingleMatch", argv)
        self.assertIn("-SkipAttach", argv)
        self.assertIn("-SkipMatchReport", argv)
        self.assertIn("-GameWorkingDirectory", argv)
        self.assertIn("-BridgeDir", argv)
        # Colon form so -Xmx… is not parsed as a switch under pwsh -File.
        java_tok = [a for a in argv if a.startswith("-JavaArgs:")]
        self.assertEqual(len(java_tok), 1)
        self.assertEqual(
            java_tok[0], "-JavaArgs:-Xmx1024m,-Dpurplewave.jbwapi.sync=true"
        )

    def test_assemble_native_exe(self) -> None:
        presets = gb.load_presets(
            presets_path=self.root / "tools" / "bot-presets" / "presets.json",
            repo_root=self.root,
        )
        opts = gb.LaunchOptions(preset_id="krasi0", bot_path=r"D:\custom\bot.exe")
        argv = gb.assemble_remaster_bot_command(
            opts, repo_root=self.root, presets=presets
        )
        self.assertIn("NativeExe", argv)
        self.assertIn("-ExePath", argv)
        self.assertIn(r"D:\custom\bot.exe", argv)
        # Colon form so --quiet is not parsed as a switch under pwsh -File.
        exe_tok = [a for a in argv if a.startswith("-ExeArgs:")]
        self.assertEqual(len(exe_tok), 1)
        self.assertEqual(exe_tok[0], "-ExeArgs:--quiet,--flag-b")

    def test_assemble_dll_host_stardust(self) -> None:
        presets = gb.load_presets(
            presets_path=self.root / "tools" / "bot-presets" / "presets.json",
            repo_root=self.root,
        )
        opts = gb.LaunchOptions(preset_id="stardust", bot_path="")
        argv = gb.assemble_remaster_bot_command(
            opts, repo_root=self.root, presets=presets
        )
        self.assertIn("NativeExe", argv)
        self.assertIn("-ExePath", argv)
        exe_idx = argv.index("-ExePath")
        self.assertTrue(
            argv[exe_idx + 1].endswith("bwapi-dll-host.exe"),
            argv[exe_idx + 1],
        )
        self.assertTrue(Path(argv[exe_idx + 1]).is_absolute(), argv[exe_idx + 1])
        exe_tok = [a for a in argv if a.startswith("-ExeArgs:")]
        self.assertEqual(len(exe_tok), 1)
        self.assertEqual(
            exe_tok[0],
            r"-ExeArgs:--dll,C:\Bots\Stardust\Stardust.dll,--cwd,C:\Bots\Stardust",
        )

    def test_assemble_side_tools(self) -> None:
        dash = gb.assemble_dashboard_command(
            repo_root=self.root, demo=True, bridge_dir=str(self.root / "bridge")
        )
        self.assertIn("Start-Dashboard.ps1", " ".join(dash))
        self.assertIn("-Demo", dash)
        overlay = gb.assemble_overlay_command(repo_root=self.root, demo=True)
        self.assertIn("Start-Overlay.ps1", " ".join(overlay))
        report = gb.assemble_report_site_command(repo_root=self.root, demo=True)
        self.assertIn("Build-ReportSite.ps1", " ".join(report))
        series = gb.assemble_match_series_command(
            gb.LaunchOptions(force=True, bridge_dir="B"), repo_root=self.root
        )
        self.assertIn("Run-MatchSeries.ps1", " ".join(series))
        self.assertIn("-Force", series)


class DemoStateTests(unittest.TestCase):
    def test_demo_bundle(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "tools").mkdir()
            (root / "scripts").mkdir()
            be = gb.GuiBackend(repo_root=root, demo=True)
            state = be.demo_state()
            self.assertTrue(state["demo"])
            self.assertTrue(state["presets"])
            self.assertIn("dedup_window_frames", state["config"])
            self.assertGreaterEqual(len(state["history"]["recent"]), 1)
            self.assertIn("frame", state["telemetry"])
            self.assertEqual(state["health"]["overall"], "WARN")
            self.assertTrue(state["log_lines"])

    def test_demo_config_save_is_memory_only(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "tools").mkdir()
            (root / "scripts").mkdir()
            bridge = root / "bridge"
            bridge.mkdir()
            ini = bridge / "bridge.ini"
            be = gb.GuiBackend(repo_root=root, bridge_dir=str(bridge), demo=True)
            be.save_config(
                {
                    "dedup_window_frames": 77,
                    "hot_command_rate_limit_frames": 11,
                    "log_verbosity": 2,
                    "pause_bot_commands": True,
                }
            )
            self.assertFalse(ini.exists())
            cfg = be.get_config()
            self.assertEqual(cfg["dedup_window_frames"], 77)
            be.reset_config()
            self.assertEqual(be.get_config()["dedup_window_frames"], 48)

    def test_demo_start_does_not_spawn(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "tools").mkdir()
            (root / "scripts").mkdir()
            (root / "scripts" / "Start-RemasterBot.ps1").write_text("#", encoding="utf-8")
            be = gb.GuiBackend(repo_root=root, demo=True)
            argv = be.start_bot(gb.LaunchOptions(preset_id="purplewave", force=True))
            self.assertIn("Start-RemasterBot.ps1", " ".join(argv))
            # No real Popen attached in demo
            job = be.processes.jobs.get("bot")
            self.assertIsNotNone(job)
            self.assertIsNone(job.proc)  # type: ignore[union-attr]
            be.stop_bot()


class TelemetryFilterTests(unittest.TestCase):
    def test_parse_telemetry_and_filter(self) -> None:
        line = (
            '{"stage":"jbwapi_unit_commands_result","frame":480,'
            '"ingress":100,"encoded":90,"deduped":40,"rate_limited":1,'
            '"packets_submitted":200,"revision":"t"}'
        )
        tel = gb.parse_telemetry(line + "\nERROR boom\nmatch winner=true\n")
        self.assertEqual(tel["frame"], 480)
        self.assertGreater(tel["apm"], 0)
        self.assertAlmostEqual(tel["dedup_pct"], 40.0, places=1)
        lines = ["ERROR x", line, "match end", "hello"]
        self.assertEqual(len(gb.filter_log_lines(lines, "errors")), 1)
        self.assertEqual(len(gb.filter_log_lines(lines, "commands")), 1)
        self.assertEqual(len(gb.filter_log_lines(lines, "match")), 1)
        self.assertEqual(len(gb.filter_log_lines(lines, "all")), 4)


class HealthTests(unittest.TestCase):
    def test_demo_health_badges(self) -> None:
        result = gb.check_environment(demo=True)
        statuses = {c["name"]: c["status"] for c in result["checks"]}
        self.assertEqual(statuses["PowerShell"], "PASS")
        self.assertIn(result["overall"], ("PASS", "WARN", "FAIL"))


class DashboardUrlTests(unittest.TestCase):
    def test_parse_dashboard_url(self) -> None:
        self.assertEqual(
            gb.parse_dashboard_url(
                "[dashboard] Starting dashboard → http://127.0.0.1:8765/"
            ),
            "http://127.0.0.1:8765/",
        )
        # ProcessManager prefixes server.py's post-bind banner with [dashboard].
        self.assertEqual(
            gb.parse_dashboard_url(
                "[dashboard] bridge dashboard (live) http://127.0.0.1:8772/"
            ),
            "http://127.0.0.1:8772/",
        )
        self.assertEqual(
            gb.parse_dashboard_url(
                "[dashboard] bridge dashboard (demo) http://127.0.0.1:8765/"
            ),
            "http://127.0.0.1:8765/",
        )
        self.assertEqual(
            gb.parse_dashboard_url("ready at http://localhost:9000"),
            "http://localhost:9000",
        )
        self.assertIsNone(gb.parse_dashboard_url("no url here"))
        self.assertIsNone(gb.parse_dashboard_url(""))
        # URL-less launcher line must not invent a default.
        self.assertIsNone(gb.parse_dashboard_url("[dashboard] Starting dashboard..."))


class OverlayReuseTests(unittest.TestCase):
    def test_open_overlay_already_running_does_not_start(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "tools" / "overlay").mkdir(parents=True)
            (root / "scripts").mkdir()
            (root / "tools" / "overlay" / "Start-Overlay.ps1").write_text(
                "# stub\n", encoding="utf-8"
            )
            be = gb.GuiBackend(repo_root=root, demo=False)
            proc = subprocess.Popen(
                [sys.executable, "-c", "import time; time.sleep(60)"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            try:
                job = gb.ManagedProcess(
                    name="overlay",
                    argv=["placeholder"],
                    proc=proc,
                    started_at=time.time(),
                )
                be.processes.jobs["overlay"] = job
                self.assertTrue(be.processes.is_running("overlay"))

                with mock.patch.object(
                    be.processes, "start", wraps=be.processes.start
                ) as start_mock:
                    argv = be.open_overlay()
                    start_mock.assert_not_called()

                self.assertIs(be.processes.jobs["overlay"].proc, proc)
                self.assertTrue(be.processes.is_running("overlay"))
                self.assertIn("Start-Overlay.ps1", " ".join(argv))
                lines = be.processes.drain_output()
                self.assertTrue(
                    any("[overlay] already running" in line for line in lines),
                    lines,
                )
            finally:
                proc.kill()
                proc.wait(timeout=5)


if __name__ == "__main__":
    unittest.main()
