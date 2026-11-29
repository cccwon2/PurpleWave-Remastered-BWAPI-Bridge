#!/usr/bin/env python3
"""Replay-only advanced analytics: stuck commands, macro scorecard, batch/compare."""

from __future__ import annotations

import csv
import json
import time
from collections import defaultdict
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Sequence, Tuple

import replay_loader as rl

FPS = 24
STUCK_WINDOW_FRAMES = 240
STUCK_MIN_COUNT = 30
NEAR_COORD_PX = 32  # ~1 build tile; same-cell quantization for spam grouping

# After this frame, Train/TrainFighter silence ≥ GAP_SILENCE_FRAMES is a gap.
MACRO_GAP_AFTER_FRAMES = 3 * 60 * FPS  # 3 minutes
MACRO_GAP_SILENCE_FRAMES = 60 * FPS  # 60 seconds

TRAIN_OPCODES = frozenset({0x1F, 0x27})  # Train, TrainFighter

# Key Protoss build / train milestones (BWAPI unit type IDs).
PROTOSS_MILESTONES: Tuple[Dict[str, Any], ...] = (
    {"key": "first_pylon", "label": "First Pylon", "opcode": 0x0C, "unit_id": 156},
    {"key": "first_gateway", "label": "First Gateway", "opcode": 0x0C, "unit_id": 160},
    {"key": "first_assimilator", "label": "First Assimilator", "opcode": 0x0C, "unit_id": 157},
    {"key": "first_cyber_core", "label": "First Cybernetics Core", "opcode": 0x0C, "unit_id": 164},
    {"key": "first_forge", "label": "First Forge", "opcode": 0x0C, "unit_id": 166},
    {"key": "first_robo", "label": "First Robotics Facility", "opcode": 0x0C, "unit_id": 155},
    {"key": "first_stargate", "label": "First Stargate", "opcode": 0x0C, "unit_id": 167},
    {"key": "first_nexus", "label": "First Nexus (expand)", "opcode": 0x0C, "unit_id": 154},
    {"key": "first_zealot", "label": "First Zealot", "opcode": 0x1F, "unit_id": 65},
    {"key": "first_dragoon", "label": "First Dragoon", "opcode": 0x1F, "unit_id": 66},
)


def _player_cmds(replay: Dict[str, Any], player_id: int) -> List[Dict[str, Any]]:
    return [
        c
        for c in (replay.get("commands") or [])
        if int(c["player_id"]) == int(player_id)
    ]


def _quantize_coord(v: int, cell: int = NEAR_COORD_PX) -> int:
    return int(v) // max(cell, 1)


def _identity_key(cmd: Dict[str, Any]) -> Tuple[Any, ...]:
    """Group key: same opcode + same target tag or near coords (or unit_id)."""
    op = int(cmd["opcode"])
    tag = cmd.get("target_tag")
    if tag is not None:
        return (op, "tag", int(tag))
    x, y = cmd.get("x"), cmd.get("y")
    if x is not None and y is not None:
        return (op, "xy", _quantize_coord(int(x)), _quantize_coord(int(y)))
    if cmd.get("unit_id") is not None:
        return (op, "unit", int(cmd["unit_id"]))
    return (op, "bare")


def _coords_of(cmd: Dict[str, Any]) -> Tuple[Optional[int], Optional[int]]:
    x = cmd.get("x")
    y = cmd.get("y")
    return (int(x) if x is not None else None, int(y) if y is not None else None)


def detect_stuck_commands(
    replay: Dict[str, Any],
    *,
    player_id: int,
    window_frames: int = STUCK_WINDOW_FRAMES,
    min_count: int = STUCK_MIN_COUNT,
) -> List[Dict[str, Any]]:
    """Flag same cmd+target/near-coords spam (≥min_count within window_frames).

    Reports start/end frame, count, type, and representative coords.
    """
    window = max(int(window_frames), 1)
    need = max(int(min_count), 1)
    cmds = sorted(_player_cmds(replay, player_id), key=lambda c: (c["frame"], c["opcode"]))
    by_key: Dict[Tuple[Any, ...], List[Dict[str, Any]]] = defaultdict(list)
    for c in cmds:
        by_key[_identity_key(c)].append(c)

    episodes: List[Dict[str, Any]] = []
    for key, group in by_key.items():
        frames = [int(c["frame"]) for c in group]
        n = len(frames)
        if n < need:
            continue
        i = 0
        while i <= n - need:
            # Grow j while within window from frames[i]
            j = i + need - 1
            if frames[j] - frames[i] > window:
                i += 1
                continue
            while j + 1 < n and frames[j + 1] - frames[i] <= window:
                j += 1
            # Maximal window starting at i that fits; take it as one episode
            slice_cmds = group[i : j + 1]
            count = len(slice_cmds)
            start_f = frames[i]
            end_f = frames[j]
            # Representative coords: first cmd with xy, else None
            rx = ry = None
            for c in slice_cmds:
                cx, cy = _coords_of(c)
                if cx is not None and cy is not None:
                    rx, ry = cx, cy
                    break
            tag = None
            if key[1] == "tag":
                tag = int(key[2])
            elif slice_cmds[0].get("target_tag") is not None:
                tag = int(slice_cmds[0]["target_tag"])
            op = int(key[0])
            episodes.append(
                {
                    "start_frame": start_f,
                    "end_frame": end_f,
                    "count": count,
                    "opcode": rl.format_opcode(op),
                    "name": rl.opcode_name(op),
                    "x": rx,
                    "y": ry,
                    "target_tag": tag,
                    "window_frames": window,
                }
            )
            # Continue after this episode (non-overlapping)
            i = j + 1
    episodes.sort(key=lambda e: (e["start_frame"], e["opcode"]))
    return episodes


def _first_milestone_frame(
    cmds: Sequence[Dict[str, Any]], opcode: int, unit_id: int
) -> Optional[int]:
    for c in cmds:
        if int(c["opcode"]) != opcode:
            continue
        if c.get("unit_id") is None:
            continue
        if int(c["unit_id"]) == int(unit_id):
            return int(c["frame"])
    return None


def detect_production_gaps(
    cmds: Sequence[Dict[str, Any]],
    *,
    frames: int,
    after_frame: int = MACRO_GAP_AFTER_FRAMES,
    silence_frames: int = MACRO_GAP_SILENCE_FRAMES,
) -> List[Dict[str, Any]]:
    """≥silence Train/TrainFighter gaps after `after_frame`."""
    after = max(int(after_frame), 0)
    silence = max(int(silence_frames), 1)
    end = max(int(frames), after)
    train_frames = sorted(
        int(c["frame"])
        for c in cmds
        if int(c["opcode"]) in TRAIN_OPCODES and int(c["frame"]) >= after
    )
    gaps: List[Dict[str, Any]] = []
    # Synthetic anchors: start-of-watch and end-of-match
    cursor = after
    for tf in train_frames + [end]:
        if tf - cursor >= silence:
            gaps.append(
                {
                    "start_frame": cursor,
                    "end_frame": tf,
                    "silence_frames": tf - cursor,
                    "silence_seconds": round((tf - cursor) / float(FPS), 1),
                }
            )
        cursor = tf
    return gaps


def macro_scorecard(
    replay: Dict[str, Any],
    *,
    player_id: int,
) -> Dict[str, Any]:
    """Protoss milestone timing + production gaps after 3 minutes."""
    cmds = sorted(_player_cmds(replay, player_id), key=lambda c: c["frame"])
    frames = int(replay.get("frames") or 0)
    milestones: List[Dict[str, Any]] = []
    for m in PROTOSS_MILESTONES:
        frame = _first_milestone_frame(cmds, int(m["opcode"]), int(m["unit_id"]))
        entry: Dict[str, Any] = {
            "key": m["key"],
            "label": m["label"],
            "opcode": rl.format_opcode(int(m["opcode"])),
            "unit_id": int(m["unit_id"]),
            "frame": frame,
            "seconds": round(frame / float(FPS), 1) if frame is not None else None,
            "hit": frame is not None,
        }
        milestones.append(entry)

    gaps = detect_production_gaps(cmds, frames=frames)
    return {
        "player_id": int(player_id),
        "frames": frames,
        "milestones": milestones,
        "production_gaps": gaps,
        "gap_count": len(gaps),
        "gap_after_frame": MACRO_GAP_AFTER_FRAMES,
        "gap_silence_frames": MACRO_GAP_SILENCE_FRAMES,
    }


def analyze_replay(
    replay: Dict[str, Any],
    *,
    player_id: int,
    stuck_window: int = STUCK_WINDOW_FRAMES,
    stuck_min_count: int = STUCK_MIN_COUNT,
) -> Dict[str, Any]:
    """Combine stuck-command + macro scorecard (+ EAPM/duration snapshot)."""
    stuck = detect_stuck_commands(
        replay,
        player_id=player_id,
        window_frames=stuck_window,
        min_count=stuck_min_count,
    )
    macro = macro_scorecard(replay, player_id=player_id)
    apm_info = (replay.get("player_apm") or {}).get(player_id) or {}
    if not apm_info and isinstance(replay.get("player_apm"), dict):
        apm_info = replay["player_apm"].get(str(player_id), {}) or {}
    frames = int(replay.get("frames") or 0)
    return {
        "player_id": int(player_id),
        "frames": frames,
        "duration_seconds": round(frames / float(FPS), 1) if frames else 0.0,
        "replay_apm": int(apm_info.get("apm") or 0),
        "replay_eapm": int(apm_info.get("eapm") or 0),
        "stuck_commands": stuck,
        "stuck_count": len(stuck),
        "stuck_cmd_total": sum(int(e["count"]) for e in stuck),
        "macro": macro,
        "gap_count": int(macro.get("gap_count") or 0),
    }


def _iter_replay_paths(directory: Path) -> List[Path]:
    paths: List[Path] = []
    for p in sorted(directory.iterdir()):
        if not p.is_file():
            continue
        suf = p.suffix.lower()
        if suf == ".json":
            # Prefer .json dumps; skip if a sibling .rep will also match via sidecar
            paths.append(p)
        elif suf == ".rep":
            # Skip if companion json exists (load_replay would prefer it anyway)
            if p.with_suffix(".json").is_file() or Path(str(p) + ".json").is_file():
                continue
            paths.append(p)
    return paths


def _row_from_analysis(
    name: str,
    source: str,
    analysis: Dict[str, Any],
) -> Dict[str, Any]:
    return {
        "name": name,
        "source": source,
        "player_id": analysis["player_id"],
        "frames": analysis["frames"],
        "duration_seconds": analysis["duration_seconds"],
        "replay_apm": analysis["replay_apm"],
        "replay_eapm": analysis["replay_eapm"],
        "stuck_count": analysis["stuck_count"],
        "stuck_cmd_total": analysis["stuck_cmd_total"],
        "gap_count": analysis["gap_count"],
    }


def run_batch(
    directory: Path,
    *,
    out_dir: Path,
    player_id: Optional[int] = None,
    screp: Optional[str] = None,
    allow_fallback: bool = True,
) -> Dict[str, Any]:
    """Analyze all .rep/.json in directory → batch_summary.md + .csv."""
    directory = directory.expanduser().resolve()
    if not directory.is_dir():
        raise FileNotFoundError(f"batch directory not found: {directory}")
    out_dir = out_dir.expanduser().resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    rows: List[Dict[str, Any]] = []
    details: List[Dict[str, Any]] = []
    errors: List[Dict[str, str]] = []

    for path in _iter_replay_paths(directory):
        try:
            replay = rl.load_replay(
                path, screp=screp, allow_fallback=allow_fallback
            )
            pid = int(player_id) if player_id is not None else rl.default_player_id(replay)
            analysis = analyze_replay(replay, player_id=pid)
            row = _row_from_analysis(path.stem, str(path), analysis)
            rows.append(row)
            details.append({"name": path.stem, "path": str(path), **analysis})
        except (OSError, ValueError, RuntimeError, json.JSONDecodeError) as exc:
            errors.append({"name": path.name, "error": str(exc)})

    summary = {
        "generated_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "directory": str(directory),
        "replay_count": len(rows),
        "error_count": len(errors),
        "averages": _averages(rows),
        "rows": rows,
        "errors": errors,
        "details": details,
    }
    md_path = out_dir / "batch_summary.md"
    csv_path = out_dir / "batch_summary.csv"
    json_path = out_dir / "batch_summary.json"
    md_path.write_text(render_batch_markdown(summary), encoding="utf-8")
    _write_batch_csv(csv_path, rows)
    json_path.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    summary["md_path"] = str(md_path)
    summary["csv_path"] = str(csv_path)
    summary["json_path"] = str(json_path)
    return summary


def _averages(rows: Sequence[Dict[str, Any]]) -> Dict[str, float]:
    if not rows:
        return {
            "avg_eapm": 0.0,
            "avg_apm": 0.0,
            "avg_duration_seconds": 0.0,
            "avg_gap_count": 0.0,
            "avg_stuck_count": 0.0,
            "avg_stuck_cmd_total": 0.0,
        }
    n = float(len(rows))

    def mean(key: str) -> float:
        return round(sum(float(r.get(key) or 0) for r in rows) / n, 2)

    return {
        "avg_eapm": mean("replay_eapm"),
        "avg_apm": mean("replay_apm"),
        "avg_duration_seconds": mean("duration_seconds"),
        "avg_gap_count": mean("gap_count"),
        "avg_stuck_count": mean("stuck_count"),
        "avg_stuck_cmd_total": mean("stuck_cmd_total"),
    }


def _write_batch_csv(path: Path, rows: Sequence[Dict[str, Any]]) -> None:
    fields = [
        "name",
        "source",
        "player_id",
        "frames",
        "duration_seconds",
        "replay_apm",
        "replay_eapm",
        "stuck_count",
        "stuck_cmd_total",
        "gap_count",
    ]
    with path.open("w", encoding="utf-8", newline="") as fh:
        writer = csv.DictWriter(fh, fieldnames=fields)
        writer.writeheader()
        for row in rows:
            writer.writerow({k: row.get(k) for k in fields})


def render_batch_markdown(summary: Dict[str, Any]) -> str:
    avg = summary.get("averages") or {}
    lines: List[str] = []
    lines.append("# Batch replay summary")
    lines.append("")
    lines.append(f"- Generated: `{summary.get('generated_at')}`")
    lines.append(f"- Directory: `{summary.get('directory')}`")
    lines.append(f"- Replays: **{summary.get('replay_count')}**")
    if summary.get("error_count"):
        lines.append(f"- Errors: **{summary.get('error_count')}**")
    lines.append("")
    lines.append("## Averages")
    lines.append("")
    lines.append("| Metric | Value |")
    lines.append("|---|---:|")
    lines.append(f"| Avg EAPM | {avg.get('avg_eapm')} |")
    lines.append(f"| Avg APM | {avg.get('avg_apm')} |")
    lines.append(f"| Avg duration (s) | {avg.get('avg_duration_seconds')} |")
    lines.append(f"| Avg production gaps | {avg.get('avg_gap_count')} |")
    lines.append(f"| Avg stuck episodes | {avg.get('avg_stuck_count')} |")
    lines.append(f"| Avg stuck cmd total | {avg.get('avg_stuck_cmd_total')} |")
    lines.append("")
    lines.append("## Per replay")
    lines.append("")
    lines.append("| Name | Frames | EAPM | Duration (s) | Gaps | Stuck |")
    lines.append("|---|---:|---:|---:|---:|---:|")
    for row in summary.get("rows") or []:
        lines.append(
            f"| {row.get('name')} | {row.get('frames')} | {row.get('replay_eapm')} | "
            f"{row.get('duration_seconds')} | {row.get('gap_count')} | {row.get('stuck_count')} |"
        )
    errors = summary.get("errors") or []
    if errors:
        lines.append("")
        lines.append("## Errors")
        lines.append("")
        for err in errors:
            lines.append(f"- `{err.get('name')}`: {err.get('error')}")
    lines.append("")
    return "\n".join(lines)


def _load_or_run_dir(
    directory: Path,
    *,
    player_id: Optional[int],
    screp: Optional[str],
    allow_fallback: bool,
) -> Dict[str, Any]:
    """Use existing batch_summary.json if present; else run batch in-memory."""
    directory = directory.expanduser().resolve()
    existing = directory / "batch_summary.json"
    if existing.is_file():
        data = json.loads(existing.read_text(encoding="utf-8"))
        if isinstance(data, dict) and "averages" in data:
            return data
    # Also accept reports/batch_summary.json when comparing report dirs
    # Run fresh analysis (writes nothing — caller may discard paths)
    import tempfile

    with tempfile.TemporaryDirectory() as td:
        return run_batch(
            directory,
            out_dir=Path(td),
            player_id=player_id,
            screp=screp,
            allow_fallback=allow_fallback,
        )


def compare_dirs(
    dir_a: Path,
    dir_b: Path,
    *,
    out_dir: Path,
    player_id: Optional[int] = None,
    screp: Optional[str] = None,
    allow_fallback: bool = True,
    label_a: str = "A",
    label_b: str = "B",
) -> Dict[str, Any]:
    """Compare avg EAPM, duration, gaps, spam counts between two replay dirs."""
    a = _load_or_run_dir(
        dir_a, player_id=player_id, screp=screp, allow_fallback=allow_fallback
    )
    b = _load_or_run_dir(
        dir_b, player_id=player_id, screp=screp, allow_fallback=allow_fallback
    )
    avg_a = a.get("averages") or _averages(a.get("rows") or [])
    avg_b = b.get("averages") or _averages(b.get("rows") or [])

    metrics = [
        ("avg_eapm", "Avg EAPM"),
        ("avg_duration_seconds", "Avg duration (s)"),
        ("avg_gap_count", "Avg production gaps"),
        ("avg_stuck_count", "Avg stuck episodes (spam)"),
        ("avg_stuck_cmd_total", "Avg stuck cmd total"),
        ("avg_apm", "Avg APM"),
    ]
    table: List[Dict[str, Any]] = []
    for key, label in metrics:
        va = float(avg_a.get(key) or 0)
        vb = float(avg_b.get(key) or 0)
        table.append(
            {
                "metric": label,
                "key": key,
                "a": va,
                "b": vb,
                "delta_b_minus_a": round(vb - va, 2),
            }
        )

    result = {
        "generated_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "dir_a": str(dir_a.expanduser().resolve()),
        "dir_b": str(dir_b.expanduser().resolve()),
        "label_a": label_a,
        "label_b": label_b,
        "count_a": int(a.get("replay_count") or len(a.get("rows") or [])),
        "count_b": int(b.get("replay_count") or len(b.get("rows") or [])),
        "averages_a": avg_a,
        "averages_b": avg_b,
        "table": table,
    }
    out_dir = out_dir.expanduser().resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    md_path = out_dir / "compare_summary.md"
    json_path = out_dir / "compare_summary.json"
    md_path.write_text(render_compare_markdown(result), encoding="utf-8")
    json_path.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    result["md_path"] = str(md_path)
    result["json_path"] = str(json_path)
    return result


def render_compare_markdown(result: Dict[str, Any]) -> str:
    la = result.get("label_a") or "A"
    lb = result.get("label_b") or "B"
    lines: List[str] = []
    lines.append(f"# Compare: {la} vs {lb}")
    lines.append("")
    lines.append(f"- Generated: `{result.get('generated_at')}`")
    lines.append(f"- {la}: `{result.get('dir_a')}` (n={result.get('count_a')})")
    lines.append(f"- {lb}: `{result.get('dir_b')}` (n={result.get('count_b')})")
    lines.append("")
    lines.append("| Metric | A | B | Δ (B−A) |")
    lines.append("|---|---:|---:|---:|")
    for row in result.get("table") or []:
        lines.append(
            f"| {row['metric']} | {row['a']} | {row['b']} | {row['delta_b_minus_a']} |"
        )
    lines.append("")
    return "\n".join(lines)


def render_analytics_markdown(analysis: Dict[str, Any]) -> str:
    """Markdown sections for stuck + macro (appendable to a report)."""
    lines: List[str] = []
    lines.append("## Stuck-command detector")
    lines.append("")
    stuck = analysis.get("stuck_commands") or []
    if not stuck:
        lines.append(
            f"_No stuck episodes (≥{STUCK_MIN_COUNT} same cmd+target/near-coords "
            f"within {STUCK_WINDOW_FRAMES}f)._"
        )
    else:
        lines.append(
            f"Episodes: **{len(stuck)}** (window {STUCK_WINDOW_FRAMES}f, "
            f"min count {STUCK_MIN_COUNT}, near ≤{NEAR_COORD_PX}px)"
        )
        lines.append("")
        lines.append("| Start | End | Count | Type | Coords | Tag |")
        lines.append("|---:|---:|---:|---|---|---:|")
        for e in stuck[:40]:
            coords = (
                f"({e['x']}, {e['y']})"
                if e.get("x") is not None and e.get("y") is not None
                else "—"
            )
            tag = e.get("target_tag") if e.get("target_tag") is not None else "—"
            lines.append(
                f"| {e['start_frame']} | {e['end_frame']} | {e['count']} | "
                f"`{e['opcode']}` {e['name']} | {coords} | {tag} |"
            )
    lines.append("")
    lines.append("## Macro scorecard")
    lines.append("")
    macro = analysis.get("macro") or {}
    lines.append("| Milestone | Frame | Seconds |")
    lines.append("|---|---:|---:|")
    for m in macro.get("milestones") or []:
        fr = m["frame"] if m.get("hit") else "—"
        sec = m["seconds"] if m.get("hit") else "—"
        lines.append(f"| {m['label']} | {fr} | {sec} |")
    gaps = macro.get("production_gaps") or []
    lines.append("")
    lines.append(
        f"Production gaps (Train/TrainFighter silence ≥60s after 3min): **{len(gaps)}**"
    )
    if gaps:
        lines.append("")
        lines.append("| Start | End | Silence (f) | Silence (s) |")
        lines.append("|---:|---:|---:|---:|")
        for g in gaps[:40]:
            lines.append(
                f"| {g['start_frame']} | {g['end_frame']} | "
                f"{g['silence_frames']} | {g['silence_seconds']} |"
            )
    lines.append("")
    return "\n".join(lines)
