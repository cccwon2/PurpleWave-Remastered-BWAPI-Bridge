#!/usr/bin/env python3
"""HUD overlay state & parsers — stdlib only, no GUI imports.

Mirrors tools/dashboard/server.py snapshot fields where useful so the overlay
can poll GET /api/snapshot or parse bridge.log directly.
"""

from __future__ import annotations

import json
import math
import re
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

FPS = 24
BUCKET_FRAMES = 24
DEFAULT_API = "http://127.0.0.1:8765/api/snapshot"
DEFAULT_ALPHA = 0.82
DEFAULT_POLL_MS = 1000
STALL_SECONDS = 10.0
APM_SPIKE_THRESHOLD = 5000.0
SPARKLINE_POINTS = 24
DEFAULT_TAIL_KB = 256

STAGE_RESULT = "jbwapi_unit_commands_result"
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
RE_REVISION = re.compile(r'"revision"\s*:\s*"([^"]*)"')
RE_STAGE = re.compile(r'"stage"\s*:\s*"([^"]+)"')


def bridge_apm(packets_submitted: int, frame: int) -> float:
    """True actions/min from cumulative submits at logic fps=24."""
    game_minutes = max(frame, 1) / float(FPS * 60)
    return float(packets_submitted) / game_minutes


def _safe_rate(num: int, den: int) -> float:
    return float(num) / float(max(den, 1))


def format_game_time(frame: int) -> str:
    """Format frame count as MM:SS game clock (24 fps)."""
    total_sec = max(0, int(frame)) // FPS
    minutes = total_sec // 60
    seconds = total_sec % 60
    return f"{minutes:02d}:{seconds:02d}"


def parse_result_line(line: str) -> Optional[Dict[str, Any]]:
    """Parse a jbwapi_unit_commands_result JSONL line."""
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


def read_log_tail(path: Path, tail_kb: int = DEFAULT_TAIL_KB) -> str:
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


def parse_bridge_log(text: str) -> Dict[str, Any]:
    """Aggregate frame/APM/drop rates from bridge.log JSONL text."""
    revision: Optional[str] = None
    max_frame = 0
    bucket_packets: Dict[int, int] = {}
    life_ingress = 0
    life_deduped = 0
    life_rate_limited = 0
    life_packets = 0

    for raw in text.splitlines():
        line = raw.strip()
        if not line or line[0] != "{":
            continue
        result = parse_result_line(line)
        if not result:
            continue
        frame = int(result["frame"])
        max_frame = max(max_frame, frame)
        if "revision" in result:
            revision = result["revision"]
        ingress = int(result["ingress"])
        deduped = int(result["deduped"])
        rate_limited = int(result["rate_limited"])
        packets = int(result["packets_submitted"])
        life_ingress += ingress
        life_deduped += deduped
        life_rate_limited += rate_limited
        life_packets += packets
        b = frame // BUCKET_FRAMES
        bucket_packets[b] = bucket_packets.get(b, 0) + packets

    buckets = sorted(bucket_packets)
    apm_series: List[Dict[str, Any]] = []
    running = 0
    for b in buckets:
        frame = (b + 1) * BUCKET_FRAMES
        running += bucket_packets.get(b, 0)
        apm_series.append(
            {"frame": frame, "apm": round(bridge_apm(running, frame), 1)}
        )

    current_apm = (
        round(bridge_apm(life_packets, max_frame), 1) if max_frame > 0 else 0.0
    )
    return {
        "revision": revision,
        "max_frame": max_frame,
        "apm": {"current": current_apm, "series": apm_series},
        "drops": {
            "ingress": life_ingress,
            "deduped": life_deduped,
            "rate_limited": life_rate_limited,
            "packets_submitted": life_packets,
            "dedup_rate": round(_safe_rate(life_deduped, life_ingress), 4),
            "rate_limit_rate": round(_safe_rate(life_rate_limited, life_ingress), 4),
        },
        "log_missing": False,
    }


def _as_float(value: Any, default: float = 0.0) -> float:
    try:
        if value is None:
            return default
        return float(value)
    except (TypeError, ValueError):
        return default


def _as_int(value: Any, default: int = 0) -> int:
    try:
        if value is None:
            return default
        return int(value)
    except (TypeError, ValueError):
        return default


def parse_api_snapshot(data: Any) -> Dict[str, Any]:
    """Tolerant parser for dashboard GET /api/snapshot JSON (dict or JSON text)."""
    if isinstance(data, (bytes, bytearray)):
        data = data.decode("utf-8", errors="replace")
    if isinstance(data, str):
        data = json.loads(data)
    if not isinstance(data, dict):
        raise ValueError("snapshot must be a JSON object")

    apm_block = data.get("apm") if isinstance(data.get("apm"), dict) else {}
    drops_block = data.get("drops") if isinstance(data.get("drops"), dict) else {}
    series_raw = apm_block.get("series") if isinstance(apm_block, dict) else None
    series: List[Dict[str, Any]] = []
    if isinstance(series_raw, list):
        for item in series_raw:
            if not isinstance(item, dict):
                continue
            series.append(
                {
                    "frame": _as_int(item.get("frame")),
                    "apm": round(_as_float(item.get("apm")), 1),
                }
            )

    # Flat alternatives (older / alternate schemas).
    max_frame = _as_int(
        data.get("max_frame", data.get("frame", data.get("current_frame", 0)))
    )
    current_apm = _as_float(
        apm_block.get("current", data.get("apm_current", data.get("bridge_apm", 0.0)))
    )
    dedup_rate = _as_float(
        drops_block.get("dedup_rate", data.get("dedup_rate", 0.0))
    )
    rate_limit_rate = _as_float(
        drops_block.get("rate_limit_rate", data.get("rate_limit_rate", 0.0))
    )

    return {
        "demo": bool(data.get("demo", False)),
        "revision": data.get("revision"),
        "max_frame": max_frame,
        "apm": {"current": round(current_apm, 1), "series": series},
        "drops": {
            "ingress": _as_int(drops_block.get("ingress", data.get("ingress", 0))),
            "deduped": _as_int(drops_block.get("deduped", data.get("deduped", 0))),
            "rate_limited": _as_int(
                drops_block.get("rate_limited", data.get("rate_limited", 0))
            ),
            "packets_submitted": _as_int(
                drops_block.get(
                    "packets_submitted", data.get("packets_submitted", 0)
                )
            ),
            "dedup_rate": round(dedup_rate, 4),
            "rate_limit_rate": round(rate_limit_rate, 4),
        },
        "log_missing": bool(data.get("log_missing", False)),
        "alerts": data.get("alerts") if isinstance(data.get("alerts"), list) else [],
    }


@dataclass
class HudMetrics:
    """Normalized HUD fields derived from a snapshot + connection tracker."""

    frame: int = 0
    game_time: str = "00:00"
    apm: float = 0.0
    apm_history: List[float] = field(default_factory=list)
    dedup_rate: float = 0.0
    rate_limit_rate: float = 0.0
    connection: str = "IDLE"  # LIVE | STALL | IDLE
    alert: bool = False
    alert_reasons: List[str] = field(default_factory=list)
    revision: Optional[str] = None
    source: str = "none"

    def as_dict(self) -> Dict[str, Any]:
        return {
            "frame": self.frame,
            "game_time": self.game_time,
            "apm": self.apm,
            "apm_history": list(self.apm_history),
            "dedup_rate": self.dedup_rate,
            "rate_limit_rate": self.rate_limit_rate,
            "connection": self.connection,
            "alert": self.alert,
            "alert_reasons": list(self.alert_reasons),
            "revision": self.revision,
            "source": self.source,
        }


@dataclass
class ConnectionTracker:
    """Track frame progress across polls for LIVE / STALL / IDLE."""

    stall_seconds: float = STALL_SECONDS
    last_frame: int = 0
    last_advance_wall: Optional[float] = None
    seen_live: bool = False

    def observe(self, frame: int, now: Optional[float] = None) -> str:
        now = time.monotonic() if now is None else now
        frame = max(0, int(frame))
        if frame <= 0 and not self.seen_live:
            self.last_frame = 0
            return "IDLE"
        if frame > self.last_frame:
            self.last_frame = frame
            self.last_advance_wall = now
            self.seen_live = True
            return "LIVE"
        # Frame dropped below last_frame after we were live → rematch / new game.
        if frame > 0 and frame < self.last_frame:
            self.last_frame = frame
            self.last_advance_wall = now
            self.seen_live = True
            return "LIVE"
        if not self.seen_live:
            return "IDLE"
        if self.last_advance_wall is None:
            self.last_advance_wall = now
            return "LIVE"
        if (now - self.last_advance_wall) > self.stall_seconds:
            return "STALL"
        return "LIVE"

    def reset(self) -> None:
        self.last_frame = 0
        self.last_advance_wall = None
        self.seen_live = False


def judge_alerts(
    apm: float,
    connection: str,
    *,
    apm_threshold: float = APM_SPIKE_THRESHOLD,
    snapshot_alerts: Optional[Sequence[Any]] = None,
) -> Tuple[bool, List[str]]:
    """Return (alert, reasons) for APM spike / stall (and passthrough ids)."""
    reasons: List[str] = []
    if connection == "STALL":
        reasons.append("stall")
    if apm > apm_threshold:
        reasons.append("apm_spike")
    if snapshot_alerts:
        for item in snapshot_alerts:
            if isinstance(item, dict):
                aid = str(item.get("id") or item.get("label") or "").strip()
                if aid == "apm_high" and "apm_spike" not in reasons:
                    reasons.append("apm_spike")
                elif aid == "frame_stall" and "stall" not in reasons:
                    reasons.append("stall")
                elif aid and aid not in reasons:
                    # Keep known dashboard ids visible without inventing noise.
                    if aid in ("prod_stall", "apm_high", "frame_stall"):
                        reasons.append(aid if aid != "apm_high" else "apm_spike")
    return (len(reasons) > 0, reasons)


def snapshot_to_metrics(
    snap: Dict[str, Any],
    tracker: ConnectionTracker,
    *,
    now: Optional[float] = None,
    source: str = "snapshot",
    apm_threshold: float = APM_SPIKE_THRESHOLD,
) -> HudMetrics:
    """Build HudMetrics from a normalized snapshot dict."""
    frame = _as_int(snap.get("max_frame", 0))
    apm_block = snap.get("apm") if isinstance(snap.get("apm"), dict) else {}
    drops = snap.get("drops") if isinstance(snap.get("drops"), dict) else {}
    apm = _as_float(apm_block.get("current", 0.0))
    series = apm_block.get("series") if isinstance(apm_block.get("series"), list) else []
    history: List[float] = []
    for item in series[-SPARKLINE_POINTS:]:
        if isinstance(item, dict):
            history.append(_as_float(item.get("apm")))
        else:
            history.append(_as_float(item))
    if not history and apm > 0:
        history = [apm]
    connection = tracker.observe(frame, now=now)
    alert, reasons = judge_alerts(
        apm,
        connection,
        apm_threshold=apm_threshold,
        snapshot_alerts=snap.get("alerts") if isinstance(snap.get("alerts"), list) else None,
    )
    return HudMetrics(
        frame=frame,
        game_time=format_game_time(frame),
        apm=round(apm, 1),
        apm_history=history,
        dedup_rate=round(_as_float(drops.get("dedup_rate", 0.0)), 4),
        rate_limit_rate=round(_as_float(drops.get("rate_limit_rate", 0.0)), 4),
        connection=connection,
        alert=alert,
        alert_reasons=reasons,
        revision=snap.get("revision") if isinstance(snap.get("revision"), str) else None,
        source=source,
    )


def generate_demo_snapshot(tick: int = 0) -> Dict[str, Any]:
    """Simulated live snapshot that advances with tick (for --demo)."""
    tick = max(0, int(tick))
    # Advance ~1 game-second per tick (24 frames).
    max_frame = max(BUCKET_FRAMES, (tick + 1) * BUCKET_FRAMES)
    buckets = max(1, max_frame // BUCKET_FRAMES)
    apm_series: List[Dict[str, Any]] = []
    running = 0
    for i in range(1, buckets + 1):
        frame = i * BUCKET_FRAMES
        # Mild oscillation + slow climb so sparkline is interesting.
        burst = 35 + int(18 * math.sin(i / 3.0)) + (i % 5) * 3
        running += burst
        apm_series.append(
            {"frame": frame, "apm": round(bridge_apm(running, frame), 1)}
        )
    current = apm_series[-1]["apm"]
    # Periodic APM spike every ~20 ticks for alert demo.
    if tick > 0 and tick % 20 == 19:
        current = APM_SPIKE_THRESHOLD + 250.0
        apm_series[-1]["apm"] = round(current, 1)
    dedup = round(0.55 + (tick % 7) * 0.02, 4)
    rate_lim = round(0.01 + (tick % 5) * 0.003, 4)
    return {
        "demo": True,
        "revision": "overlay_demo",
        "max_frame": max_frame,
        "apm": {"current": current, "series": apm_series[-SPARKLINE_POINTS:]},
        "drops": {
            "ingress": 1000 + tick * 40,
            "deduped": int((1000 + tick * 40) * dedup),
            "rate_limited": int((1000 + tick * 40) * rate_lim),
            "packets_submitted": running,
            "dedup_rate": dedup,
            "rate_limit_rate": rate_lim,
        },
        "log_missing": False,
        "alerts": (
            [{"id": "apm_high", "level": "warn", "label": "APM > 5000"}]
            if current > APM_SPIKE_THRESHOLD
            else []
        ),
    }


class DemoFeed:
    """Stateful demo source that advances on each poll."""

    def __init__(self, start_tick: int = 0) -> None:
        self.tick = start_tick

    def next_snapshot(self) -> Dict[str, Any]:
        snap = generate_demo_snapshot(self.tick)
        self.tick += 1
        return snap


def sparkline_bars(values: Sequence[float], width: int = 12) -> str:
    """Render a compact unicode sparkline for HUD text."""
    if not values:
        return "·" * width
    chars = "▁▂▃▄▅▆▇█"
    trimmed = list(values)[-width:]
    while len(trimmed) < width:
        trimmed.insert(0, 0.0)
    peak = max(trimmed) or 1.0
    out = []
    for v in trimmed:
        idx = int(round((max(0.0, v) / peak) * (len(chars) - 1)))
        out.append(chars[idx])
    return "".join(out)


def pct(rate: float) -> str:
    return f"{rate * 100.0:.1f}%"
