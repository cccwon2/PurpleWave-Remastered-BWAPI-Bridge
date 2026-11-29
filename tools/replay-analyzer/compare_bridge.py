#!/usr/bin/env python3
"""Compare Remaster replay commands to bridge.log in frame windows.

Writes reports/replay_<name>.md + .json (APM/EAPM, production miss suspects,
build-order timeline, opcode diff, stuck-command + macro scorecard).

Also supports --batch / --compare for replay-only advanced analytics.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import time
from collections import defaultdict
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Sequence, Tuple

import analytics as adv
import replay_loader as rl

FPS = 24
DEFAULT_WINDOW = 24
PRODUCTION = (
    (0x1F, "Train"),
    (0x27, "TrainFighter"),
    (0x0C, "Build"),
    (0x32, "Upgrade"),
    (0x30, "Research"),
)

RE_PACKET_HEX = re.compile(r'"packet_hex"\s*:\s*"([0-9a-fA-F]{2})')
RE_SUBMITTED = re.compile(r'"submitted"\s*:\s*true')
RE_STAGE = re.compile(r'"stage"\s*:\s*"([^"]+)"')
RE_REVISION = re.compile(r'"revision"\s*:\s*"([^"]*)"')
RE_INT_FIELD = re.compile(
    r'"(frame|command_frame|ingress|encoded|deduped|rate_limited|packets_submitted)"\s*:\s*(-?\d+)'
)


def repo_root_from_here() -> Path:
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


def bridge_apm(packets_submitted: int, frame: int) -> float:
    game_minutes = max(frame, 1) / float(FPS * 60)
    return float(packets_submitted) / game_minutes


def sanitize_name(name: str) -> str:
    out = []
    for ch in name.strip():
        if ch.isalnum() or ch in ("-", "_"):
            out.append(ch)
        elif ch in (" ", ".",):
            out.append("_")
    cleaned = "".join(out).strip("_") or "replay"
    return cleaned[:80]


def parse_bridge_events(text: str) -> Dict[str, Any]:
    """Extract submitted opcodes (with frames) + result aggregates from JSONL."""
    packets: List[Dict[str, Any]] = []  # {frame, opcode}
    revision: Optional[str] = None
    max_frame = 0
    life_packets = 0
    last_result_frame = 0
    result_frames: List[Tuple[int, int]] = []  # (frame, packets_submitted this line)

    for raw in text.splitlines():
        line = raw.strip()
        if not line or line[0] != "{":
            continue

        fields = {m.group(1): int(m.group(2)) for m in RE_INT_FIELD.finditer(line)}
        stage_m = RE_STAGE.search(line)
        stage = stage_m.group(1) if stage_m else ""

        if stage == "jbwapi_unit_commands_result" and "frame" in fields:
            frame = fields["frame"]
            max_frame = max(max_frame, frame)
            last_result_frame = frame
            pk = fields.get("packets_submitted", 0)
            life_packets += pk
            result_frames.append((frame, pk))
            rev = RE_REVISION.search(line)
            if rev:
                revision = rev.group(1)
            continue

        if stage == "match_end" and "frame" in fields:
            max_frame = max(max_frame, fields["frame"])
            continue

        if RE_SUBMITTED.search(line):
            hm = RE_PACKET_HEX.search(line)
            if not hm:
                continue
            opcode = int(hm.group(1), 16)
            frame = fields.get("command_frame", fields.get("frame", last_result_frame))
            max_frame = max(max_frame, frame)
            packets.append({"frame": int(frame), "opcode": opcode})

    return {
        "packets": packets,
        "revision": revision,
        "max_frame": max_frame,
        "packets_submitted": life_packets,
        "result_frames": result_frames,
    }


def _bucket(frame: int, window: int) -> int:
    return int(frame) // max(window, 1)


def compare_replay_to_bridge(
    replay: Dict[str, Any],
    bridge: Dict[str, Any],
    *,
    player_id: int,
    window_frames: int = DEFAULT_WINDOW,
) -> Dict[str, Any]:
    cmds = [
        c
        for c in (replay.get("commands") or [])
        if int(c["player_id"]) == int(player_id)
    ]
    packets = list(bridge.get("packets") or [])
    frames = int(replay.get("frames") or bridge.get("max_frame") or 0)
    max_frame = max(frames, int(bridge.get("max_frame") or 0))
    window = max(int(window_frames), 1)

    # --- APM ---
    apm_info = (replay.get("player_apm") or {}).get(player_id) or (
        replay.get("player_apm") or {}
    ).get(str(player_id)) or {}
    if not apm_info and isinstance(replay.get("player_apm"), dict):
        # keys may be int already
        apm_info = replay["player_apm"].get(player_id, {})
    replay_apm = int(apm_info.get("apm") or 0)
    replay_eapm = int(apm_info.get("eapm") or 0)
    if replay_apm == 0 and cmds and frames > 0:
        minutes = max(frames, 1) / float(FPS * 60)
        replay_apm = int(round(len(cmds) / minutes))

    bridge_packets = int(bridge.get("packets_submitted") or len(packets))
    b_apm = (
        round(bridge_apm(bridge_packets, max(max_frame, 1)), 1) if max_frame else 0.0
    )
    apm_ratio = round(b_apm / float(max(replay_apm, 1)), 3)

    # Per-window series
    rep_buckets: Dict[int, int] = defaultdict(int)
    for c in cmds:
        rep_buckets[_bucket(c["frame"], window)] += 1
    br_buckets: Dict[int, int] = defaultdict(int)
    for p in packets:
        br_buckets[_bucket(p["frame"], window)] += 1
    all_b = sorted(set(rep_buckets) | set(br_buckets))
    series = [
        {
            "frame": (b + 1) * window,
            "replay_actions": rep_buckets.get(b, 0),
            "bridge_packets": br_buckets.get(b, 0),
        }
        for b in all_b
    ]

    # --- Production suspects ---
    suspects: List[Dict[str, Any]] = []
    suspect_totals: Dict[str, Dict[str, Any]] = {}
    for opcode, name in PRODUCTION:
        rep_op = [c for c in cmds if int(c["opcode"]) == opcode]
        br_op = [p for p in packets if int(p["opcode"]) == opcode]
        rep_b: Dict[int, int] = defaultdict(int)
        br_b: Dict[int, int] = defaultdict(int)
        for c in rep_op:
            rep_b[_bucket(c["frame"], window)] += 1
        for p in br_op:
            br_b[_bucket(p["frame"], window)] += 1
        miss = 0
        for b in sorted(set(rep_b) | set(br_b)):
            rc = rep_b.get(b, 0)
            bc = br_b.get(b, 0)
            if rc > bc:
                delta = rc - bc
                miss += delta
                suspects.append(
                    {
                        "opcode": rl.format_opcode(opcode),
                        "name": name,
                        "frame": b * window,
                        "replay_count": rc,
                        "bridge_count": bc,
                        "delta": delta,
                    }
                )
        global_miss = max(len(rep_op) - len(br_op), 0)
        suspect_totals[rl.format_opcode(opcode)] = {
            "name": name,
            "replay": len(rep_op),
            "bridge": len(br_op),
            "miss": max(global_miss, miss),
        }

    # --- Build order timeline (production only) ---
    build_order: List[Dict[str, Any]] = []
    for c in sorted(cmds, key=lambda x: (x["frame"], x["opcode"])):
        op = int(c["opcode"])
        if op not in rl.PRODUCTION_OPCODES:
            continue
        entry = {
            "frame": c["frame"],
            "opcode": c["opcode_hex"],
            "name": c["name"],
        }
        if c.get("unit_id") is not None:
            entry["unit_id"] = c["unit_id"]
        if c.get("tech_id") is not None:
            entry["tech_id"] = c["tech_id"]
        if c.get("upgrade_id") is not None:
            entry["upgrade_id"] = c["upgrade_id"]
        build_order.append(entry)

    # --- Opcode histogram diff ---
    rep_hist: Dict[int, int] = defaultdict(int)
    for c in cmds:
        rep_hist[int(c["opcode"])] += 1
    br_hist: Dict[int, int] = defaultdict(int)
    for p in packets:
        br_hist[int(p["opcode"])] += 1
    opcode_diff = []
    for op in sorted(set(rep_hist) | set(br_hist)):
        r = rep_hist.get(op, 0)
        b = br_hist.get(op, 0)
        opcode_diff.append(
            {
                "opcode": rl.format_opcode(op),
                "name": rl.opcode_name(op),
                "replay": r,
                "bridge": b,
                "delta": r - b,
            }
        )
    opcode_diff.sort(key=lambda row: (-abs(row["delta"]), row["opcode"]))

    return {
        "player_id": int(player_id),
        "frames": frames,
        "max_frame": max_frame,
        "window_frames": window,
        "revision": bridge.get("revision"),
        "apm": {
            "replay_apm": replay_apm,
            "replay_eapm": replay_eapm,
            "bridge_apm": b_apm,
            "bridge_packets": bridge_packets,
            "apm_ratio": apm_ratio,
            "series": series,
        },
        "suspects": suspects,
        "suspect_totals": suspect_totals,
        "build_order": build_order,
        "opcode_diff": opcode_diff,
    }


def build_report(
    replay: Dict[str, Any],
    bridge: Dict[str, Any],
    compared: Dict[str, Any],
    *,
    replay_path: str,
    log_path: str,
    analysis: Optional[Dict[str, Any]] = None,
) -> Dict[str, Any]:
    if analysis is None:
        analysis = adv.analyze_replay(replay, player_id=int(compared["player_id"]))
    return {
        "generated_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "replay_path": replay_path,
        "log_path": log_path,
        "loader": replay.get("loader"),
        "map": replay.get("map") or "",
        "title": replay.get("title") or "",
        "frames": compared["frames"],
        "player_id": compared["player_id"],
        "revision": compared.get("revision"),
        "window_frames": compared["window_frames"],
        "apm": compared["apm"],
        "suspects": compared["suspects"],
        "suspect_totals": compared["suspect_totals"],
        "build_order": compared["build_order"],
        "opcode_diff": compared["opcode_diff"],
        "stuck_commands": analysis.get("stuck_commands") or [],
        "stuck_count": analysis.get("stuck_count") or 0,
        "macro": analysis.get("macro") or {},
        "gap_count": analysis.get("gap_count") or 0,
        "analytics": analysis,
    }


def render_markdown(report: Dict[str, Any]) -> str:
    apm = report.get("apm") or {}
    lines: List[str] = []
    lines.append(f"# Replay vs bridge: {report.get('map') or Path(report.get('replay_path') or 'replay').stem}")
    lines.append("")
    lines.append(f"- Generated: `{report.get('generated_at')}`")
    lines.append(f"- Replay: `{report.get('replay_path')}` (loader `{report.get('loader')}`)")
    lines.append(f"- Log: `{report.get('log_path')}`")
    lines.append(f"- Frames: **{report.get('frames')}** · player_id **{report.get('player_id')}** · window **{report.get('window_frames')}**")
    if report.get("revision"):
        lines.append(f"- Bridge revision: `{report.get('revision')}`")
    lines.append("")
    lines.append("## APM / EAPM")
    lines.append("")
    lines.append("| Metric | Value |")
    lines.append("|---|---:|")
    lines.append(f"| Replay APM | {apm.get('replay_apm')} |")
    lines.append(f"| Replay EAPM | {apm.get('replay_eapm')} |")
    lines.append(f"| Bridge APM (packets/min) | {apm.get('bridge_apm')} |")
    lines.append(f"| Bridge packets | {apm.get('bridge_packets')} |")
    lines.append(f"| bridge/replay APM ratio | {apm.get('apm_ratio')} |")
    lines.append("")
    lines.append("## Production miss / drop suspects")
    lines.append("")
    totals = report.get("suspect_totals") or {}
    lines.append("| Opcode | Name | Replay | Bridge | Miss |")
    lines.append("|---|---|---:|---:|---:|")
    for op, row in totals.items():
        lines.append(
            f"| `{op}` | {row.get('name')} | {row.get('replay')} | {row.get('bridge')} | {row.get('miss')} |"
        )
    suspects = report.get("suspects") or []
    if suspects:
        lines.append("")
        lines.append(f"Window hits with replay > bridge: **{len(suspects)}** (showing up to 40)")
        lines.append("")
        lines.append("| Frame | Opcode | Name | Replay | Bridge | Δ |")
        lines.append("|---:|---|---|---:|---:|---:|")
        for s in suspects[:40]:
            lines.append(
                f"| {s['frame']} | `{s['opcode']}` | {s['name']} | {s['replay_count']} | {s['bridge_count']} | {s['delta']} |"
            )
    else:
        lines.append("")
        lines.append("No per-window production shortfalls detected.")
    lines.append("")
    lines.append("## Build-order timeline")
    lines.append("")
    bo = report.get("build_order") or []
    if not bo:
        lines.append("_No Train/Build/Upgrade/Research/TrainFighter commands for this player._")
    else:
        lines.append("| Frame | Opcode | Name | Detail |")
        lines.append("|---:|---|---|---|")
        for e in bo[:80]:
            detail_parts = []
            for k in ("unit_id", "tech_id", "upgrade_id"):
                if k in e and e[k] is not None:
                    detail_parts.append(f"{k}={e[k]}")
            detail = ", ".join(detail_parts) if detail_parts else "—"
            lines.append(
                f"| {e['frame']} | `{e['opcode']}` | {e['name']} | {detail} |"
            )
        if len(bo) > 80:
            lines.append("")
            lines.append(f"_… {len(bo) - 80} more entries in JSON report._")
    lines.append("")
    lines.append("## Opcode diff (replay − bridge)")
    lines.append("")
    lines.append("| Opcode | Name | Replay | Bridge | Δ |")
    lines.append("|---|---|---:|---:|---:|")
    for row in (report.get("opcode_diff") or [])[:25]:
        lines.append(
            f"| `{row['opcode']}` | {row['name']} | {row['replay']} | {row['bridge']} | {row['delta']} |"
        )
    lines.append("")
    analysis = report.get("analytics") or {
        "stuck_commands": report.get("stuck_commands") or [],
        "macro": report.get("macro") or {},
    }
    lines.append(adv.render_analytics_markdown(analysis).rstrip())
    lines.append("")
    return "\n".join(lines)


def write_reports(report: Dict[str, Any], out_dir: Path, name: str) -> Tuple[Path, Path]:
    out_dir.mkdir(parents=True, exist_ok=True)
    stem = f"replay_{sanitize_name(name)}"
    json_path = out_dir / f"{stem}.json"
    md_path = out_dir / f"{stem}.md"
    json_path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    md_path.write_text(render_markdown(report), encoding="utf-8")
    return md_path, json_path


def parse_args(argv: Optional[Iterable[str]] = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(
        description="Compare Remaster replay cmds to bridge.log; batch/compare analytics"
    )
    p.add_argument("--rep", default=None, help="Path to .rep or screp .json")
    p.add_argument("--log", default=None, help="Path to bridge.log")
    p.add_argument("--out-dir", default=None, help="Report directory (default: <repo>/reports)")
    p.add_argument("--window", type=int, default=DEFAULT_WINDOW, help="Frame window size")
    p.add_argument("--player-id", type=int, default=None, help="Replay player id to analyze")
    p.add_argument("--screp", default=None, help="Path to screp binary")
    p.add_argument("--name", default=None, help="Report name stem (default: rep filename)")
    p.add_argument("--repo-root", default=None, help="Repo root for path resolution")
    p.add_argument(
        "--no-fallback",
        action="store_true",
        help="Fail if screp/JSON unavailable (do not use zlib fallback)",
    )
    p.add_argument(
        "--batch",
        default=None,
        metavar="DIR",
        help="Analyze all .rep/.json in DIR → reports/batch_summary.md + .csv",
    )
    p.add_argument(
        "--compare",
        nargs=2,
        metavar=("DIR_A", "DIR_B"),
        default=None,
        help="Compare avg EAPM/duration/gaps/spam between two replay dirs",
    )
    return p.parse_args(list(argv) if argv is not None else None)


def main(argv: Optional[Iterable[str]] = None) -> int:
    args = parse_args(argv)
    root = Path(args.repo_root).resolve() if args.repo_root else repo_root_from_here()
    out_dir = Path(args.out_dir).expanduser().resolve() if args.out_dir else (root / "reports")

    if args.batch:
        summary = adv.run_batch(
            Path(args.batch),
            out_dir=out_dir,
            player_id=args.player_id,
            screp=args.screp,
            allow_fallback=not args.no_fallback,
        )
        print(f"wrote {summary['md_path']}")
        print(f"wrote {summary['csv_path']}")
        avg = summary.get("averages") or {}
        print(
            f"batch n={summary.get('replay_count')} avg_eapm={avg.get('avg_eapm')} "
            f"avg_gaps={avg.get('avg_gap_count')} avg_stuck={avg.get('avg_stuck_count')}"
        )
        return 0

    if args.compare:
        result = adv.compare_dirs(
            Path(args.compare[0]),
            Path(args.compare[1]),
            out_dir=out_dir,
            player_id=args.player_id,
            screp=args.screp,
            allow_fallback=not args.no_fallback,
        )
        print(f"wrote {result['md_path']}")
        for row in result.get("table") or []:
            if row["key"] in (
                "avg_eapm",
                "avg_duration_seconds",
                "avg_gap_count",
                "avg_stuck_count",
            ):
                print(
                    f"{row['metric']}: A={row['a']} B={row['b']} Δ={row['delta_b_minus_a']}"
                )
        return 0

    if not args.rep:
        print("error: --rep is required unless using --batch or --compare", file=sys.stderr)
        return 2

    rep_path = Path(args.rep).expanduser().resolve()
    log_path = resolve_log_path(args.log, root)

    if not rep_path.exists():
        print(f"error: replay not found: {rep_path}", file=sys.stderr)
        return 2
    if not log_path.is_file():
        print(f"error: bridge.log not found: {log_path}", file=sys.stderr)
        return 2

    replay = rl.load_replay(
        rep_path,
        screp=args.screp,
        allow_fallback=not args.no_fallback,
    )
    bridge_text = log_path.read_text(encoding="utf-8", errors="replace")
    bridge = parse_bridge_events(bridge_text)

    player_id = (
        int(args.player_id)
        if args.player_id is not None
        else rl.default_player_id(replay)
    )
    compared = compare_replay_to_bridge(
        replay, bridge, player_id=player_id, window_frames=args.window
    )
    analysis = adv.analyze_replay(replay, player_id=player_id)
    report = build_report(
        replay,
        bridge,
        compared,
        replay_path=str(replay.get("rep_path") or replay.get("source_path") or rep_path),
        log_path=str(log_path),
        analysis=analysis,
    )
    name = args.name or rep_path.stem
    md_path, json_path = write_reports(report, out_dir, name)
    print(f"wrote {md_path}")
    print(f"wrote {json_path}")
    miss_sum = sum(int(v.get("miss") or 0) for v in (report.get("suspect_totals") or {}).values())
    print(
        f"player={player_id} replay_apm={report['apm']['replay_apm']} "
        f"bridge_apm={report['apm']['bridge_apm']} production_miss={miss_sum} "
        f"stuck={report.get('stuck_count')} gaps={report.get('gap_count')}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
