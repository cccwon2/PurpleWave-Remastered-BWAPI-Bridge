#!/usr/bin/env python3
"""Local bridge live dashboard — stdlib only.

Serves a dark single-page UI and JSON snapshots parsed from bridge.log +
reports/history.csv, plus alerts, bridge.ini config, and a live event feed.
See docs/dashboard-alerts-config.md / docs/bridge-live-dashboard.md (project
store) and tools/dashboard/README.md.
"""

from __future__ import annotations

import argparse
import csv
import io
import json
import os
import re
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any, Callable, Dict, Iterable, List, Optional, Tuple, Type
from urllib.parse import urlparse

FPS = 24
BUCKET_FRAMES = 24
DEFAULT_HOST = "127.0.0.1"
DEFAULT_PORT = 8765
DEFAULT_TAIL_KB = 512
RECENT_HISTORY = 20
EVENT_LIMIT = 50
APM_ALERT_THRESHOLD = 5000.0
FRAME_STALL_SECONDS = 10.0
PROD_STALL_AFTER_FRAME = 5 * FPS * 60  # minute 5
PROD_STALL_WINDOW_FRAMES = 2 * FPS * 60  # last 2 minutes
PROD_OPCODES = frozenset({0x1F, 0x27, 0x0C})

# Remaster opcode leading-byte labels (submitted packet_hex).
OPCODE_LABELS = {
    0x63: "Select",
    0x64: "Select",
    0x65: "Select",
    0x60: "Move / RC_Position",
    0x61: "Targeted (Attack/Rally/…)",
    0x1F: "Train",
    0x27: "TrainFighter",
    0x0C: "Build",
    0x30: "Research",
    0x32: "Upgrade",
}

# Won API/UI names → actual bridge.ini [pluto] keys.
API_TO_INI = {
    "hot_command_rate_limit_frames": "hot_rate_limit_frames",
    "dedup_window_frames": "dedup_window_frames",
    "log_verbose": "log_verbosity",
    "pause_bot_commands": "pause_bot_commands",
}
INI_TO_API = {v: k for k, v in API_TO_INI.items()}
CONFIG_DEFAULTS: Dict[str, Any] = {
    "hot_command_rate_limit_frames": 24,
    "dedup_window_frames": 48,
    "log_verbose": 0,
    "pause_bot_commands": False,
}

STAGE_RESULT = "jbwapi_unit_commands_result"
RE_PACKET_HEX = re.compile(r'"packet_hex"\s*:\s*"([0-9a-fA-F]{2})')
RE_SUBMITTED = re.compile(r'"submitted"\s*:\s*true')
RE_COMMAND_FRAME = re.compile(r'"command_frame"\s*:\s*(-?\d+)')
RE_LATENCY_MS = re.compile(r'"latency_ms"\s*:\s*(-?\d+(?:\.\d+)?)')
RE_INT_FIELD = re.compile(r'"(%s)"\s*:\s*(-?\d+)' % "|".join(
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
))
RE_REVISION = re.compile(r'"revision"\s*:\s*"([^"]*)"')
RE_STAGE = re.compile(r'"stage"\s*:\s*"([^"]+)"')
RE_WINNER = re.compile(r'"winner"\s*:\s*(true|false)')
RE_LEVEL = re.compile(r'"level"\s*:\s*"([^"]+)"')
RE_ERROR_HINT = re.compile(r"error|fault|exception", re.IGNORECASE)


def repo_root_from_here() -> Path:
    # tools/dashboard/server.py → repo root is parents[2]
    return Path(__file__).resolve().parents[2]


def resolve_log_path(explicit: Optional[str], root: Path) -> Path:
    if explicit:
        return Path(explicit).expanduser().resolve()
    candidates = [
        root / "native" / "build-win32" / "Release" / "bridge.log",
        root / "bridge.log",
    ]
    for c in candidates:
        if c.is_file():
            return c.resolve()
    return candidates[0].resolve()


def resolve_history_path(explicit: Optional[str], root: Path) -> Path:
    if explicit:
        return Path(explicit).expanduser().resolve()
    return (root / "reports" / "history.csv").resolve()


def resolve_config_path(explicit: Optional[str], root: Path) -> Path:
    if explicit:
        return Path(explicit).expanduser().resolve()
    return (root / "native" / "build-win32" / "Release" / "bridge.ini").resolve()


def resolve_replay_report_path(explicit: Optional[str], root: Path) -> Optional[Path]:
    """Newest reports/replay_*.json, or an explicit path."""
    if explicit:
        p = Path(explicit).expanduser().resolve()
        return p
    reports = root / "reports"
    if not reports.is_dir():
        return None
    matches = sorted(
        reports.glob("replay_*.json"),
        key=lambda p: p.stat().st_mtime,
        reverse=True,
    )
    return matches[0].resolve() if matches else None


def load_replay_report(path: Optional[Path]) -> Tuple[Optional[Dict[str, Any]], bool]:
    """Return (report_dict_or_None, missing)."""
    if path is None:
        return None, True
    if not path.is_file():
        return None, True
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return None, True
    if not isinstance(data, dict):
        return None, True
    return data, False


def opcode_label(byte: int) -> str:
    return OPCODE_LABELS.get(byte, f"0x{byte:02x}")


def format_opcode(byte: int) -> str:
    return f"0x{byte:02x}"


def bridge_apm(packets_submitted: int, frame: int) -> float:
    """True actions/min from cumulative submits at logic fps=24.

    game_minutes = frame / (24*60); APM = packets / game_minutes.
    (Verify scripts that use packets*60/game_minutes are ~60× inflated.)
    """
    game_minutes = max(frame, 1) / float(FPS * 60)
    return float(packets_submitted) / game_minutes


def _safe_rate(num: int, den: int) -> float:
    return float(num) / float(max(den, 1))


def percentile_nearest(sorted_vals: List[float], p: float) -> float:
    """Nearest-rank percentile; p in [0, 100]. sorted_vals must be non-empty sorted ascending."""
    if not sorted_vals:
        return 0.0
    if len(sorted_vals) == 1:
        return float(sorted_vals[0])
    rank = int(round((p / 100.0) * (len(sorted_vals) - 1)))
    rank = max(0, min(len(sorted_vals) - 1, rank))
    return float(sorted_vals[rank])


def latency_stats(samples: List[Dict[str, Any]]) -> Optional[Dict[str, Any]]:
    if not samples:
        return None
    values = sorted(float(s["latency_ms"]) for s in samples)
    return {
        "count": len(values),
        "p50": round(percentile_nearest(values, 50), 3),
        "p95": round(percentile_nearest(values, 95), 3),
        "max": round(values[-1], 3),
        "series": samples,
    }


def parse_result_line(line: str) -> Optional[Dict[str, Any]]:
    """Parse a jbwapi_unit_commands_result JSONL line without full json.loads when possible."""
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


def parse_packet_opcode(line: str) -> Optional[int]:
    if not RE_SUBMITTED.search(line):
        return None
    m = RE_PACKET_HEX.search(line)
    if not m:
        return None
    return int(m.group(1), 16)


def parse_command_frame(line: str) -> Optional[int]:
    m = RE_COMMAND_FRAME.search(line)
    if m:
        return int(m.group(1))
    # Fall back to "frame" on the same line if present.
    for m in RE_INT_FIELD.finditer(line):
        if m.group(1) == "frame":
            return int(m.group(2))
    return None


def parse_latency_ms(line: str) -> Optional[float]:
    m = RE_LATENCY_MS.search(line)
    if not m:
        return None
    return float(m.group(1))


def parse_match_end(line: str) -> Optional[Dict[str, Any]]:
    if '"stage":"match_end"' not in line and '"stage": "match_end"' not in line:
        # tolerate space variants via regex
        stage_m = RE_STAGE.search(line)
        if not stage_m or stage_m.group(1) != "match_end":
            return None
    fields: Dict[str, Any] = {"stage": "match_end"}
    for m in RE_INT_FIELD.finditer(line):
        fields[m.group(1)] = int(m.group(2))
    w = RE_WINNER.search(line)
    if w:
        fields["winner"] = w.group(1) == "true"
    return fields if "frame" in fields else None


def classify_event_kind(stage: str, line: str, opcode: Optional[int] = None) -> str:
    level_m = RE_LEVEL.search(line)
    if level_m and level_m.group(1).lower() == "error":
        return "error"
    if RE_ERROR_HINT.search(stage) or RE_ERROR_HINT.search(line):
        # Avoid classifying every "rate_limited" result as error — only stage/level hints.
        if RE_ERROR_HINT.search(stage):
            return "error"
        if level_m and "error" in level_m.group(1).lower():
            return "error"
        if '"error"' in line or "exception" in line.lower() or "fault" in stage.lower():
            return "error"
    if opcode is not None and opcode in PROD_OPCODES:
        return "prod"
    return "info"


def read_log_tail(path: Path, tail_kb: int) -> str:
    if not path.is_file():
        return ""
    size = path.stat().st_size
    take = min(size, max(0, tail_kb) * 1024)
    with path.open("rb") as fh:
        if take < size:
            fh.seek(size - take)
            data = fh.read()
            # Drop partial first line when we mid-seek into the file.
            nl = data.find(b"\n")
            if nl >= 0:
                data = data[nl + 1 :]
        else:
            data = fh.read()
    return data.decode("utf-8", errors="replace")


def parse_bridge_log(text: str) -> Dict[str, Any]:
    """Aggregate APM series, opcode hist, drops, events, and latency from JSONL text."""
    opcode_counts: Dict[int, int] = {}
    revision: Optional[str] = None
    max_frame = 0

    # Bucket accumulators keyed by bucket index (frame // BUCKET_FRAMES)
    bucket_ingress: Dict[int, int] = {}
    bucket_deduped: Dict[int, int] = {}
    bucket_rate_limited: Dict[int, int] = {}
    bucket_packets: Dict[int, int] = {}  # per-line packets_submitted (not cumulative)

    life_ingress = 0
    life_deduped = 0
    life_rate_limited = 0
    life_encoded = 0
    life_packets = 0  # sum of per-result packets_submitted fields

    cumulative_packets = 0
    prod_frames: List[int] = []  # frames where Train/TrainFighter/Build submitted
    events: List[Dict[str, Any]] = []
    latency_samples: List[Dict[str, Any]] = []

    for raw in text.splitlines():
        line = raw.strip()
        if not line or line[0] != "{":
            continue

        lat = parse_latency_ms(line)
        stage_m = RE_STAGE.search(line)
        stage = stage_m.group(1) if stage_m else ""

        op = parse_packet_opcode(line)
        if op is not None:
            opcode_counts[op] = opcode_counts.get(op, 0) + 1
            cmd_frame = parse_command_frame(line)
            if cmd_frame is not None:
                max_frame = max(max_frame, cmd_frame)
            if op in PROD_OPCODES and cmd_frame is not None:
                prod_frames.append(cmd_frame)
                events.append(
                    {
                        "frame": cmd_frame,
                        "stage": "packet_submit",
                        "kind": "prod",
                        "summary": f"{format_opcode(op)} {opcode_label(op)} submitted",
                        "latency_ms": lat,
                    }
                )
            elif cmd_frame is not None and lat is not None:
                # Keep latency-bearing submits even if not prod.
                pass

        result = parse_result_line(line)
        if result:
            frame = int(result["frame"])
            max_frame = max(max_frame, frame)
            if "revision" in result:
                revision = result["revision"]
            ingress = int(result["ingress"])
            deduped = int(result["deduped"])
            rate_limited = int(result["rate_limited"])
            encoded = int(result["encoded"])
            packets = int(result["packets_submitted"])

            life_ingress += ingress
            life_deduped += deduped
            life_rate_limited += rate_limited
            life_encoded += encoded
            life_packets += packets
            cumulative_packets += packets

            b = frame // BUCKET_FRAMES
            bucket_ingress[b] = bucket_ingress.get(b, 0) + ingress
            bucket_deduped[b] = bucket_deduped.get(b, 0) + deduped
            bucket_rate_limited[b] = bucket_rate_limited.get(b, 0) + rate_limited
            bucket_packets[b] = bucket_packets.get(b, 0) + packets

            events.append(
                {
                    "frame": frame,
                    "stage": STAGE_RESULT,
                    "kind": "info",
                    "summary": (
                        f"ingress={ingress} encoded={encoded} packets={packets} "
                        f"deduped={deduped} rate_limited={rate_limited}"
                    ),
                    "latency_ms": lat,
                }
            )
            if lat is not None:
                latency_samples.append({"frame": frame, "latency_ms": lat})
            continue

        mend = parse_match_end(line)
        if mend:
            frame = int(mend.get("frame", 0))
            max_frame = max(max_frame, frame)
            events.append(
                {
                    "frame": frame,
                    "stage": "match_end",
                    "kind": "info",
                    "summary": "winner=%s packets=%s"
                    % (mend.get("winner"), mend.get("packets_submitted")),
                    "latency_ms": lat,
                }
            )
            if lat is not None:
                latency_samples.append({"frame": frame, "latency_ms": lat})
            continue

        # Other staged lines: keep errors + initializing; skip pure noise.
        if stage:
            kind = classify_event_kind(stage, line, op)
            if kind == "error" or stage in ("initializing", "jbwapi_server_forced"):
                frame = parse_command_frame(line) or 0
                if frame:
                    max_frame = max(max_frame, frame)
                summary = stage
                if '"note"' in line:
                    note_m = re.search(r'"note"\s*:\s*"([^"]*)"', line)
                    if note_m:
                        summary = f"{stage}: {note_m.group(1)}"
                events.append(
                    {
                        "frame": frame,
                        "stage": stage,
                        "kind": kind if kind == "error" else "info",
                        "summary": summary,
                        "latency_ms": lat,
                    }
                )
            elif lat is not None:
                frame = parse_command_frame(line) or 0
                latency_samples.append({"frame": frame, "latency_ms": lat})
            continue

        if lat is not None:
            frame = parse_command_frame(line) or 0
            latency_samples.append({"frame": frame, "latency_ms": lat})

    # Build series in frame order with running cumulative packets for APM.
    buckets = sorted(set(bucket_ingress) | set(bucket_packets))
    apm_series: List[Dict[str, Any]] = []
    drop_series: List[Dict[str, Any]] = []
    running_packets = 0
    for b in buckets:
        frame = (b + 1) * BUCKET_FRAMES  # end of bucket
        running_packets += bucket_packets.get(b, 0)
        apm_series.append(
            {"frame": frame, "apm": round(bridge_apm(running_packets, frame), 1)}
        )
        bi = bucket_ingress.get(b, 0)
        drop_series.append(
            {
                "frame": frame,
                "dedup_rate": round(_safe_rate(bucket_deduped.get(b, 0), bi), 4),
                "rate_limit_rate": round(
                    _safe_rate(bucket_rate_limited.get(b, 0), bi), 4
                ),
            }
        )

    current_apm = (
        round(bridge_apm(cumulative_packets, max_frame), 1) if max_frame > 0 else 0.0
    )

    counts_sorted = sorted(opcode_counts.items(), key=lambda kv: (-kv[1], kv[0]))
    opcodes = [
        {
            "opcode": format_opcode(op),
            "label": opcode_label(op),
            "count": count,
        }
        for op, count in counts_sorted
    ]

    # Keep last EVENT_LIMIT events (file order ≈ chronological; UI shows newest first).
    if len(events) > EVENT_LIMIT:
        events = events[-EVENT_LIMIT:]

    return {
        "revision": revision,
        "max_frame": max_frame,
        "apm": {"current": current_apm, "series": apm_series},
        "opcodes": {
            "total": sum(opcode_counts.values()),
            "counts": opcodes,
        },
        "drops": {
            "ingress": life_ingress,
            "deduped": life_deduped,
            "rate_limited": life_rate_limited,
            "encoded": life_encoded,
            "packets_submitted": life_packets,
            "dedup_rate": round(_safe_rate(life_deduped, life_ingress), 4),
            "rate_limit_rate": round(_safe_rate(life_rate_limited, life_ingress), 4),
            "series": drop_series,
        },
        "prod_frames": prod_frames,
        "events": events,
        "latency": latency_stats(latency_samples),
    }


def prod_count_in_window(prod_frames: List[int], max_frame: int, window: int) -> int:
    if max_frame <= 0 or window <= 0:
        return 0
    start = max_frame - window
    return sum(1 for f in prod_frames if start < f <= max_frame)


def compute_alerts(
    current_apm: float,
    max_frame: int,
    prod_frames: List[int],
    stall_seconds: float,
) -> List[Dict[str, Any]]:
    alerts: List[Dict[str, Any]] = []
    if current_apm > APM_ALERT_THRESHOLD:
        alerts.append(
            {
                "id": "apm_high",
                "level": "warn",
                "label": "APM > 5000",
                "detail": f"current APM {current_apm}",
            }
        )
    if max_frame > 0 and stall_seconds > FRAME_STALL_SECONDS:
        alerts.append(
            {
                "id": "frame_stall",
                "level": "warn",
                "label": "Frame stall > 10s",
                "detail": f"max_frame={max_frame} stalled {stall_seconds:.1f}s",
            }
        )
    if max_frame >= PROD_STALL_AFTER_FRAME:
        n = prod_count_in_window(prod_frames, max_frame, PROD_STALL_WINDOW_FRAMES)
        if n == 0:
            alerts.append(
                {
                    "id": "prod_stall",
                    "level": "bad",
                    "label": "Prod stall (2 min)",
                    "detail": (
                        f"after min 5, zero Train/TrainFighter/Build in last "
                        f"{PROD_STALL_WINDOW_FRAMES} frames (max_frame={max_frame})"
                    ),
                }
            )
    return alerts


def parse_history_csv(text: str, recent_n: int = RECENT_HISTORY) -> Dict[str, Any]:
    """Parse reports/history.csv text into win-rate summary + recent rows."""
    wins = losses = draws = unknown = 0
    rows: List[Dict[str, Any]] = []
    if not text.strip():
        return {
            "wins": 0,
            "losses": 0,
            "draws": 0,
            "unknown": 0,
            "win_rate": 0.0,
            "recent": [],
        }

    reader = csv.DictReader(io.StringIO(text))
    expected = {
        "timestamp",
        "map",
        "opponent",
        "result",
        "frames",
        "packets_submitted",
        "revision",
        "notes",
    }
    if reader.fieldnames is None:
        return {
            "wins": 0,
            "losses": 0,
            "draws": 0,
            "unknown": 0,
            "win_rate": 0.0,
            "recent": [],
        }
    missing = expected - {h.strip() for h in reader.fieldnames if h}
    if missing and "result" in missing:
        return {
            "wins": 0,
            "losses": 0,
            "draws": 0,
            "unknown": 0,
            "win_rate": 0.0,
            "recent": [],
        }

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


# ---------------------------------------------------------------------------
# bridge.ini config (API names ↔ [pluto] keys)
# ---------------------------------------------------------------------------


def default_config_payload(config_path: str, missing: bool, demo: bool) -> Dict[str, Any]:
    payload = {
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
            v = int(raw["log_verbosity"])
            payload["log_verbose"] = max(0, min(2, v))
        except ValueError:
            pass
    if "pause_bot_commands" in raw:
        payload["pause_bot_commands"] = _parse_ini_bool(raw["pause_bot_commands"])
    payload["missing"] = False
    return payload


def write_bridge_ini(path: Path, api_updates: Dict[str, Any]) -> Dict[str, Any]:
    """Merge API-named updates into [pluto], preserving other sections/keys."""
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
    ini_updates = {
        API_TO_INI[k]: _format_ini_value(k, v) for k, v in api_updates.items()
    }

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
        if in_pluto and "=" in stripped and not stripped.startswith(";") and not stripped.startswith("#"):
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


def validate_config_updates(body: Dict[str, Any]) -> Tuple[Optional[Dict[str, Any]], Optional[str]]:
    if not isinstance(body, dict):
        return None, "body must be a JSON object"
    updates: Dict[str, Any] = {}
    for key, value in body.items():
        if key in ("demo", "config_path", "missing", "ini_keys"):
            continue
        if key not in API_TO_INI:
            return None, f"unknown key: {key}"
        if key == "pause_bot_commands":
            if not isinstance(value, bool):
                return None, "pause_bot_commands must be boolean"
            updates[key] = value
        elif key == "log_verbose":
            try:
                iv = int(value)
            except (TypeError, ValueError):
                return None, "log_verbose must be int 0-2"
            if iv < 0 or iv > 2:
                return None, "log_verbose must be int 0-2"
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


def demo_snapshot() -> Dict[str, Any]:
    """Synthetic snapshot for --demo (no log/CSV required)."""
    apm_series = []
    drop_series = []
    running = 0
    for i in range(1, 31):
        frame = i * BUCKET_FRAMES
        running += 40 + (i % 7) * 5
        apm_series.append({"frame": frame, "apm": round(bridge_apm(running, frame), 1)})
        drop_series.append(
            {
                "frame": frame,
                "dedup_rate": round(0.55 + (i % 5) * 0.02, 4),
                "rate_limit_rate": round(0.02 + (i % 3) * 0.005, 4),
            }
        )
    # Inflate demo APM so apm_high alert fires for UI review.
    demo_apm = 6120.5
    apm_series[-1]["apm"] = demo_apm
    history_rows = [
        {
            "timestamp": "2026-11-28T18:01:00",
            "map": "Fighting Spirit",
            "opponent": "Zerg",
            "result": "win",
            "frames": 14500,
            "packets_submitted": 82000,
            "revision": "jbwapi_server_v2_rc6_apm_rate_limit",
            "notes": "demo",
        },
        {
            "timestamp": "2026-11-28T17:20:00",
            "map": "Benzene",
            "opponent": "Terran",
            "result": "loss",
            "frames": 9800,
            "packets_submitted": 51000,
            "revision": "jbwapi_server_v2_rc6_apm_rate_limit",
            "notes": "",
        },
        {
            "timestamp": "2026-11-28T16:40:00",
            "map": "Destination",
            "opponent": "Protoss",
            "result": "win",
            "frames": 16200,
            "packets_submitted": 91000,
            "revision": "jbwapi_server_v2_rc5_dedup_stable_fp",
            "notes": "",
        },
        {
            "timestamp": "2026-11-28T15:55:00",
            "map": "Heartbreak Ridge",
            "opponent": "Zerg",
            "result": "win",
            "frames": 12100,
            "packets_submitted": 70000,
            "revision": "jbwapi_server_v2_rc5_dedup_stable_fp",
            "notes": "",
        },
        {
            "timestamp": "2026-11-28T15:10:00",
            "map": "Python",
            "opponent": "Terran",
            "result": "loss",
            "frames": 8700,
            "packets_submitted": 44000,
            "revision": "jbwapi_server_v2_rc5_dedup_stable_fp",
            "notes": "timeout",
        },
    ]
    latency_series = [
        {"frame": i * BUCKET_FRAMES, "latency_ms": float(8 + (i % 5) * 7 + (i % 3))}
        for i in range(1, 21)
    ]
    events = [
        {
            "frame": 24,
            "stage": "initializing",
            "kind": "info",
            "summary": "initializing",
            "latency_ms": None,
        },
        {
            "frame": 240,
            "stage": "packet_submit",
            "kind": "prod",
            "summary": "0x1f Train submitted",
            "latency_ms": 12.0,
        },
        {
            "frame": 480,
            "stage": "native_fault",
            "kind": "error",
            "summary": "native_fault: demo",
            "latency_ms": None,
        },
        {
            "frame": 720,
            "stage": STAGE_RESULT,
            "kind": "info",
            "summary": "ingress=20 encoded=6 packets=12 deduped=8 rate_limited=1",
            "latency_ms": 15.0,
        },
    ]
    return {
        "demo": True,
        "generated_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "log_path": "(demo)",
        "history_path": "(demo)",
        "log_missing": False,
        "history_missing": False,
        "revision": "jbwapi_server_v2_rc6_apm_rate_limit",
        "max_frame": 30 * BUCKET_FRAMES,
        "apm": {"current": demo_apm, "series": apm_series},
        "opcodes": {
            "total": 101292,
            "counts": [
                {"opcode": "0x63", "label": "Select", "count": 50646},
                {"opcode": "0x60", "label": "Move / RC_Position", "count": 32043},
                {"opcode": "0x61", "label": "Targeted (Attack/Rally/…)", "count": 7831},
                {"opcode": "0x1f", "label": "Train", "count": 1012},
                {"opcode": "0x0c", "label": "Build", "count": 81},
            ],
        },
        "drops": {
            "ingress": 159700,
            "deduped": 106943,
            "rate_limited": 1200,
            "encoded": 52757,
            "packets_submitted": 101292,
            "dedup_rate": 0.6696,
            "rate_limit_rate": 0.0075,
            "series": drop_series,
        },
        "history": {
            "wins": 3,
            "losses": 2,
            "draws": 0,
            "unknown": 0,
            "win_rate": 0.6,
            "recent": history_rows,
        },
        "replay_missing": False,
        "replay_path": "(demo)",
        "replay": demo_replay_report(),
        "alerts": [
            {
                "id": "apm_high",
                "level": "warn",
                "label": "APM > 5000",
                "detail": f"current APM {demo_apm}",
            }
        ],
        "events": events,
        "latency": latency_stats(latency_series),
    }


def demo_replay_report() -> Dict[str, Any]:
    """Synthetic reports/replay_*.json shape for --demo."""
    return {
        "generated_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "replay_path": "(demo)/fixture.rep",
        "log_path": "(demo)/bridge.log",
        "loader": "screp_json",
        "map": "Fighting Spirit",
        "frames": 1440,
        "player_id": 0,
        "revision": "jbwapi_server_v2_rc6_apm_rate_limit",
        "window_frames": 24,
        "apm": {
            "replay_apm": 280,
            "replay_eapm": 250,
            "bridge_apm": 900.0,
            "bridge_packets": 900,
            "apm_ratio": 3.214,
            "series": [
                {"frame": 24, "replay_actions": 4, "bridge_packets": 12},
                {"frame": 48, "replay_actions": 6, "bridge_packets": 20},
            ],
        },
        "suspects": [
            {
                "opcode": "0x1f",
                "name": "Train",
                "frame": 240,
                "replay_count": 1,
                "bridge_count": 0,
                "delta": 1,
            }
        ],
        "suspect_totals": {
            "0x1f": {"name": "Train", "replay": 40, "bridge": 38, "miss": 2},
            "0x27": {"name": "TrainFighter", "replay": 5, "bridge": 5, "miss": 0},
            "0x0c": {"name": "Build", "replay": 12, "bridge": 12, "miss": 0},
            "0x32": {"name": "Upgrade", "replay": 3, "bridge": 2, "miss": 1},
            "0x30": {"name": "Research", "replay": 2, "bridge": 2, "miss": 0},
        },
        "build_order": [
            {"frame": 48, "opcode": "0x0c", "name": "Build", "unit_id": 156},
            {"frame": 200, "opcode": "0x1f", "name": "Train", "unit_id": 64},
        ],
        "opcode_diff": [
            {
                "opcode": "0x1f",
                "name": "Train",
                "replay": 40,
                "bridge": 38,
                "delta": 2,
            }
        ],
    }


def empty_parsed_log() -> Dict[str, Any]:
    return {
        "revision": None,
        "max_frame": 0,
        "apm": {"current": 0.0, "series": []},
        "opcodes": {"total": 0, "counts": []},
        "drops": {
            "ingress": 0,
            "deduped": 0,
            "rate_limited": 0,
            "encoded": 0,
            "packets_submitted": 0,
            "dedup_rate": 0.0,
            "rate_limit_rate": 0.0,
            "series": [],
        },
        "prod_frames": [],
        "events": [],
        "latency": None,
    }


def build_snapshot(
    log_path: Path,
    history_path: Path,
    tail_kb: int,
    demo: bool,
    replay_path: Optional[Path] = None,
    stall_seconds: float = 0.0,
) -> Dict[str, Any]:
    if demo:
        return demo_snapshot()

    log_missing = not log_path.is_file()
    history_missing = not history_path.is_file()

    log_text = "" if log_missing else read_log_tail(log_path, tail_kb)
    hist_text = ""
    if not history_missing:
        hist_text = history_path.read_text(encoding="utf-8", errors="replace")

    parsed = parse_bridge_log(log_text) if log_text else empty_parsed_log()
    history = parse_history_csv(hist_text)
    replay, replay_missing = load_replay_report(replay_path)
    alerts = compute_alerts(
        float(parsed["apm"]["current"]),
        int(parsed.get("max_frame", 0)),
        list(parsed.get("prod_frames") or []),
        stall_seconds,
    )

    return {
        "demo": False,
        "generated_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "log_path": str(log_path),
        "history_path": str(history_path),
        "log_missing": log_missing,
        "history_missing": history_missing,
        "revision": parsed.get("revision"),
        "max_frame": parsed.get("max_frame", 0),
        "apm": parsed["apm"],
        "opcodes": parsed["opcodes"],
        "drops": parsed["drops"],
        "history": history,
        "replay_missing": replay_missing,
        "replay_path": str(replay_path) if replay_path else None,
        "replay": replay,
        "alerts": alerts,
        "events": parsed.get("events") or [],
        "latency": parsed.get("latency"),
    }


def load_index_html() -> bytes:
    path = Path(__file__).resolve().parent / "index.html"
    return path.read_bytes()


class DashboardState:
    def __init__(
        self,
        log_path: Path,
        history_path: Path,
        tail_kb: int,
        demo: bool,
        replay_path: Optional[Path] = None,
        config_path: Optional[Path] = None,
        clock: Optional[Callable[[], float]] = None,
    ) -> None:
        self.log_path = log_path
        self.history_path = history_path
        self.tail_kb = tail_kb
        self.demo = demo
        self.replay_path = replay_path
        self.config_path = config_path or Path("bridge.ini")
        self._index: Optional[bytes] = None
        self._clock = clock or time.time
        self._last_max_frame: Optional[int] = None
        self._last_frame_change_at: Optional[float] = None
        self._demo_config = default_config_payload("(demo)", missing=False, demo=True)

    def index(self) -> bytes:
        if self._index is None:
            self._index = load_index_html()
        return self._index

    def _stall_seconds(self, max_frame: int) -> float:
        now = float(self._clock())
        if max_frame <= 0:
            self._last_max_frame = max_frame
            self._last_frame_change_at = now
            return 0.0
        if self._last_max_frame is None or max_frame != self._last_max_frame:
            self._last_max_frame = max_frame
            self._last_frame_change_at = now
            return 0.0
        assert self._last_frame_change_at is not None
        return max(0.0, now - self._last_frame_change_at)

    def snapshot(self) -> Dict[str, Any]:
        if self.demo:
            return demo_snapshot()
        log_missing = not self.log_path.is_file()
        history_missing = not self.history_path.is_file()
        log_text = "" if log_missing else read_log_tail(self.log_path, self.tail_kb)
        hist_text = ""
        if not history_missing:
            hist_text = self.history_path.read_text(encoding="utf-8", errors="replace")
        parsed = parse_bridge_log(log_text) if log_text else empty_parsed_log()
        history = parse_history_csv(hist_text)
        replay, replay_missing = load_replay_report(self.replay_path)
        stall = self._stall_seconds(int(parsed.get("max_frame") or 0))
        alerts = compute_alerts(
            float(parsed["apm"]["current"]),
            int(parsed.get("max_frame") or 0),
            list(parsed.get("prod_frames") or []),
            stall,
        )
        return {
            "demo": False,
            "generated_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
            "log_path": str(self.log_path),
            "history_path": str(self.history_path),
            "log_missing": log_missing,
            "history_missing": history_missing,
            "revision": parsed.get("revision"),
            "max_frame": parsed.get("max_frame", 0),
            "apm": parsed["apm"],
            "opcodes": parsed["opcodes"],
            "drops": parsed["drops"],
            "history": history,
            "replay_missing": replay_missing,
            "replay_path": str(self.replay_path) if self.replay_path else None,
            "replay": replay,
            "alerts": alerts,
            "events": parsed.get("events") or [],
            "latency": parsed.get("latency"),
        }

    def get_config(self) -> Dict[str, Any]:
        if self.demo:
            return dict(self._demo_config)
        return read_bridge_ini(self.config_path)

    def set_config(self, updates: Dict[str, Any]) -> Dict[str, Any]:
        if self.demo:
            self._demo_config.update(updates)
            self._demo_config["demo"] = True
            self._demo_config["missing"] = False
            self._demo_config["config_path"] = "(demo)"
            self._demo_config["ini_keys"] = dict(API_TO_INI)
            return dict(self._demo_config)
        # Merge onto current disk values so partial POST works.
        current = read_bridge_ini(self.config_path)
        merged = {
            "hot_command_rate_limit_frames": current["hot_command_rate_limit_frames"],
            "dedup_window_frames": current["dedup_window_frames"],
            "log_verbose": current["log_verbose"],
            "pause_bot_commands": current["pause_bot_commands"],
        }
        merged.update(updates)
        return write_bridge_ini(self.config_path, merged)


def make_handler(state: DashboardState):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt: str, *args: Any) -> None:
            sys.stderr.write("%s - %s\n" % (self.address_string(), fmt % args))

        def _send(self, code: int, body: bytes, content_type: str) -> None:
            self.send_response(code)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def _send_json(self, code: int, payload: Any) -> None:
            data = json.dumps(payload).encode("utf-8")
            self._send(code, data, "application/json; charset=utf-8")

        def do_GET(self) -> None:  # noqa: N802
            path = urlparse(self.path).path
            if path in ("/", "/index.html"):
                self._send(200, state.index(), "text/html; charset=utf-8")
                return
            if path == "/api/health":
                self._send_json(200, {"ok": True, "demo": state.demo})
                return
            if path == "/api/snapshot":
                self._send_json(200, state.snapshot())
                return
            if path == "/api/config":
                self._send_json(200, state.get_config())
                return
            self._send_json(404, {"error": "not_found"})

        def do_POST(self) -> None:  # noqa: N802
            path = urlparse(self.path).path
            if path != "/api/config":
                self._send_json(404, {"error": "not_found"})
                return
            length = int(self.headers.get("Content-Length") or "0")
            raw = self.rfile.read(length) if length > 0 else b"{}"
            try:
                body = json.loads(raw.decode("utf-8"))
            except (UnicodeDecodeError, json.JSONDecodeError):
                self._send_json(400, {"error": "invalid JSON"})
                return
            updates, err = validate_config_updates(body)
            if err:
                self._send_json(400, {"error": err})
                return
            assert updates is not None
            self._send_json(200, state.set_config(updates))

    return Handler


class DashboardHTTPServer(ThreadingHTTPServer):
    """Threading HTTP server.

    On Windows, SO_REUSEADDR can bind a port that another process already owns
    and yield silent ERR_EMPTY_RESPONSE. Keep reuse enabled elsewhere (HTTPServer
    default) so TIME_WAIT restarts still work on Unix.
    """

    allow_reuse_address = os.name != "nt"


def create_dashboard_server(
    host: str,
    port: int,
    handler: Type[BaseHTTPRequestHandler],
    *,
    max_tries: int = 10,
) -> Tuple[DashboardHTTPServer, int]:
    """Bind the first free port in ``[port, port + max_tries)``.

    Raises the last OSError if every candidate fails.
    """
    if max_tries < 1:
        raise ValueError("max_tries must be >= 1")
    last_err: Optional[OSError] = None
    for offset in range(max_tries):
        candidate = port + offset
        try:
            server = DashboardHTTPServer((host, candidate), handler)
            return server, int(server.server_address[1])
        except OSError as exc:
            last_err = exc
    assert last_err is not None
    raise last_err


def parse_args(argv: Optional[Iterable[str]] = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(description="PurpleWave bridge live dashboard")
    p.add_argument("--host", default=DEFAULT_HOST)
    p.add_argument("--port", type=int, default=DEFAULT_PORT)
    p.add_argument("--log", default=None, help="Path to bridge.log")
    p.add_argument("--history", default=None, help="Path to reports/history.csv")
    p.add_argument(
        "--replay-report",
        default=None,
        help="Path to reports/replay_*.json (default: newest under reports/)",
    )
    p.add_argument(
        "--config",
        default=None,
        help="Path to bridge.ini (default: native/build-win32/Release/bridge.ini)",
    )
    p.add_argument(
        "--repo-root",
        default=None,
        help="Repo root for default path resolution",
    )
    p.add_argument("--demo", action="store_true", help="Serve synthetic data")
    p.add_argument(
        "--tail-kb",
        type=int,
        default=DEFAULT_TAIL_KB,
        help="Only parse the last N KiB of bridge.log",
    )
    return p.parse_args(list(argv) if argv is not None else None)


def main(argv: Optional[Iterable[str]] = None) -> int:
    args = parse_args(argv)
    root = Path(args.repo_root).resolve() if args.repo_root else repo_root_from_here()
    log_path = resolve_log_path(args.log, root)
    history_path = resolve_history_path(args.history, root)
    replay_path = resolve_replay_report_path(args.replay_report, root)
    config_path = resolve_config_path(args.config, root)
    state = DashboardState(
        log_path,
        history_path,
        args.tail_kb,
        args.demo,
        replay_path,
        config_path,
    )
    handler = make_handler(state)
    try:
        server, bound_port = create_dashboard_server(args.host, args.port, handler)
    except OSError as exc:
        end = args.port + 9
        print(
            f"failed to bind {args.host}:{args.port}..{end}: {exc}",
            file=sys.stderr,
            flush=True,
        )
        return 1
    mode = "demo" if args.demo else "live"
    # Print only after a successful bind so GUI URL discovery sees the real port.
    print(
        f"bridge dashboard ({mode}) http://{args.host}:{bound_port}/",
        flush=True,
    )
    if not args.demo:
        print(f"  log:     {log_path}  missing={not log_path.is_file()}", flush=True)
        print(
            f"  history: {history_path}  missing={not history_path.is_file()}",
            flush=True,
        )
        print(
            f"  replay:  {replay_path}  missing={replay_path is None or not replay_path.is_file()}",
            flush=True,
        )
        print(
            f"  config:  {config_path}  missing={not config_path.is_file()}",
            flush=True,
        )
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nshutting down", flush=True)
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
