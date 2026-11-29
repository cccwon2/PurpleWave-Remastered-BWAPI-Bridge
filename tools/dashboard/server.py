#!/usr/bin/env python3
"""Local bridge live dashboard — stdlib only.

Serves a dark single-page UI and JSON snapshots parsed from bridge.log +
reports/history.csv. See docs/bridge-live-dashboard.md (project store) /
tools/dashboard/README.md.
"""

from __future__ import annotations

import argparse
import csv
import io
import json
import re
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Tuple
from urllib.parse import urlparse

FPS = 24
BUCKET_FRAMES = 24
DEFAULT_HOST = "127.0.0.1"
DEFAULT_PORT = 8765
DEFAULT_TAIL_KB = 512
RECENT_HISTORY = 20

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

STAGE_RESULT = "jbwapi_unit_commands_result"
RE_PACKET_HEX = re.compile(r'"packet_hex"\s*:\s*"([0-9a-fA-F]{2})')
RE_SUBMITTED = re.compile(r'"submitted"\s*:\s*true')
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
    """Aggregate APM series, opcode hist, and drop rates from JSONL text."""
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

    # Track last cumulative-ish estimate: sum of packets_submitted on result lines
    # (each line is per-frame submits, not lifetime — see bridge.cpp).
    cumulative_packets = 0

    for raw in text.splitlines():
        line = raw.strip()
        if not line or line[0] != "{":
            continue

        op = parse_packet_opcode(line)
        if op is not None:
            opcode_counts[op] = opcode_counts.get(op, 0) + 1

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
            continue

        mend = parse_match_end(line)
        if mend:
            max_frame = max(max_frame, int(mend.get("frame", 0)))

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
    }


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
    # Allow extra columns; require core ones.
    missing = expected - {h.strip() for h in reader.fieldnames if h}
    if missing and "result" in missing:
        # Unusable without result.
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
    # Newest first: reverse file order.
    recent = list(reversed(rows))[:recent_n]
    return {
        "wins": wins,
        "losses": losses,
        "draws": draws,
        "unknown": unknown,
        "win_rate": round(win_rate, 4),
        "recent": recent,
    }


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
    return {
        "demo": True,
        "generated_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "log_path": "(demo)",
        "history_path": "(demo)",
        "log_missing": False,
        "history_missing": False,
        "revision": "jbwapi_server_v2_rc6_apm_rate_limit",
        "max_frame": 30 * BUCKET_FRAMES,
        "apm": {"current": apm_series[-1]["apm"], "series": apm_series},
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


def build_snapshot(
    log_path: Path,
    history_path: Path,
    tail_kb: int,
    demo: bool,
    replay_path: Optional[Path] = None,
) -> Dict[str, Any]:
    if demo:
        return demo_snapshot()

    log_missing = not log_path.is_file()
    history_missing = not history_path.is_file()

    log_text = "" if log_missing else read_log_tail(log_path, tail_kb)
    hist_text = ""
    if not history_missing:
        hist_text = history_path.read_text(encoding="utf-8", errors="replace")

    parsed = parse_bridge_log(log_text) if log_text else {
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
    }
    history = parse_history_csv(hist_text)
    replay, replay_missing = load_replay_report(replay_path)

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
    ) -> None:
        self.log_path = log_path
        self.history_path = history_path
        self.tail_kb = tail_kb
        self.demo = demo
        self.replay_path = replay_path
        self._index: Optional[bytes] = None

    def index(self) -> bytes:
        if self._index is None:
            self._index = load_index_html()
        return self._index

    def snapshot(self) -> Dict[str, Any]:
        return build_snapshot(
            self.log_path,
            self.history_path,
            self.tail_kb,
            self.demo,
            self.replay_path,
        )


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

        def do_GET(self) -> None:  # noqa: N802
            path = urlparse(self.path).path
            if path in ("/", "/index.html"):
                self._send(200, state.index(), "text/html; charset=utf-8")
                return
            if path == "/api/health":
                payload = {"ok": True, "demo": state.demo}
                data = json.dumps(payload).encode("utf-8")
                self._send(200, data, "application/json; charset=utf-8")
                return
            if path == "/api/snapshot":
                data = json.dumps(state.snapshot()).encode("utf-8")
                self._send(200, data, "application/json; charset=utf-8")
                return
            self._send(404, b'{"error":"not_found"}', "application/json; charset=utf-8")

    return Handler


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
    state = DashboardState(
        log_path, history_path, args.tail_kb, args.demo, replay_path
    )
    handler = make_handler(state)
    server = ThreadingHTTPServer((args.host, args.port), handler)
    mode = "demo" if args.demo else "live"
    print(
        f"bridge dashboard ({mode}) http://{args.host}:{args.port}/",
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
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nshutting down", flush=True)
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
