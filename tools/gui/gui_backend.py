#!/usr/bin/env python3
"""Headless backend for the Remaster bridge desktop GUI control panel.

Stdlib only. Separated from tkinter so CI can exercise presets, bridge.ini,
history.csv, command assembly, demo state, and health checks without a display.
"""

from __future__ import annotations

import csv
import io
import json
import os
import queue
import re
import shutil
import subprocess
import sys
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Sequence, Tuple

FPS = 24
RECENT_HISTORY = 20
DEFAULT_BRIDGE_REL = Path("native") / "build-win32" / "Release"
DEFAULT_SCR = r"C:\Program Files (x86)\StarCraft\x86"
DEFAULT_PRESETS_REL = Path("tools") / "bot-presets" / "presets.json"
STAGE_RESULT = "jbwapi_unit_commands_result"

# GUI / API names → [pluto] bridge.ini keys (aligned with dashboard + user blurb).
API_TO_INI = {
    "hot_command_rate_limit_frames": "hot_rate_limit_frames",
    "dedup_window_frames": "dedup_window_frames",
    "log_verbosity": "log_verbosity",
    "pause_bot_commands": "pause_bot_commands",
}
CONFIG_DEFAULTS: Dict[str, Any] = {
    "hot_command_rate_limit_frames": 24,
    "dedup_window_frames": 48,
    "log_verbosity": 0,
    "pause_bot_commands": False,
}

# GUI dropdown order (case-insensitive id match against presets.json).
GUI_PRESET_IDS: Tuple[str, ...] = ("purplewave", "stardust", "bananabrain")

FALLBACK_PRESETS: Dict[str, Any] = {
    "schemaVersion": 1,
    "presets": {
        "purplewave": {
            "name": "PurpleWave",
            "race": "Protoss",
            "botType": "JavaJar",
            "defaultPath": r"C:\Bots\PurpleWave\PurpleWave.jar",
            "javaArgs": ["-Xmx1024m", "-Dpurplewave.jbwapi.sync=true"],
            "exeArgs": [],
            "requiredDirs": [
                r"bwapi-data\AI",
                r"bwapi-data\read",
                r"bwapi-data\write",
            ],
            "notes": "Fallback PurpleWave preset (presets.json missing).",
        },
        "stardust": {
            "name": "Stardust",
            "race": "Protoss",
            "botType": "NativeExe",
            "defaultPath": r"native\build-win32\Release\bwapi-dll-host.exe",
            "javaArgs": [],
            "exeArgs": [
                "--dll",
                r"C:\Bots\Stardust\Stardust.dll",
                "--cwd",
                r"C:\Bots\Stardust",
            ],
            "requiredDirs": [
                r"bwapi-data\AI",
                r"bwapi-data\read",
                r"bwapi-data\write",
            ],
            "notes": "Fallback Stardust AIModule DLL host preset.",
        },
        "bananabrain": {
            "name": "BananaBrain",
            "race": "Zerg",
            "botType": "NativeExe",
            "defaultPath": r"native\build-win32\Release\bwapi-dll-host.exe",
            "javaArgs": [],
            "exeArgs": [
                "--dll",
                r"C:\Bots\BananaBrain\BananaBrain.dll",
                "--cwd",
                r"C:\Bots\BananaBrain",
            ],
            "requiredDirs": [
                r"bwapi-data\AI",
                r"bwapi-data\read",
                r"bwapi-data\write",
            ],
            "notes": "Fallback BananaBrain AIModule DLL host preset.",
        },
    },
}

RE_INT_FIELD = re.compile(
    r'"(%s)"\s*:\s*(-?\d+)'
    % "|".join(
        (
            "frame",
            "ingress",
            "encoded",
            "deduped",
            "rate_limited",
            "packets_submitted",
            "rejected",
            "unsupported",
            "select_groups",
        )
    )
)
RE_STAGE = re.compile(r'"stage"\s*:\s*"([^"]+)"')
RE_REVISION = re.compile(r'"revision"\s*:\s*"([^"]*)"')
# Start-Dashboard.ps1 / server banners: http://127.0.0.1:8765/ or localhost.
RE_DASHBOARD_URL = re.compile(
    r"https?://(?:127\.0\.0\.1|localhost):\d+(?:/[^\s]*)?",
    re.IGNORECASE,
)
DEFAULT_DASHBOARD_URL = "http://127.0.0.1:8765/"


def parse_dashboard_url(text: str) -> Optional[str]:
    """Extract the first http(s)://127.0.0.1:<port> or localhost URL from log text."""
    if not text:
        return None
    match = RE_DASHBOARD_URL.search(text)
    if not match:
        return None
    return match.group(0).rstrip(".,;)'")


def find_repo_root(start: Optional[Path] = None) -> Path:
    """Walk parents looking for tools/ + scripts/ (repo root)."""
    cur = (start or Path(__file__).resolve()).resolve()
    if cur.is_file():
        cur = cur.parent
    for candidate in [cur, *cur.parents]:
        if (candidate / "tools").is_dir() and (candidate / "scripts").is_dir():
            return candidate
    # Fallback: tools/gui → repo root
    return Path(__file__).resolve().parents[2]


def bridge_apm(packets_submitted: int, frame: int) -> float:
    game_minutes = max(frame, 1) / float(FPS * 60)
    return float(packets_submitted) / game_minutes


def _safe_rate(num: int, den: int) -> float:
    return float(num) / float(max(den, 1))


# ---------------------------------------------------------------------------
# Presets
# ---------------------------------------------------------------------------


def load_presets(presets_path: Optional[Path] = None, repo_root: Optional[Path] = None) -> Dict[str, Any]:
    """Load tools/bot-presets/presets.json or return built-in GUI fallback presets."""
    root = repo_root or find_repo_root()
    path = presets_path or (root / DEFAULT_PRESETS_REL)
    if path.is_file():
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            data = None
        if isinstance(data, dict) and isinstance(data.get("presets"), dict) and data["presets"]:
            out = dict(data)
            out["_source"] = str(path)
            out["_fallback"] = False
            return out
    out = json.loads(json.dumps(FALLBACK_PRESETS))
    out["_source"] = None
    out["_fallback"] = True
    return out


def _preset_choice_from_meta(pid: str, meta: Dict[str, Any]) -> Dict[str, str]:
    return {
        "id": str(pid),
        "name": str(meta.get("name") or pid),
        "race": str(meta.get("race") or ""),
        "botType": str(meta.get("botType") or "JavaJar"),
        "defaultPath": str(meta.get("defaultPath") or ""),
    }


def list_preset_choices(presets: Optional[Dict[str, Any]] = None) -> List[Dict[str, str]]:
    """Return GUI preset dropdown choices — PurpleWave / Stardust / BananaBrain.

    Filters loaded presets to GUI_PRESET_IDS (case-insensitive). Missing ids are
    filled from FALLBACK_PRESETS so the dropdown always has all three.
    """
    data = presets or load_presets()
    table = data.get("presets") or {}
    by_id: Dict[str, Tuple[str, Dict[str, Any]]] = {}
    if isinstance(table, dict):
        for pid, meta in table.items():
            if not isinstance(meta, dict):
                continue
            by_id[str(pid).lower()] = (str(pid), meta)

    choices: List[Dict[str, str]] = []
    for want in GUI_PRESET_IDS:
        if want in by_id:
            pid, meta = by_id[want]
            choices.append(_preset_choice_from_meta(pid, meta))
            continue
        fallback_meta = FALLBACK_PRESETS["presets"].get(want)
        if isinstance(fallback_meta, dict):
            choices.append(_preset_choice_from_meta(want, fallback_meta))
    return choices


def resolve_bot_path(path: str, *, repo_root: Path) -> str:
    """Resolve relative bot/host paths against the repo root; leave absolute paths."""
    if not path:
        return path
    # Windows drive-style absolute (C:\...) — keep as-is even on Linux CI hosts.
    if len(path) >= 2 and path[1] == ":" and path[0].isalpha():
        return path
    # Normalize Windows separators so relative paths resolve on Linux CI too.
    normalized = path.replace("\\", "/")
    p = Path(normalized)
    if p.is_absolute():
        return str(p)
    return str((repo_root / normalized).resolve())


# ---------------------------------------------------------------------------
# bridge.ini
# ---------------------------------------------------------------------------


def default_config_payload(config_path: str, *, missing: bool, demo: bool) -> Dict[str, Any]:
    payload: Dict[str, Any] = {
        "demo": demo,
        "config_path": config_path,
        "missing": missing,
        "ini_keys": dict(API_TO_INI),
    }
    payload.update(CONFIG_DEFAULTS)
    return payload


def _parse_ini_bool(raw: str) -> bool:
    return raw.strip().lower() in ("1", "true", "yes", "on")


def _format_ini_value(api_key: str, value: Any) -> str:
    if api_key == "pause_bot_commands":
        return "1" if bool(value) else "0"
    return str(int(value))


def validate_config_updates(body: Dict[str, Any]) -> Tuple[Optional[Dict[str, Any]], Optional[str]]:
    if not isinstance(body, dict):
        return None, "body must be a dict"
    updates: Dict[str, Any] = {}
    for key, value in body.items():
        if key in ("demo", "config_path", "missing", "ini_keys"):
            continue
        if key not in API_TO_INI:
            return None, f"unknown key: {key}"
        if key == "pause_bot_commands":
            if isinstance(value, str):
                value = _parse_ini_bool(value)
            if not isinstance(value, bool):
                return None, "pause_bot_commands must be boolean"
            updates[key] = value
        elif key == "log_verbosity":
            try:
                iv = int(value)
            except (TypeError, ValueError):
                return None, "log_verbosity must be int 0-2"
            if iv < 0 or iv > 2:
                return None, "log_verbosity must be int 0-2"
            updates[key] = iv
        else:
            try:
                iv = int(value)
            except (TypeError, ValueError):
                return None, f"{key} must be int >= 0"
            if iv < 0:
                return None, f"{key} must be int >= 0"
            updates[key] = iv
    return updates, None


def read_bridge_ini(path: Path) -> Dict[str, Any]:
    """Read mapped config fields from bridge.ini [pluto]. Missing file → defaults."""
    payload = default_config_payload(str(path), missing=not path.is_file(), demo=False)
    if not path.is_file():
        return payload
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        payload["missing"] = True
        return payload

    section: Optional[str] = None
    raw: Dict[str, str] = {}
    for line in text.splitlines():
        stripped = line.strip()
        if not stripped or stripped.startswith(";") or stripped.startswith("#"):
            continue
        if stripped.startswith("[") and stripped.endswith("]"):
            section = stripped[1:-1].strip().lower()
            continue
        if section != "pluto":
            continue
        if "=" not in stripped:
            continue
        key, _, val = stripped.partition("=")
        raw[key.strip().lower()] = val.strip()

    if "hot_rate_limit_frames" in raw:
        try:
            payload["hot_command_rate_limit_frames"] = max(0, int(raw["hot_rate_limit_frames"]))
        except ValueError:
            pass
    if "dedup_window_frames" in raw:
        try:
            payload["dedup_window_frames"] = max(0, int(raw["dedup_window_frames"]))
        except ValueError:
            pass
    if "log_verbosity" in raw:
        try:
            payload["log_verbosity"] = max(0, min(2, int(raw["log_verbosity"])))
        except ValueError:
            pass
    if "pause_bot_commands" in raw:
        payload["pause_bot_commands"] = _parse_ini_bool(raw["pause_bot_commands"])
    payload["missing"] = False
    return payload


def write_bridge_ini(path: Path, api_updates: Dict[str, Any]) -> Dict[str, Any]:
    """Merge API-named updates into [pluto], preserving other sections/keys."""
    validated, err = validate_config_updates(api_updates)
    if err or validated is None:
        raise ValueError(err or "invalid updates")
    path.parent.mkdir(parents=True, exist_ok=True)
    existing = ""
    if path.is_file():
        existing = path.read_text(encoding="utf-8", errors="replace")

    lines = existing.splitlines()
    out: List[str] = []
    section: Optional[str] = None
    in_pluto = False
    pluto_seen = False
    written_keys: set = set()
    ini_updates = {API_TO_INI[k]: _format_ini_value(k, v) for k, v in validated.items()}

    def flush_missing_pluto_keys() -> None:
        for ini_key, val in ini_updates.items():
            if ini_key not in written_keys:
                out.append(f"{ini_key}={val}")
                written_keys.add(ini_key)

    for line in lines:
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            if in_pluto:
                flush_missing_pluto_keys()
            section = stripped[1:-1].strip()
            in_pluto = section.lower() == "pluto"
            if in_pluto:
                pluto_seen = True
            out.append(line)
            continue
        if (
            in_pluto
            and "=" in stripped
            and not stripped.startswith(";")
            and not stripped.startswith("#")
        ):
            key = stripped.split("=", 1)[0].strip().lower()
            if key in ini_updates:
                out.append(f"{key}={ini_updates[key]}")
                written_keys.add(key)
                continue
        out.append(line)

    if in_pluto:
        flush_missing_pluto_keys()
    if not pluto_seen:
        if out and out[-1].strip() != "":
            out.append("")
        out.append("[pluto]")
        for ini_key, val in ini_updates.items():
            out.append(f"{ini_key}={val}")
            written_keys.add(ini_key)

    text = "\n".join(out)
    if text and not text.endswith("\n"):
        text += "\n"
    path.write_text(text, encoding="utf-8")
    return read_bridge_ini(path)


# ---------------------------------------------------------------------------
# history.csv
# ---------------------------------------------------------------------------


def parse_history_csv(text: str, recent_n: int = RECENT_HISTORY) -> Dict[str, Any]:
    """Parse reports/history.csv into win-rate summary + recent rows."""
    empty = {
        "wins": 0,
        "losses": 0,
        "draws": 0,
        "unknown": 0,
        "win_rate": 0.0,
        "recent": [],
    }
    if not text.strip():
        return dict(empty)

    reader = csv.DictReader(io.StringIO(text))
    if reader.fieldnames is None:
        return dict(empty)
    fieldnames = {h.strip() for h in reader.fieldnames if h}
    if "result" not in fieldnames:
        return dict(empty)

    wins = losses = draws = unknown = 0
    rows: List[Dict[str, Any]] = []
    for raw in reader:
        if raw is None:
            continue
        result = (raw.get("result") or "unknown").strip().lower()
        if result == "win":
            wins += 1
        elif result == "loss":
            losses += 1
        elif result == "draw":
            draws += 1
        else:
            result = "unknown"
            unknown += 1

        def _int(key: str) -> int:
            try:
                return int(float((raw.get(key) or "0").strip() or "0"))
            except ValueError:
                return 0

        rows.append(
            {
                "timestamp": (raw.get("timestamp") or "").strip(),
                "map": (raw.get("map") or "").strip(),
                "opponent": (raw.get("opponent") or "").strip(),
                "result": result,
                "frames": _int("frames"),
                "packets_submitted": _int("packets_submitted"),
                "revision": (raw.get("revision") or "").strip(),
                "notes": (raw.get("notes") or "").strip(),
            }
        )

    decided = wins + losses
    win_rate = (float(wins) / float(decided)) if decided else 0.0
    recent = list(reversed(rows))[:recent_n]
    return {
        "wins": wins,
        "losses": losses,
        "draws": draws,
        "unknown": unknown,
        "win_rate": round(win_rate, 4),
        "recent": recent,
    }


def load_history(path: Path, recent_n: int = RECENT_HISTORY) -> Dict[str, Any]:
    if not path.is_file():
        payload = parse_history_csv("", recent_n=recent_n)
        payload["history_missing"] = True
        payload["history_path"] = str(path)
        return payload
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        payload = parse_history_csv("", recent_n=recent_n)
        payload["history_missing"] = True
        payload["history_path"] = str(path)
        return payload
    payload = parse_history_csv(text, recent_n=recent_n)
    payload["history_missing"] = False
    payload["history_path"] = str(path)
    return payload


# ---------------------------------------------------------------------------
# Telemetry / bridge.log
# ---------------------------------------------------------------------------


def parse_result_line(line: str) -> Optional[Dict[str, Any]]:
    if STAGE_RESULT not in line:
        return None
    stage_m = RE_STAGE.search(line)
    if not stage_m or stage_m.group(1) != STAGE_RESULT:
        return None
    fields: Dict[str, Any] = {"stage": STAGE_RESULT}
    for m in RE_INT_FIELD.finditer(line):
        fields[m.group(1)] = int(m.group(2))
    rev = RE_REVISION.search(line)
    if rev:
        fields["revision"] = rev.group(1)
    if "frame" not in fields:
        return None
    for key in ("ingress", "encoded", "deduped", "rate_limited", "packets_submitted"):
        fields.setdefault(key, 0)
    return fields


def read_log_tail(path: Path, tail_kb: int = 512) -> str:
    if not path.is_file():
        return ""
    size = path.stat().st_size
    take = min(size, max(0, tail_kb) * 1024)
    with path.open("rb") as fh:
        if take < size:
            fh.seek(size - take)
            data = fh.read()
            nl = data.find(b"\n")
            if nl >= 0:
                data = data[nl + 1 :]
        else:
            data = fh.read()
    return data.decode("utf-8", errors="replace")


def parse_telemetry(text: str) -> Dict[str, Any]:
    """Derive frame / APM / dedup% from bridge.log tail text."""
    max_frame = 0
    life_ingress = 0
    life_deduped = 0
    life_submitted = 0
    revision = ""
    for line in text.splitlines():
        result = parse_result_line(line)
        if not result:
            continue
        frame = int(result["frame"])
        if frame >= max_frame:
            max_frame = frame
            life_ingress = int(result["ingress"])
            life_deduped = int(result["deduped"])
            life_submitted = int(result["packets_submitted"])
            revision = str(result.get("revision") or revision)
    apm = bridge_apm(life_submitted, max_frame) if max_frame else 0.0
    return {
        "frame": max_frame,
        "apm": round(apm, 1),
        "dedup_pct": round(_safe_rate(life_deduped, life_ingress) * 100.0, 1),
        "packets_submitted": life_submitted,
        "revision": revision,
    }


def classify_log_line(line: str) -> str:
    """Return filter bucket: errors | commands | match | other."""
    lower = line.lower()
    if any(tok in lower for tok in ("error", "exception", "fail", "rejected", "fatal")):
        return "errors"
    if STAGE_RESULT in line or "packet_hex" in lower or "unit_command" in lower:
        return "commands"
    if any(tok in lower for tok in ("match", "winner", "game_over", "endgame", "rematch")):
        return "match"
    return "other"


def filter_log_lines(lines: Sequence[str], filt: str) -> List[str]:
    key = (filt or "all").strip().lower()
    if key in ("", "all"):
        return list(lines)
    out: List[str] = []
    for line in lines:
        bucket = classify_log_line(line)
        if key == "errors" and bucket == "errors":
            out.append(line)
        elif key == "commands" and bucket == "commands":
            out.append(line)
        elif key == "match" and bucket == "match":
            out.append(line)
    return out


# ---------------------------------------------------------------------------
# Command assembly
# ---------------------------------------------------------------------------


@dataclass
class LaunchOptions:
    preset_id: str = "purplewave"
    bot_path: str = ""
    game_working_directory: str = DEFAULT_SCR
    bridge_dir: str = ""
    force: bool = False
    single_match: bool = False
    skip_attach: bool = False
    skip_match_report: bool = False
    demo: bool = False


def resolve_pwsh() -> str:
    for name in ("pwsh", "pwsh.exe", "powershell", "powershell.exe"):
        found = shutil.which(name)
        if found:
            return found
    return "pwsh"


def assemble_remaster_bot_command(
    opts: LaunchOptions,
    *,
    repo_root: Optional[Path] = None,
    presets: Optional[Dict[str, Any]] = None,
) -> List[str]:
    """Build argv for scripts/Start-RemasterBot.ps1 (does not execute)."""
    root = repo_root or find_repo_root()
    data = presets or load_presets(repo_root=root)
    preset = (data.get("presets") or {}).get(opts.preset_id) or {}
    bot_type = str(preset.get("botType") or "JavaJar")
    bot_path = opts.bot_path or str(preset.get("defaultPath") or "")
    script = root / "scripts" / "Start-RemasterBot.ps1"
    argv = [
        resolve_pwsh(),
        "-NoProfile",
        "-File",
        str(script),
        "-BotType",
        bot_type,
    ]
    name = str(preset.get("name") or opts.preset_id)
    if name:
        argv += ["-BotName", name]
    if bot_type == "NativeExe":
        if bot_path:
            argv += ["-ExePath", resolve_bot_path(bot_path, repo_root=root)]
        exe_args = preset.get("exeArgs") or []
        if exe_args:
            # Single -ExeArgs for -File binding (repeated switches fail with "specified more than once").
            argv += ["-ExeArgs", ",".join(str(a) for a in exe_args)]
    else:
        if bot_path:
            argv += ["-JarPath", bot_path]
        java_args = preset.get("javaArgs") or []
        if java_args:
            # Single -JavaArgs for -File binding (repeated switches fail with "specified more than once").
            argv += ["-JavaArgs", ",".join(str(a) for a in java_args)]
    if opts.game_working_directory:
        argv += ["-GameWorkingDirectory", opts.game_working_directory]
    if opts.bridge_dir:
        argv += ["-BridgeDir", opts.bridge_dir]
    if opts.force:
        argv.append("-Force")
    if opts.single_match:
        argv.append("-SingleMatch")
    if opts.skip_attach:
        argv.append("-SkipAttach")
    if opts.skip_match_report:
        argv.append("-SkipMatchReport")
    return argv


def assemble_match_series_command(
    opts: LaunchOptions,
    *,
    repo_root: Optional[Path] = None,
) -> List[str]:
    root = repo_root or find_repo_root()
    script = root / "scripts" / "Run-MatchSeries.ps1"
    argv = [resolve_pwsh(), "-NoProfile", "-File", str(script)]
    if opts.game_working_directory:
        argv += ["-GameWorkingDirectory", opts.game_working_directory]
    if opts.bridge_dir:
        argv += ["-BridgeDir", opts.bridge_dir]
    if opts.force:
        argv.append("-Force")
    return argv


def assemble_dashboard_command(
    *,
    repo_root: Optional[Path] = None,
    demo: bool = False,
    bridge_dir: str = "",
) -> List[str]:
    root = repo_root or find_repo_root()
    script = root / "tools" / "dashboard" / "Start-Dashboard.ps1"
    argv = [resolve_pwsh(), "-NoProfile", "-File", str(script)]
    if demo:
        argv.append("-Demo")
    if bridge_dir:
        ini = str(Path(bridge_dir) / "bridge.ini")
        argv += ["-Config", ini]
        log = str(Path(bridge_dir) / "bridge.log")
        argv += ["-Log", log]
    argv += ["-RepoRoot", str(root)]
    return argv


def assemble_overlay_command(
    *,
    repo_root: Optional[Path] = None,
    demo: bool = False,
    bridge_dir: str = "",
) -> List[str]:
    root = repo_root or find_repo_root()
    script = root / "tools" / "overlay" / "Start-Overlay.ps1"
    argv = [resolve_pwsh(), "-NoProfile", "-File", str(script)]
    if demo:
        argv.append("-Demo")
    elif bridge_dir:
        argv += ["-LogPath", str(Path(bridge_dir) / "bridge.log")]
    argv += ["-RepoRoot", str(root)]
    return argv


def assemble_report_site_command(
    *,
    repo_root: Optional[Path] = None,
    demo: bool = False,
) -> List[str]:
    root = repo_root or find_repo_root()
    script = root / "tools" / "report-site" / "Build-ReportSite.ps1"
    argv = [
        resolve_pwsh(),
        "-NoProfile",
        "-File",
        str(script),
        "-ReportsDir",
        str(root / "reports"),
    ]
    if demo:
        argv.append("-Demo")
    return argv


# ---------------------------------------------------------------------------
# Subprocess manager
# ---------------------------------------------------------------------------


@dataclass
class ManagedProcess:
    name: str
    argv: List[str]
    proc: Optional[subprocess.Popen] = None
    thread: Optional[threading.Thread] = None
    started_at: float = 0.0
    returncode: Optional[int] = None


class ProcessManager:
    """Async launcher with stdout/stderr queued lines and safe Stop."""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self.output: "queue.Queue[str]" = queue.Queue()
        self.jobs: Dict[str, ManagedProcess] = {}

    def is_running(self, name: str = "bot") -> bool:
        with self._lock:
            job = self.jobs.get(name)
            if not job or job.proc is None:
                return False
            return job.proc.poll() is None

    def status(self, name: str = "bot") -> str:
        with self._lock:
            job = self.jobs.get(name)
            if not job or job.proc is None:
                return "idle"
            code = job.proc.poll()
            if code is None:
                return "running"
            job.returncode = code
            return f"exited:{code}"

    def start(self, name: str, argv: Sequence[str], *, cwd: Optional[Path] = None) -> ManagedProcess:
        self.stop(name)
        job = ManagedProcess(name=name, argv=list(argv), started_at=time.time())
        creationflags = 0
        if os.name == "nt":
            creationflags = getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0)
        try:
            job.proc = subprocess.Popen(
                list(argv),
                cwd=str(cwd) if cwd else None,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                encoding="utf-8",
                errors="replace",
                bufsize=1,
                creationflags=creationflags,
            )
        except OSError as exc:
            self.output.put(f"[{name}] failed to start: {exc}")
            with self._lock:
                self.jobs[name] = job
            return job

        def _reader() -> None:
            assert job.proc is not None
            stream = job.proc.stdout
            if stream is not None:
                for line in stream:
                    self.output.put(f"[{name}] {line.rstrip()}")
            job.returncode = job.proc.wait()
            self.output.put(f"[{name}] exited rc={job.returncode}")

        job.thread = threading.Thread(target=_reader, name=f"gui-{name}", daemon=True)
        job.thread.start()
        with self._lock:
            self.jobs[name] = job
        self.output.put(f"[{name}] started: {' '.join(argv)}")
        return job

    def stop(self, name: str = "bot", timeout: float = 5.0) -> None:
        with self._lock:
            job = self.jobs.get(name)
        if not job or job.proc is None:
            return
        if job.proc.poll() is not None:
            return
        self.output.put(f"[{name}] stopping…")
        # On Windows, taskkill /T kills the whole tree (e.g. Start-Overlay.ps1 → python.exe).
        tree_killed = False
        if os.name == "nt" and job.proc.pid:
            try:
                subprocess.run(
                    ["taskkill", "/PID", str(job.proc.pid), "/T", "/F"],
                    capture_output=True,
                    text=True,
                    encoding="utf-8",
                    errors="replace",
                    timeout=max(timeout, 1.0) + 2.0,
                    check=False,
                )
                tree_killed = True
            except (OSError, subprocess.TimeoutExpired):
                tree_killed = False
            if tree_killed:
                try:
                    job.proc.wait(timeout=timeout)
                except subprocess.TimeoutExpired:
                    tree_killed = False
        if not tree_killed and job.proc.poll() is None:
            try:
                job.proc.terminate()
            except OSError:
                pass
            try:
                job.proc.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                try:
                    job.proc.kill()
                except OSError:
                    pass
                try:
                    job.proc.wait(timeout=2.0)
                except subprocess.TimeoutExpired:
                    pass
        self.output.put(f"[{name}] stopped")

    def stop_all(self) -> None:
        with self._lock:
            names = list(self.jobs.keys())
        for name in names:
            self.stop(name)

    def drain_output(self, max_items: int = 200) -> List[str]:
        lines: List[str] = []
        for _ in range(max_items):
            try:
                lines.append(self.output.get_nowait())
            except queue.Empty:
                break
        return lines


# ---------------------------------------------------------------------------
# Health checks
# ---------------------------------------------------------------------------


def _which_bits(java: str) -> Tuple[str, str]:
    """Return (path, bitness_hint) for a java executable."""
    bitness = "unknown"
    try:
        proc = subprocess.run(
            [java, "-version"],
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=8,
        )
        blob = (proc.stderr or "") + (proc.stdout or "")
        if re.search(r"64-[Bb]it", blob):
            bitness = "64"
        elif re.search(r"32-[Bb]it|x86", blob):
            bitness = "32"
    except (OSError, subprocess.TimeoutExpired):
        pass
    return java, bitness


def check_environment(
    *,
    repo_root: Optional[Path] = None,
    bridge_dir: str = "",
    game_working_directory: str = DEFAULT_SCR,
    demo: bool = False,
) -> Dict[str, Any]:
    """PASS/WARN/FAIL checklist (PowerShell 7+, Java, SCR, pluto-scr.dll, leftovers)."""
    if demo:
        return demo_health()

    root = repo_root or find_repo_root()
    bdir = Path(bridge_dir) if bridge_dir else (root / DEFAULT_BRIDGE_REL)
    checks: List[Dict[str, str]] = []

    # PowerShell 7+
    pwsh = shutil.which("pwsh") or shutil.which("pwsh.exe")
    if pwsh:
        ver = "unknown"
        try:
            out = subprocess.run(
                [pwsh, "-NoProfile", "-Command", "$PSVersionTable.PSVersion.Major"],
                capture_output=True,
                text=True,
                timeout=8,
            )
            ver = (out.stdout or "").strip() or "unknown"
            major = int(ver.split(".")[0]) if ver and ver[0].isdigit() else 0
            if major >= 7:
                checks.append(
                    {"name": "PowerShell", "status": "PASS", "detail": f"{pwsh} (v{ver})"}
                )
            else:
                checks.append(
                    {
                        "name": "PowerShell",
                        "status": "WARN",
                        "detail": f"{pwsh} major={ver} (prefer 7+)",
                    }
                )
        except (OSError, subprocess.TimeoutExpired, ValueError):
            checks.append({"name": "PowerShell", "status": "WARN", "detail": f"found {pwsh}"})
    else:
        checks.append(
            {"name": "PowerShell", "status": "FAIL", "detail": "pwsh not on PATH"}
        )

    # Java
    java = shutil.which("java") or shutil.which("java.exe")
    if java:
        path, bits = _which_bits(java)
        status = "PASS" if bits in ("32", "64", "unknown") else "WARN"
        if bits == "64":
            status = "WARN"
            detail = f"{path} ({bits}-bit; Remaster bots often need 32-bit JDK 8)"
        else:
            detail = f"{path} ({bits}-bit)"
        checks.append({"name": "Java", "status": status, "detail": detail})
    else:
        checks.append({"name": "Java", "status": "FAIL", "detail": "java not on PATH"})

    # SCR path
    scr = Path(game_working_directory) if game_working_directory else Path(DEFAULT_SCR)
    exe = scr / "StarCraft.exe"
    if exe.is_file() or scr.is_dir():
        status = "PASS" if exe.is_file() or (scr / "StarCraft.exe").exists() else "WARN"
        if not exe.is_file():
            # directory exists but exe missing → WARN; missing dir → FAIL below
            status = "WARN" if scr.is_dir() else "FAIL"
        checks.append(
            {
                "name": "SCR",
                "status": "PASS" if exe.is_file() else status,
                "detail": str(scr),
            }
        )
    else:
        checks.append(
            {
                "name": "SCR",
                "status": "FAIL",
                "detail": f"GameWorkingDirectory not found: {scr}",
            }
        )

    # pluto-scr.dll
    dll = bdir / "pluto-scr.dll"
    if dll.is_file():
        checks.append({"name": "pluto-scr.dll", "status": "PASS", "detail": str(dll)})
    else:
        checks.append(
            {
                "name": "pluto-scr.dll",
                "status": "FAIL",
                "detail": f"missing under BridgeDir: {bdir}",
            }
        )

    # Residual processes (best-effort; skip hard fail off Windows)
    leftovers: List[str] = []
    if os.name == "nt":
        for proc_name in ("StarCraft.exe", "java.exe"):
            try:
                out = subprocess.run(
                    [
                        "tasklist",
                        "/FI",
                        f"IMAGENAME eq {proc_name}",
                        "/FO",
                        "CSV",
                        "/NH",
                    ],
                    capture_output=True,
                    text=True,
                    timeout=8,
                )
                blob = (out.stdout or "").strip()
                if blob and proc_name.lower() in blob.lower() and "INFO:" not in blob:
                    leftovers.append(proc_name)
            except (OSError, subprocess.TimeoutExpired):
                pass
    if leftovers:
        checks.append(
            {
                "name": "LeftoverProcesses",
                "status": "WARN",
                "detail": "running: " + ", ".join(leftovers),
            }
        )
    else:
        checks.append(
            {
                "name": "LeftoverProcesses",
                "status": "PASS",
                "detail": "none detected" if os.name == "nt" else "skipped (non-Windows)",
            }
        )

    worst = "PASS"
    for c in checks:
        if c["status"] == "FAIL":
            worst = "FAIL"
            break
        if c["status"] == "WARN" and worst == "PASS":
            worst = "WARN"
    return {"overall": worst, "checks": checks, "demo": False}


def demo_health() -> Dict[str, Any]:
    return {
        "overall": "WARN",
        "demo": True,
        "checks": [
            {"name": "PowerShell", "status": "PASS", "detail": "demo pwsh 7.4"},
            {"name": "Java", "status": "WARN", "detail": "demo java 64-bit"},
            {
                "name": "SCR",
                "status": "PASS",
                "detail": r"C:\Program Files (x86)\StarCraft\x86",
            },
            {
                "name": "pluto-scr.dll",
                "status": "PASS",
                "detail": r"native\build-win32\Release\pluto-scr.dll",
            },
            {
                "name": "LeftoverProcesses",
                "status": "WARN",
                "detail": "demo: java.exe lingering",
            },
        ],
    }


def demo_history() -> Dict[str, Any]:
    rows = [
        {
            "timestamp": "2026-11-28T18:01:00",
            "map": "Fighting Spirit",
            "opponent": "Zerg",
            "result": "win",
            "frames": 14520,
            "packets_submitted": 8800,
            "revision": "demo",
            "notes": "",
        },
        {
            "timestamp": "2026-11-28T17:20:00",
            "map": "Benzene",
            "opponent": "Terran",
            "result": "loss",
            "frames": 9800,
            "packets_submitted": 6100,
            "revision": "demo",
            "notes": "stall",
        },
        {
            "timestamp": "2026-11-28T16:40:00",
            "map": "Destination",
            "opponent": "Protoss",
            "result": "win",
            "frames": 12100,
            "packets_submitted": 7400,
            "revision": "demo",
            "notes": "",
        },
        {
            "timestamp": "2026-11-28T15:55:00",
            "map": "Heartbreak Ridge",
            "opponent": "Zerg",
            "result": "draw",
            "frames": 16000,
            "packets_submitted": 9000,
            "revision": "demo",
            "notes": "",
        },
        {
            "timestamp": "2026-11-28T15:10:00",
            "map": "Python",
            "opponent": "Terran",
            "result": "win",
            "frames": 11200,
            "packets_submitted": 7000,
            "revision": "demo",
            "notes": "",
        },
    ]
    # Newest first for UI table
    return {
        "wins": 3,
        "losses": 1,
        "draws": 1,
        "unknown": 0,
        "win_rate": 0.75,
        "recent": rows,
        "history_missing": False,
        "history_path": "(demo)",
        "demo": True,
    }


def demo_telemetry(tick: int = 0) -> Dict[str, Any]:
    frame = 2400 + tick * 24
    submitted = 1800 + tick * 40
    dedup = 55.0 + (tick % 7) * 1.5
    return {
        "frame": frame,
        "apm": round(bridge_apm(submitted, frame), 1),
        "dedup_pct": round(dedup, 1),
        "packets_submitted": submitted,
        "revision": "demo",
        "demo": True,
    }


def demo_log_lines(tick: int = 0) -> List[str]:
    frame = 2400 + tick * 24
    return [
        f'{{"stage":"{STAGE_RESULT}","frame":{frame},"ingress":100,"encoded":90,'
        f'"deduped":55,"rate_limited":2,"packets_submitted":{1800 + tick * 40},'
        f'"revision":"demo"}}',
        f"[launcher] rematch tick={tick} ok",
        "match end winner=true" if tick % 5 == 0 else f"[bridge] heartbeat frame={frame}",
        "ERROR demo spike" if tick % 11 == 0 else f"[info] idle probes ok @ {frame}",
    ]


# ---------------------------------------------------------------------------
# GuiBackend facade
# ---------------------------------------------------------------------------


class GuiBackend:
    """Stateful facade used by app.py (and tests)."""

    def __init__(
        self,
        *,
        repo_root: Optional[Path] = None,
        bridge_dir: Optional[str] = None,
        demo: bool = False,
    ) -> None:
        self.repo_root = (repo_root or find_repo_root()).resolve()
        self.demo = demo
        if bridge_dir:
            self.bridge_dir = Path(bridge_dir).expanduser()
        else:
            self.bridge_dir = self.repo_root / DEFAULT_BRIDGE_REL
        self.config_path = self.bridge_dir / "bridge.ini"
        self.log_path = self.bridge_dir / "bridge.log"
        self.history_path = self.repo_root / "reports" / "history.csv"
        self.game_working_directory = DEFAULT_SCR
        self.processes = ProcessManager()
        self.presets = load_presets(repo_root=self.repo_root)
        self._demo_config = default_config_payload(
            str(self.config_path), missing=False, demo=True
        )
        self._demo_tick = 0
        self._config_baseline = dict(CONFIG_DEFAULTS)
        self.dashboard_url: Optional[str] = None
        self._dashboard_log_buf: List[str] = []

    def preset_choices(self) -> List[Dict[str, str]]:
        return list_preset_choices(self.presets)

    def get_config(self) -> Dict[str, Any]:
        if self.demo:
            return dict(self._demo_config)
        return read_bridge_ini(self.config_path)

    def reload_config(self) -> Dict[str, Any]:
        if self.demo:
            # Re-read in-memory (no disk); keep current demo values.
            return dict(self._demo_config)
        return read_bridge_ini(self.config_path)

    def save_config(self, updates: Dict[str, Any]) -> Dict[str, Any]:
        validated, err = validate_config_updates(updates)
        if err or validated is None:
            raise ValueError(err or "invalid updates")
        if self.demo:
            self._demo_config.update(validated)
            self._demo_config["demo"] = True
            self._demo_config["missing"] = False
            return dict(self._demo_config)
        return write_bridge_ini(self.config_path, validated)

    def reset_config(self) -> Dict[str, Any]:
        """Restore CONFIG_DEFAULTS (demo: memory; live: write defaults)."""
        return self.save_config(dict(self._config_baseline))

    def get_history(self) -> Dict[str, Any]:
        if self.demo:
            return demo_history()
        return load_history(self.history_path)

    def get_telemetry(self) -> Dict[str, Any]:
        if self.demo:
            self._demo_tick += 1
            tel = demo_telemetry(self._demo_tick)
            tel["process_status"] = self.processes.status("bot")
            return tel
        text = read_log_tail(self.log_path)
        tel = parse_telemetry(text)
        tel["process_status"] = self.processes.status("bot")
        tel["demo"] = False
        return tel

    def get_log_lines(self, filt: str = "all", max_lines: int = 400) -> List[str]:
        # Drain via consume_dashboard_log_lines so dashboard URL discovery still works
        # when the UI polls logs before resolve_dashboard_url runs.
        proc_lines = self.consume_dashboard_log_lines()
        if self.demo:
            lines = demo_log_lines(self._demo_tick)
            lines.extend(proc_lines)
            return filter_log_lines(lines, filt)[-max_lines:]
        text = read_log_tail(self.log_path)
        lines = text.splitlines() if text else []
        lines.extend(proc_lines)
        return filter_log_lines(lines, filt)[-max_lines:]

    def health(self) -> Dict[str, Any]:
        return check_environment(
            repo_root=self.repo_root,
            bridge_dir=str(self.bridge_dir),
            game_working_directory=self.game_working_directory,
            demo=self.demo,
        )

    def build_start_argv(self, opts: LaunchOptions) -> List[str]:
        opts = LaunchOptions(
            preset_id=opts.preset_id,
            bot_path=opts.bot_path,
            game_working_directory=opts.game_working_directory or self.game_working_directory,
            bridge_dir=opts.bridge_dir or str(self.bridge_dir),
            force=opts.force,
            single_match=opts.single_match,
            skip_attach=opts.skip_attach,
            skip_match_report=opts.skip_match_report,
            demo=self.demo,
        )
        return assemble_remaster_bot_command(
            opts, repo_root=self.repo_root, presets=self.presets
        )

    def start_bot(self, opts: LaunchOptions) -> List[str]:
        argv = self.build_start_argv(opts)
        if self.demo:
            self.processes.output.put("[bot] demo mode — not launching StarCraft")
            self.processes.output.put("[bot] would run: " + " ".join(argv))
            # Simulate a running placeholder without a real process.
            job = ManagedProcess(name="bot", argv=argv, started_at=time.time())
            with self.processes._lock:
                self.processes.jobs["bot"] = job
            return argv
        self.processes.start("bot", argv, cwd=self.repo_root)
        return argv

    def stop_bot(self) -> None:
        if self.demo:
            with self.processes._lock:
                self.processes.jobs.pop("bot", None)
            self.processes.output.put("[bot] demo stopped")
            return
        self.processes.stop("bot")

    def open_dashboard(self) -> List[str]:
        """Start the dashboard process (reuse if already running).

        Does not open a browser — callers (GUI) should use
        ``resolve_dashboard_url`` + ``webbrowser.open``.
        """
        argv = assemble_dashboard_command(
            repo_root=self.repo_root, demo=self.demo, bridge_dir=str(self.bridge_dir)
        )
        if self.demo:
            self.dashboard_url = self.dashboard_url or DEFAULT_DASHBOARD_URL
            self.processes.output.put(
                f"[dashboard] demo — {self.dashboard_url} — " + " ".join(argv)
            )
            return argv
        if self.processes.is_running("dashboard"):
            return argv
        self.dashboard_url = None
        self.processes.start("dashboard", argv, cwd=self.repo_root)
        return argv

    def consume_dashboard_log_lines(self) -> List[str]:
        """Drain process output; keep dashboard lines for URL discovery + UI."""
        fresh = self.processes.drain_output()
        kept: List[str] = []
        for line in fresh:
            if "[dashboard]" in line.lower() or line.lower().startswith("dashboard"):
                self._dashboard_log_buf.append(line)
                url = parse_dashboard_url(line)
                if url:
                    self.dashboard_url = url
            kept.append(line)
        return kept

    def resolve_dashboard_url(self, *, timeout: float = 3.0, poll: float = 0.05) -> Optional[str]:
        """Return a known dashboard URL, waiting briefly for a log banner if needed."""
        if self.dashboard_url:
            return self.dashboard_url
        if self.demo:
            self.dashboard_url = DEFAULT_DASHBOARD_URL
            return self.dashboard_url
        deadline = time.time() + max(timeout, 0.0)
        while time.time() < deadline:
            self.consume_dashboard_log_lines()
            if self.dashboard_url:
                return self.dashboard_url
            # Also scan buffered dashboard lines (in case UI drained earlier).
            for line in self._dashboard_log_buf:
                url = parse_dashboard_url(line)
                if url:
                    self.dashboard_url = url
                    return url
            time.sleep(poll)
        self.consume_dashboard_log_lines()
        if self.dashboard_url:
            return self.dashboard_url
        joined = "\n".join(self._dashboard_log_buf)
        url = parse_dashboard_url(joined)
        if url:
            self.dashboard_url = url
            return url
        return None

    def open_overlay(self) -> List[str]:
        argv = assemble_overlay_command(
            repo_root=self.repo_root, demo=self.demo, bridge_dir=str(self.bridge_dir)
        )
        if self.processes.is_running("overlay"):
            self.processes.output.put("[overlay] already running")
            return argv
        if self.demo:
            self.processes.output.put("[overlay] demo — " + " ".join(argv))
            return argv
        self.processes.start("overlay", argv, cwd=self.repo_root)
        return argv

    def build_report(self) -> List[str]:
        argv = assemble_report_site_command(repo_root=self.repo_root, demo=self.demo)
        if self.demo:
            self.processes.output.put("[report] demo — " + " ".join(argv))
            return argv
        self.processes.start("report", argv, cwd=self.repo_root)
        return argv

    def demo_state(self) -> Dict[str, Any]:
        """Bundle used by tests / app bootstrap in --demo."""
        return {
            "demo": True,
            "presets": self.preset_choices(),
            "config": self.get_config(),
            "history": self.get_history(),
            "telemetry": self.get_telemetry(),
            "health": self.health(),
            "log_lines": self.get_log_lines(),
        }
