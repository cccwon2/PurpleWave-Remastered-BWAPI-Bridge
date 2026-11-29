#!/usr/bin/env python3
"""Build a self-contained dark HTML match report site from reports/.

Stdlib only. Collects history.csv, match_*.md, series_*.json, and optional
replay_*.{json,md} into a single offline index.html with summary cards,
charts, bot/series tables, and a filterable match drilldown.
"""

from __future__ import annotations

import argparse
import csv
import html
import json
import math
import re
import sys
from datetime import datetime, timedelta, timezone
from io import StringIO
from pathlib import Path
from typing import Any

FRAMES_PER_MINUTE = 24 * 60


def utc_now_iso() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _to_float(value: Any, default: float | None = None) -> float | None:
    if value is None or value == "":
        return default
    try:
        return float(value)
    except (TypeError, ValueError):
        return default


def _to_int(value: Any, default: int | None = None) -> int | None:
    if value is None or value == "":
        return default
    try:
        return int(float(value))
    except (TypeError, ValueError):
        return default


def _norm_result(value: Any) -> str:
    text = str(value or "unknown").strip().lower()
    if text in {"win", "loss", "draw", "incomplete", "unknown"}:
        return text
    return "unknown"


def parse_top_opcodes(raw: Any) -> list[dict[str, Any]]:
    """Parse 'Select:12;Train:3' or list/dict payloads into [{name,count}]."""
    if raw is None or raw == "":
        return []
    if isinstance(raw, list):
        out: list[dict[str, Any]] = []
        for item in raw:
            if isinstance(item, dict):
                name = str(item.get("name") or item.get("Name") or item.get("opcode") or "?")
                count = _to_int(item.get("count", item.get("Count")), 0) or 0
                out.append({"name": name, "count": count})
            else:
                out.append({"name": str(item), "count": 0})
        return out
    text = str(raw).strip()
    if not text:
        return []
    out = []
    for part in text.split(";"):
        part = part.strip()
        if not part:
            continue
        if ":" in part:
            name, count_s = part.rsplit(":", 1)
            out.append({"name": name.strip(), "count": _to_int(count_s, 0) or 0})
        else:
            out.append({"name": part, "count": 0})
    return out


def normalize_match_row(row: dict[str, str], source: str = "history.csv") -> dict[str, Any]:
    """Normalize Export-MatchReport or dashboard history.csv schemas."""
    keys = {k.lower().strip(): v for k, v in row.items() if k is not None}

    def get(*names: str, default: str = "") -> str:
        for name in names:
            if name in keys and keys[name] not in (None, ""):
                return str(keys[name])
        return default

    timestamp = get("exported_utc", "timestamp", "generated_at")
    bot_name = get("bot_name", "bot", default="unknown")
    bot_type = get("bot_type", default="")
    result = _norm_result(get("result", default="unknown"))
    frames = _to_int(get("duration_frames", "frames"), 0) or 0
    duration_min = _to_float(get("duration_minutes"))
    if duration_min is None and frames:
        duration_min = round(frames / FRAMES_PER_MINUTE, 3)
    packets = _to_int(get("packets_submitted"), 0) or 0
    apm = _to_float(get("bridge_apm_est", "apm"))
    if apm is None and packets and frames:
        game_minutes = max(frames, 1) / FRAMES_PER_MINUTE
        # Export-MatchReport uses packets * 60 / game_minutes (inflated meter).
        apm = round(packets * 60.0 / max(game_minutes, 1e-9), 1)
    ingress = _to_int(get("ingress"), 0) or 0
    deduped = _to_int(get("deduped"), 0) or 0
    rate_limited = _to_int(get("rate_limited"), 0) or 0
    dedup_pct = _to_float(get("dedup_ratio_pct"))
    if dedup_pct is None and ingress:
        dedup_pct = round(100.0 * deduped / ingress, 2)
    rate_pct = _to_float(get("rate_limit_ratio_pct"))
    if rate_pct is None and ingress:
        rate_pct = round(100.0 * rate_limited / ingress, 2)
    report_file = get("report_file")
    revision = get("revision")
    map_name = get("map", default="")
    opponent = get("opponent", default="")
    notes = get("notes", default="")
    bridge_log = get("bridge_log", default="")
    top_opcodes = parse_top_opcodes(get("top_opcodes"))

    return {
        "id": "",
        "timestamp": timestamp,
        "bot_name": bot_name,
        "bot_type": bot_type,
        "result": result,
        "duration_frames": frames,
        "duration_minutes": duration_min if duration_min is not None else 0.0,
        "packets_submitted": packets,
        "bridge_apm_est": apm if apm is not None else 0.0,
        "ingress": ingress,
        "deduped": deduped,
        "dedup_ratio_pct": dedup_pct if dedup_pct is not None else 0.0,
        "rate_limited": rate_limited,
        "rate_limit_ratio_pct": rate_pct if rate_pct is not None else 0.0,
        "top_opcodes": top_opcodes,
        "report_file": report_file,
        "bridge_log": bridge_log,
        "revision": revision,
        "map": map_name,
        "opponent": opponent,
        "notes": notes,
        "markdown": "",
        "source": source,
    }


def parse_history_csv(text: str, source: str = "history.csv") -> list[dict[str, Any]]:
    text = text.lstrip("\ufeff").strip()
    if not text:
        return []
    reader = csv.DictReader(StringIO(text))
    matches: list[dict[str, Any]] = []
    for i, row in enumerate(reader):
        if not row or all((v is None or str(v).strip() == "") for v in row.values()):
            continue
        match = normalize_match_row({str(k): ("" if v is None else str(v)) for k, v in row.items()}, source)
        match["id"] = f"m{i + 1}"
        matches.append(match)
    return matches


def load_history_csv(path: Path) -> list[dict[str, Any]]:
    if not path.is_file():
        return []
    return parse_history_csv(path.read_text(encoding="utf-8", errors="replace"), source=str(path.name))


def load_series_json(path: Path) -> dict[str, Any] | None:
    if not path.is_file():
        return None
    try:
        data = json.loads(path.read_text(encoding="utf-8", errors="replace"))
    except json.JSONDecodeError:
        return None
    if not isinstance(data, dict):
        return None
    scenario = data.get("Scenario") or data.get("scenario") or {}
    if not isinstance(scenario, dict):
        scenario = {}
    games = data.get("Games") or data.get("games") or []
    if not isinstance(games, list):
        games = []
    return {
        "file": path.name,
        "series_name": str(data.get("SeriesName") or data.get("series_name") or path.stem),
        "generated_at": str(data.get("GeneratedAtUtc") or data.get("generated_at") or ""),
        "started_at": str(data.get("StartedAtUtc") or data.get("started_at") or ""),
        "ended_at": str(data.get("EndedAtUtc") or data.get("ended_at") or ""),
        "bot_name": str(scenario.get("BotName") or scenario.get("bot_name") or ""),
        "bot_type": str(scenario.get("BotType") or scenario.get("bot_type") or ""),
        "opponent": str(scenario.get("Opponent") or scenario.get("opponent") or ""),
        "description": str(scenario.get("Description") or scenario.get("description") or ""),
        "planned_games": _to_int(data.get("PlannedGames", data.get("planned_games")), 0) or 0,
        "completed_games": _to_int(data.get("CompletedGames", data.get("completed_games")), 0) or 0,
        "wins": _to_int(data.get("Wins", data.get("wins")), 0) or 0,
        "losses": _to_int(data.get("Losses", data.get("losses")), 0) or 0,
        "incomplete": _to_int(data.get("Incomplete", data.get("incomplete")), 0) or 0,
        "avg_duration_minutes": _to_float(data.get("AvgDurationMinutes", data.get("avg_duration_minutes"))),
        "avg_bridge_apm": _to_float(data.get("AvgBridgeApm", data.get("avg_bridge_apm"))),
        "max_bridge_apm": _to_float(data.get("MaxBridgeApm", data.get("max_bridge_apm"))),
        "avg_dedup_ratio_pct": _to_float(data.get("AvgDedupRatioPct", data.get("avg_dedup_ratio_pct"))),
        "games": games,
        "raw": data,
    }


def load_all_series(reports_dir: Path) -> list[dict[str, Any]]:
    series: list[dict[str, Any]] = []
    for path in sorted(reports_dir.glob("series_*.json")):
        item = load_series_json(path)
        if item is not None:
            series.append(item)
    return series


def load_match_markdowns(reports_dir: Path) -> dict[str, str]:
    out: dict[str, str] = {}
    for path in sorted(reports_dir.glob("match_*.md")):
        out[path.name] = path.read_text(encoding="utf-8", errors="replace")
    return out


def load_replay_summaries(reports_dir: Path) -> list[dict[str, Any]]:
    out: list[dict[str, Any]] = []
    for path in sorted(reports_dir.glob("replay_*.json")):
        try:
            data = json.loads(path.read_text(encoding="utf-8", errors="replace"))
        except json.JSONDecodeError:
            continue
        if not isinstance(data, dict):
            continue
        apm = data.get("apm") if isinstance(data.get("apm"), dict) else {}
        out.append(
            {
                "file": path.name,
                "map": data.get("map") or "",
                "loader": data.get("loader") or "",
                "replay_apm": apm.get("replay_apm"),
                "bridge_apm": apm.get("bridge_apm"),
                "apm_ratio": apm.get("apm_ratio"),
                "suspect_totals": data.get("suspect_totals") or {},
            }
        )
    return out


def attach_markdown(matches: list[dict[str, Any]], markdowns: dict[str, str]) -> None:
    by_stem = {Path(name).stem: body for name, body in markdowns.items()}
    for match in matches:
        report = match.get("report_file") or ""
        body = ""
        if report and report in markdowns:
            body = markdowns[report]
        elif report:
            stem = Path(report).stem
            body = by_stem.get(stem, "")
        if not body and match.get("timestamp"):
            # Best-effort: match_YYYYMMDD_HHMMSS.md from exported timestamp.
            ts = re.sub(r"[^0-9]", "", str(match["timestamp"]))[:14]
            if len(ts) >= 14:
                candidate = f"match_{ts[:8]}_{ts[8:14]}"
                body = by_stem.get(candidate, "")
        match["markdown"] = body


def _mean(values: list[float]) -> float | None:
    if not values:
        return None
    return sum(values) / len(values)


def summarize_matches(matches: list[dict[str, Any]]) -> dict[str, Any]:
    wins = sum(1 for m in matches if m["result"] == "win")
    losses = sum(1 for m in matches if m["result"] == "loss")
    draws = sum(1 for m in matches if m["result"] == "draw")
    incomplete = sum(1 for m in matches if m["result"] in {"incomplete", "unknown"})
    decided = wins + losses
    win_rate = (wins / decided) if decided else 0.0
    durations = [float(m["duration_minutes"]) for m in matches if m.get("duration_minutes")]
    apms = [float(m["bridge_apm_est"]) for m in matches if m.get("bridge_apm_est")]
    dedups = [float(m["dedup_ratio_pct"]) for m in matches if m.get("dedup_ratio_pct") is not None]
    rates = [float(m["rate_limit_ratio_pct"]) for m in matches if m.get("rate_limit_ratio_pct") is not None]
    avg_duration = _mean(durations)
    avg_apm = _mean(apms)
    avg_dedup = _mean(dedups)
    avg_rate = _mean(rates)
    return {
        "total_games": len(matches),
        "wins": wins,
        "losses": losses,
        "draws": draws,
        "incomplete": incomplete,
        "win_rate": win_rate,
        "avg_duration_minutes": round(avg_duration, 3) if avg_duration is not None else None,
        "avg_bridge_apm": round(avg_apm, 1) if avg_apm is not None else None,
        "avg_dedup_ratio_pct": round(avg_dedup, 2) if avg_dedup is not None else None,
        "avg_rate_limit_ratio_pct": round(avg_rate, 2) if avg_rate is not None else None,
    }


def bot_revision_table(matches: list[dict[str, Any]]) -> list[dict[str, Any]]:
    groups: dict[tuple[str, str], list[dict[str, Any]]] = {}
    for match in matches:
        key = (str(match.get("bot_name") or "unknown"), str(match.get("revision") or ""))
        groups.setdefault(key, []).append(match)
    rows: list[dict[str, Any]] = []
    for (bot, rev), items in sorted(groups.items(), key=lambda kv: (-len(kv[1]), kv[0][0], kv[0][1])):
        summary = summarize_matches(items)
        rows.append(
            {
                "bot_name": bot,
                "revision": rev,
                "games": summary["total_games"],
                "wins": summary["wins"],
                "losses": summary["losses"],
                "win_rate": summary["win_rate"],
                "avg_bridge_apm": summary["avg_bridge_apm"],
                "avg_duration_minutes": summary["avg_duration_minutes"],
                "avg_dedup_ratio_pct": summary["avg_dedup_ratio_pct"],
            }
        )
    return rows


def demo_dataset() -> dict[str, Any]:
    """Synthetic 15-game dataset (PurpleWave / krasi0 / Monster)."""
    base = datetime(2026, 11, 20, 12, 0, 0, tzinfo=timezone.utc)
    bots = [
        ("PurpleWave", "JavaJar", "jbwapi_server_v2_rc6_apm_rate_limit"),
        ("krasi0", "NativeExe", "jbwapi_server_v2_rc6_apm_rate_limit"),
        ("Monster", "NativeExe", "jbwapi_server_v2_rc5"),
        ("PurpleWave", "JavaJar", "jbwapi_server_v2_rc5"),
        ("Simplicity", "NativeExe", "jbwapi_server_v2_rc6_apm_rate_limit"),
    ]
    maps = ["Fighting Spirit", "Python", "Benzene", "Destination", "Heartbreak Ridge"]
    opponents = ["Terran", "Zerg", "Protoss"]
    results_cycle = [
        "win", "loss", "win", "win", "loss",
        "win", "draw", "loss", "win", "win",
        "loss", "win", "incomplete", "win", "loss",
    ]
    opcode_sets = [
        [("Select", 4200), ("Move_RC_Position", 3100), ("Train", 180), ("Build", 95)],
        [("Select", 3800), ("Attack_Rally_Unit", 900), ("Train", 220), ("Upgrade", 40)],
        [("Select", 5100), ("Move_RC_Position", 2700), ("TrainFighter", 60), ("Research", 25)],
    ]
    matches: list[dict[str, Any]] = []
    for i in range(15):
        bot_name, bot_type, revision = bots[i % len(bots)]
        result = results_cycle[i]
        frames = 7000 + i * 700 + (i % 3) * 400
        duration_min = round(frames / FRAMES_PER_MINUTE, 3)
        packets = 35000 + i * 4200
        # Inflated Export-MatchReport style APM for demo consistency with CSV exporter.
        game_minutes = max(frames, 1) / FRAMES_PER_MINUTE
        apm = round(packets * 60.0 / game_minutes, 1)
        ingress = 50000 + i * 5000
        deduped = int(ingress * (0.55 + (i % 5) * 0.03))
        rate_limited = int(ingress * (0.004 + (i % 4) * 0.001))
        dedup_pct = round(100.0 * deduped / ingress, 2)
        rate_pct = round(100.0 * rate_limited / ingress, 2)
        ts = base + timedelta(hours=i * 3)
        ts_s = ts.strftime("%Y-%m-%dT%H:%M:%SZ")
        report = f"match_{ts.strftime('%Y%m%d_%H%M%S')}.md"
        opcodes = opcode_sets[i % len(opcode_sets)]
        md = "\n".join(
            [
                f"# Match report — {bot_name}",
                "",
                "| Field | Value |",
                "|---|---|",
                f"| Exported (UTC) | {ts_s} |",
                f"| Bot | {bot_name} |",
                f"| BotType | {bot_type} |",
                f"| Result | {result} |",
                f"| Duration | {frames} frames (~{duration_min} min @ 24fps) |",
                f"| Packets submitted | {packets} |",
                f"| Bridge APM est. | {apm} |",
                f"| Dedup ratio | {dedup_pct}% |",
                f"| Rate-limit ratio | {rate_pct}% |",
                f"| Bridge revision | {revision} |",
                "",
                "## Top opcodes (from `packet_hex`)",
                "",
                "| Rank | Opcode | Count |",
                "|---:|---|---:|",
            ]
            + [f"| {rank} | {name} | {count} |" for rank, (name, count) in enumerate(opcodes, 1)]
            + ["", "## Notes", "", "- Demo synthetic match."]
        )
        matches.append(
            {
                "id": f"m{i + 1}",
                "timestamp": ts_s,
                "bot_name": bot_name,
                "bot_type": bot_type,
                "result": result,
                "duration_frames": frames,
                "duration_minutes": duration_min,
                "packets_submitted": packets,
                "bridge_apm_est": apm,
                "ingress": ingress,
                "deduped": deduped,
                "dedup_ratio_pct": dedup_pct,
                "rate_limited": rate_limited,
                "rate_limit_ratio_pct": rate_pct,
                "top_opcodes": [{"name": n, "count": c} for n, c in opcodes],
                "report_file": report,
                "bridge_log": "demo/bridge.log",
                "revision": revision,
                "map": maps[i % len(maps)],
                "opponent": opponents[i % len(opponents)],
                "notes": "demo",
                "markdown": md,
                "source": "demo",
            }
        )

    series = [
        {
            "file": "series_demo_pw.json",
            "series_name": "PurpleWave-vs-Computer",
            "generated_at": (base + timedelta(days=1)).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "started_at": base.strftime("%Y-%m-%dT%H:%M:%SZ"),
            "ended_at": (base + timedelta(hours=12)).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "bot_name": "PurpleWave",
            "bot_type": "JavaJar",
            "opponent": "Computer",
            "description": "PurpleWave (Protoss) vs Computer (Terran)",
            "planned_games": 5,
            "completed_games": 5,
            "wins": 3,
            "losses": 2,
            "incomplete": 0,
            "avg_duration_minutes": 8.4,
            "avg_bridge_apm": 51200.0,
            "max_bridge_apm": 61000.0,
            "avg_dedup_ratio_pct": 62.5,
            "games": [],
            "raw": {},
        },
        {
            "file": "series_demo_krasi0.json",
            "series_name": "krasi0-vs-terran",
            "generated_at": (base + timedelta(days=2)).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "started_at": (base + timedelta(days=1)).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "ended_at": (base + timedelta(days=1, hours=8)).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "bot_name": "krasi0",
            "bot_type": "NativeExe",
            "opponent": "Computer",
            "description": "krasi0 (Terran) vs Computer (Zerg)",
            "planned_games": 3,
            "completed_games": 3,
            "wins": 2,
            "losses": 1,
            "incomplete": 0,
            "avg_duration_minutes": 9.1,
            "avg_bridge_apm": 44800.0,
            "max_bridge_apm": 50200.0,
            "avg_dedup_ratio_pct": 58.0,
            "games": [],
            "raw": {},
        },
    ]
    replays = [
        {
            "file": "replay_demo_fs.json",
            "map": "Fighting Spirit",
            "loader": "demo",
            "replay_apm": 210,
            "bridge_apm": 880,
            "apm_ratio": 4.19,
            "suspect_totals": {"0x1f": {"name": "Train", "replay": 12, "bridge": 10, "miss": 2}},
        }
    ]
    return build_payload(
        matches=matches,
        series=series,
        replays=replays,
        reports_dir="(demo)",
        demo=True,
        history_missing=False,
    )


def build_payload(
    *,
    matches: list[dict[str, Any]],
    series: list[dict[str, Any]],
    replays: list[dict[str, Any]],
    reports_dir: str,
    demo: bool,
    history_missing: bool,
) -> dict[str, Any]:
    # Stable chronological order for charts (oldest → newest).
    ordered = sorted(
        matches,
        key=lambda m: (str(m.get("timestamp") or ""), str(m.get("id") or "")),
    )
    for i, match in enumerate(ordered, 1):
        match["id"] = match.get("id") or f"m{i}"
        match["index"] = i
    summary = summarize_matches(ordered)
    return {
        "demo": demo,
        "generated_at": utc_now_iso(),
        "reports_dir": reports_dir,
        "history_missing": history_missing,
        "summary": summary,
        "matches": ordered,
        "bots": bot_revision_table(ordered),
        "series": series,
        "replays": replays,
        "charts": {
            "results": [
                {"index": m["index"], "result": m["result"], "timestamp": m["timestamp"], "bot_name": m["bot_name"]}
                for m in ordered
            ],
            "apm": [
                {"index": m["index"], "value": m["bridge_apm_est"], "timestamp": m["timestamp"]}
                for m in ordered
            ],
            "dedup": [
                {"index": m["index"], "dedup": m["dedup_ratio_pct"], "rate_limit": m["rate_limit_ratio_pct"]}
                for m in ordered
            ],
        },
    }


def collect_reports(reports_dir: Path) -> dict[str, Any]:
    reports_dir = reports_dir.resolve()
    history_path = reports_dir / "history.csv"
    history_missing = not history_path.is_file()
    matches = load_history_csv(history_path)
    markdowns = load_match_markdowns(reports_dir)
    attach_markdown(matches, markdowns)
    # Orphan match markdowns not referenced by history still appear as sparse rows.
    referenced = {m.get("report_file") for m in matches}
    for name, body in markdowns.items():
        if name in referenced:
            continue
        matches.append(
            {
                "id": f"md-{Path(name).stem}",
                "timestamp": "",
                "bot_name": "unknown",
                "bot_type": "",
                "result": "unknown",
                "duration_frames": 0,
                "duration_minutes": 0.0,
                "packets_submitted": 0,
                "bridge_apm_est": 0.0,
                "ingress": 0,
                "deduped": 0,
                "dedup_ratio_pct": 0.0,
                "rate_limited": 0,
                "rate_limit_ratio_pct": 0.0,
                "top_opcodes": [],
                "report_file": name,
                "bridge_log": "",
                "revision": "",
                "map": "",
                "opponent": "",
                "notes": "markdown-only",
                "markdown": body,
                "source": name,
            }
        )
    series = load_all_series(reports_dir)
    replays = load_replay_summaries(reports_dir)
    return build_payload(
        matches=matches,
        series=series,
        replays=replays,
        reports_dir=str(reports_dir),
        demo=False,
        history_missing=history_missing,
    )


def _fmt_num(value: Any, digits: int = 1) -> str:
    if value is None:
        return "n/a"
    try:
        num = float(value)
    except (TypeError, ValueError):
        return "n/a"
    if math.isnan(num):
        return "n/a"
    if digits == 0:
        return str(int(round(num)))
    return f"{num:.{digits}f}"


def _fmt_pct(value: Any) -> str:
    if value is None:
        return "n/a"
    try:
        return f"{100.0 * float(value):.1f}%"
    except (TypeError, ValueError):
        return "n/a"


def render_html(payload: dict[str, Any]) -> str:
    data_json = json.dumps(payload, ensure_ascii=False, separators=(",", ":"))
    # Prevent </script> breakouts in embedded JSON.
    data_json = data_json.replace("<", "\\u003c").replace(">", "\\u003e").replace("&", "\\u0026")
    summary = payload["summary"]
    demo_pill = '<span class="pill demo">demo</span>' if payload.get("demo") else '<span class="pill ok">live data</span>'
    missing_pill = (
        '<span class="pill miss">history.csv missing</span>' if payload.get("history_missing") else ""
    )
    title = "Match report site" + (" (demo)" if payload.get("demo") else "")

    bot_rows = []
    for row in payload.get("bots") or []:
        bot_rows.append(
            "<tr>"
            f"<td>{html.escape(str(row.get('bot_name') or ''))}</td>"
            f"<td class='mono'>{html.escape(str(row.get('revision') or '—'))}</td>"
            f"<td>{row.get('games', 0)}</td>"
            f"<td>{row.get('wins', 0)}-{row.get('losses', 0)}</td>"
            f"<td>{_fmt_pct(row.get('win_rate'))}</td>"
            f"<td>{_fmt_num(row.get('avg_bridge_apm'), 1)}</td>"
            f"<td>{_fmt_num(row.get('avg_duration_minutes'), 2)}</td>"
            f"<td>{_fmt_num(row.get('avg_dedup_ratio_pct'), 2)}%</td>"
            "</tr>"
        )
    if not bot_rows:
        bot_rows.append("<tr><td colspan='8' class='muted'>No bot rows</td></tr>")

    series_rows = []
    for row in payload.get("series") or []:
        decided = (row.get("wins") or 0) + (row.get("losses") or 0)
        wr = (row.get("wins") or 0) / decided if decided else None
        series_rows.append(
            "<tr>"
            f"<td>{html.escape(str(row.get('series_name') or ''))}</td>"
            f"<td>{html.escape(str(row.get('bot_name') or ''))}</td>"
            f"<td>{html.escape(str(row.get('opponent') or ''))}</td>"
            f"<td>{row.get('wins', 0)}-{row.get('losses', 0)} ({row.get('incomplete', 0)} inc)</td>"
            f"<td>{_fmt_pct(wr)}</td>"
            f"<td>{_fmt_num(row.get('avg_bridge_apm'), 1)}</td>"
            f"<td>{_fmt_num(row.get('avg_duration_minutes'), 2)}</td>"
            f"<td>{_fmt_num(row.get('avg_dedup_ratio_pct'), 2)}%</td>"
            "</tr>"
        )
    if not series_rows:
        series_rows.append("<tr><td colspan='8' class='muted'>No series_*.json found</td></tr>")

    replay_rows = []
    for row in payload.get("replays") or []:
        replay_rows.append(
            "<tr>"
            f"<td class='mono'>{html.escape(str(row.get('file') or ''))}</td>"
            f"<td>{html.escape(str(row.get('map') or '—'))}</td>"
            f"<td>{_fmt_num(row.get('replay_apm'), 1)}</td>"
            f"<td>{_fmt_num(row.get('bridge_apm'), 1)}</td>"
            f"<td>{_fmt_num(row.get('apm_ratio'), 2)}</td>"
            "</tr>"
        )
    if not replay_rows:
        replay_rows.append("<tr><td colspan='5' class='muted'>No replay_*.json found</td></tr>")

    return f"""<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="utf-8" />
  <meta name="viewport" content="width=device-width, initial-scale=1" />
  <title>{html.escape(title)}</title>
  <style>
    :root {{
      --bg: #0e1116;
      --panel: #161b22;
      --border: #2a323d;
      --text: #e6edf3;
      --muted: #8b949e;
      --accent: #3d9cfd;
      --good: #3fb950;
      --warn: #d29922;
      --bad: #f85149;
      --grid: #21262d;
      --apm: #58a6ff;
      --dedup: #d2a8ff;
      --rate: #ffa657;
    }}
    * {{ box-sizing: border-box; }}
    body {{
      margin: 0;
      font-family: "Segoe UI", "IBM Plex Sans", system-ui, sans-serif;
      background: radial-gradient(1200px 600px at 10% -10%, #1a2332 0%, var(--bg) 55%);
      color: var(--text);
      min-height: 100vh;
    }}
    header {{
      display: flex; flex-wrap: wrap; align-items: baseline; gap: 0.75rem 1.5rem;
      padding: 1.25rem 1.5rem 0.75rem; border-bottom: 1px solid var(--border);
    }}
    header h1 {{ margin: 0; font-size: 1.25rem; font-weight: 600; letter-spacing: 0.02em; }}
    .meta {{ color: var(--muted); font-size: 0.85rem; }}
    .pill {{
      display: inline-block; padding: 0.15rem 0.55rem; border-radius: 999px;
      border: 1px solid var(--border); font-size: 0.75rem; color: var(--muted);
    }}
    .pill.demo {{ border-color: var(--warn); color: var(--warn); }}
    .pill.ok {{ border-color: var(--good); color: var(--good); }}
    .pill.miss {{ border-color: var(--bad); color: var(--bad); }}
    main {{ padding: 1rem 1.5rem 2.5rem; display: flex; flex-direction: column; gap: 1rem; }}
    .cards {{
      display: grid; grid-template-columns: repeat(5, minmax(0, 1fr)); gap: 0.75rem;
    }}
    @media (max-width: 1100px) {{ .cards {{ grid-template-columns: repeat(2, minmax(0, 1fr)); }} }}
    @media (max-width: 640px) {{ .cards {{ grid-template-columns: 1fr; }} }}
    .card {{
      background: var(--panel); border: 1px solid var(--border); border-radius: 8px;
      padding: 0.9rem 1rem;
    }}
    .card .label {{ color: var(--muted); font-size: 0.75rem; text-transform: uppercase; letter-spacing: 0.04em; }}
    .card .value {{ font-size: 1.45rem; font-weight: 600; margin-top: 0.25rem; }}
    .panel {{
      background: var(--panel); border: 1px solid var(--border); border-radius: 8px;
      padding: 1rem;
    }}
    .panel h2 {{ margin: 0 0 0.75rem; font-size: 1rem; font-weight: 600; }}
    .charts {{
      display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: 0.75rem;
    }}
    @media (max-width: 1100px) {{ .charts {{ grid-template-columns: 1fr; }} }}
    .chart-box {{
      background: #0f141b; border: 1px solid var(--border); border-radius: 8px; padding: 0.6rem;
    }}
    .chart-box h3 {{ margin: 0 0 0.4rem; font-size: 0.8rem; color: var(--muted); font-weight: 500; }}
    canvas {{ width: 100%; height: 160px; display: block; }}
    table {{ width: 100%; border-collapse: collapse; font-size: 0.88rem; }}
    th, td {{ text-align: left; padding: 0.45rem 0.5rem; border-bottom: 1px solid var(--border); vertical-align: top; }}
    th {{ color: var(--muted); font-weight: 500; font-size: 0.75rem; text-transform: uppercase; letter-spacing: 0.03em; }}
    tr.match-row {{ cursor: pointer; }}
    tr.match-row:hover, tr.match-row.active {{ background: #1c2430; }}
    .mono {{ font-family: ui-monospace, "Cascadia Code", Consolas, monospace; font-size: 0.8rem; }}
    .muted {{ color: var(--muted); }}
    .filters {{
      display: flex; flex-wrap: wrap; gap: 0.5rem; margin-bottom: 0.75rem; align-items: center;
    }}
    .filters input, .filters select {{
      background: #0f141b; color: var(--text); border: 1px solid var(--border);
      border-radius: 6px; padding: 0.35rem 0.55rem; font: inherit;
    }}
    .filters input {{ min-width: 180px; flex: 1; }}
    .layout-split {{
      display: grid; grid-template-columns: minmax(0, 1.3fr) minmax(280px, 0.9fr); gap: 0.75rem;
    }}
    @media (max-width: 960px) {{ .layout-split {{ grid-template-columns: 1fr; }} }}
    .detail {{
      background: #0f141b; border: 1px solid var(--border); border-radius: 8px;
      padding: 0.75rem; min-height: 280px; max-height: 520px; overflow: auto;
    }}
    .detail pre {{
      white-space: pre-wrap; word-break: break-word; margin: 0.5rem 0 0;
      font-family: ui-monospace, "Cascadia Code", Consolas, monospace; font-size: 0.75rem;
      color: #c9d1d9;
    }}
    .tag {{
      display: inline-block; padding: 0.1rem 0.4rem; border-radius: 4px; font-size: 0.75rem;
      border: 1px solid var(--border);
    }}
    .tag.win {{ color: var(--good); border-color: #238636; }}
    .tag.loss {{ color: var(--bad); border-color: #da3633; }}
    .tag.draw, .tag.incomplete, .tag.unknown {{ color: var(--warn); border-color: #9e6a03; }}
    .empty {{ color: var(--muted); font-size: 0.9rem; padding: 1rem 0; }}
  </style>
</head>
<body>
  <header>
    <h1>Match report site</h1>
    {demo_pill}
    {missing_pill}
    <span class="meta">generated {html.escape(str(payload.get('generated_at') or ''))}</span>
    <span class="meta mono">{html.escape(str(payload.get('reports_dir') or ''))}</span>
  </header>
  <main>
    <section class="cards" id="summary-cards">
      <div class="card"><div class="label">Games</div><div class="value">{summary.get('total_games', 0)}</div></div>
      <div class="card"><div class="label">Win rate</div><div class="value">{_fmt_pct(summary.get('win_rate'))}</div></div>
      <div class="card"><div class="label">Avg duration</div><div class="value">{_fmt_num(summary.get('avg_duration_minutes'), 2)} min</div></div>
      <div class="card"><div class="label">Avg bridge APM</div><div class="value">{_fmt_num(summary.get('avg_bridge_apm'), 1)}</div></div>
      <div class="card"><div class="label">Avg dedup</div><div class="value">{_fmt_num(summary.get('avg_dedup_ratio_pct'), 2)}%</div></div>
    </section>

    <section class="panel">
      <h2>Trends</h2>
      <div class="charts">
        <div class="chart-box"><h3>Result timeline</h3><canvas id="chart-results" width="480" height="160"></canvas></div>
        <div class="chart-box"><h3>Bridge APM</h3><canvas id="chart-apm" width="480" height="160"></canvas></div>
        <div class="chart-box"><h3>Dedup / rate-limit %</h3><canvas id="chart-drops" width="480" height="160"></canvas></div>
      </div>
    </section>

    <section class="panel">
      <h2>Bots by revision</h2>
      <table>
        <thead><tr>
          <th>Bot</th><th>Revision</th><th>Games</th><th>W-L</th><th>Win%</th><th>Avg APM</th><th>Avg min</th><th>Avg dedup</th>
        </tr></thead>
        <tbody>
          {''.join(bot_rows)}
        </tbody>
      </table>
    </section>

    <section class="panel">
      <h2>Series</h2>
      <table>
        <thead><tr>
          <th>Series</th><th>Bot</th><th>Opponent</th><th>Record</th><th>Win%</th><th>Avg APM</th><th>Avg min</th><th>Avg dedup</th>
        </tr></thead>
        <tbody>
          {''.join(series_rows)}
        </tbody>
      </table>
    </section>

    <section class="panel">
      <h2>Replay analyses</h2>
      <table>
        <thead><tr>
          <th>File</th><th>Map</th><th>Replay APM</th><th>Bridge APM</th><th>Ratio</th>
        </tr></thead>
        <tbody>
          {''.join(replay_rows)}
        </tbody>
      </table>
    </section>

    <section class="panel">
      <h2>Matches</h2>
      <div class="filters">
        <input id="filter-search" type="search" placeholder="Search bot, map, revision, notes…" />
        <select id="filter-bot"><option value="">All bots</option></select>
        <select id="filter-result">
          <option value="">All results</option>
          <option value="win">win</option>
          <option value="loss">loss</option>
          <option value="draw">draw</option>
          <option value="incomplete">incomplete</option>
          <option value="unknown">unknown</option>
        </select>
        <span class="meta" id="filter-count"></span>
      </div>
      <div class="layout-split">
        <div style="overflow:auto; max-height:520px;">
          <table>
            <thead><tr>
              <th>#</th><th>When</th><th>Bot</th><th>Result</th><th>Min</th><th>APM</th><th>Dedup%</th><th>Revision</th>
            </tr></thead>
            <tbody id="match-tbody"></tbody>
          </table>
        </div>
        <div class="detail" id="match-detail">
          <div class="empty">Select a match to view drilldown.</div>
        </div>
      </div>
    </section>
  </main>
  <script id="report-data" type="application/json">{data_json}</script>
  <script>
  (function () {{
    const payload = JSON.parse(document.getElementById('report-data').textContent);
    const matches = payload.matches || [];
    const tbody = document.getElementById('match-tbody');
    const detail = document.getElementById('match-detail');
    const searchEl = document.getElementById('filter-search');
    const botEl = document.getElementById('filter-bot');
    const resultEl = document.getElementById('filter-result');
    const countEl = document.getElementById('filter-count');
    let activeId = null;

    const bots = Array.from(new Set(matches.map(m => m.bot_name || 'unknown'))).sort();
    for (const bot of bots) {{
      const opt = document.createElement('option');
      opt.value = bot;
      opt.textContent = bot;
      botEl.appendChild(opt);
    }}

    function resultClass(result) {{
      return 'tag ' + (result || 'unknown');
    }}

    function filtered() {{
      const q = (searchEl.value || '').trim().toLowerCase();
      const bot = botEl.value;
      const result = resultEl.value;
      return matches.filter(m => {{
        if (bot && (m.bot_name || '') !== bot) return false;
        if (result && (m.result || '') !== result) return false;
        if (!q) return true;
        const hay = [
          m.bot_name, m.bot_type, m.result, m.revision, m.map, m.opponent,
          m.notes, m.report_file, m.timestamp
        ].join(' ').toLowerCase();
        return hay.includes(q);
      }});
    }}

    function renderDetail(match) {{
      if (!match) {{
        detail.innerHTML = '<div class="empty">Select a match to view drilldown.</div>';
        return;
      }}
      const ops = (match.top_opcodes || []).map((o, i) =>
        '<tr><td>' + (i + 1) + '</td><td>' + escapeHtml(o.name || '') +
        '</td><td>' + (o.count || 0) + '</td></tr>'
      ).join('') || '<tr><td colspan="3" class="muted">No opcode data</td></tr>';
      const md = match.markdown
        ? '<pre>' + escapeHtml(match.markdown) + '</pre>'
        : '<div class="empty">No match_*.md attached.</div>';
      detail.innerHTML =
        '<div><strong>' + escapeHtml(match.bot_name || 'unknown') + '</strong> ' +
        '<span class="' + resultClass(match.result) + '">' + escapeHtml(match.result || '') + '</span></div>' +
        '<div class="meta" style="margin-top:0.35rem">' +
        escapeHtml(match.timestamp || '') + ' · ' +
        escapeHtml(match.map || '—') + ' vs ' + escapeHtml(match.opponent || '—') +
        '</div>' +
        '<div class="meta mono" style="margin-top:0.25rem">' +
        escapeHtml(match.report_file || '(no report file)') + ' · ' +
        escapeHtml(match.revision || 'no revision') +
        '</div>' +
        '<table style="margin-top:0.75rem"><thead><tr><th>#</th><th>Opcode</th><th>Count</th></tr></thead><tbody>' +
        ops + '</tbody></table>' + md;
    }}

    function escapeHtml(s) {{
      return String(s).replace(/[&<>"']/g, c => ({{
        '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;'
      }})[c]);
    }}

    function renderTable() {{
      const rows = filtered();
      countEl.textContent = rows.length + ' / ' + matches.length + ' shown';
      tbody.innerHTML = '';
      if (!rows.length) {{
        tbody.innerHTML = '<tr><td colspan="8" class="muted">No matches match filters</td></tr>';
        return;
      }}
      for (const m of rows.slice().reverse()) {{
        const tr = document.createElement('tr');
        tr.className = 'match-row' + (m.id === activeId ? ' active' : '');
        tr.dataset.id = m.id;
        tr.innerHTML =
          '<td>' + (m.index || '') + '</td>' +
          '<td class="mono">' + escapeHtml(m.timestamp || '') + '</td>' +
          '<td>' + escapeHtml(m.bot_name || '') + '</td>' +
          '<td><span class="' + resultClass(m.result) + '">' + escapeHtml(m.result || '') + '</span></td>' +
          '<td>' + Number(m.duration_minutes || 0).toFixed(2) + '</td>' +
          '<td>' + Number(m.bridge_apm_est || 0).toFixed(1) + '</td>' +
          '<td>' + Number(m.dedup_ratio_pct || 0).toFixed(2) + '</td>' +
          '<td class="mono">' + escapeHtml(m.revision || '') + '</td>';
        tr.addEventListener('click', () => {{
          activeId = m.id;
          renderTable();
          renderDetail(m);
        }});
        tbody.appendChild(tr);
      }}
    }}

    function drawLine(canvas, points, color, yLabel) {{
      const ctx = canvas.getContext('2d');
      const dpr = window.devicePixelRatio || 1;
      const cssW = canvas.clientWidth || 480;
      const cssH = canvas.clientHeight || 160;
      canvas.width = Math.floor(cssW * dpr);
      canvas.height = Math.floor(cssH * dpr);
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      ctx.clearRect(0, 0, cssW, cssH);
      const pad = {{ l: 36, r: 10, t: 12, b: 22 }};
      const w = cssW - pad.l - pad.r;
      const h = cssH - pad.t - pad.b;
      ctx.strokeStyle = '#21262d';
      ctx.lineWidth = 1;
      for (let i = 0; i <= 4; i++) {{
        const y = pad.t + (h * i) / 4;
        ctx.beginPath(); ctx.moveTo(pad.l, y); ctx.lineTo(pad.l + w, y); ctx.stroke();
      }}
      if (!points.length) {{
        ctx.fillStyle = '#8b949e';
        ctx.font = '12px sans-serif';
        ctx.fillText('No data', pad.l + 8, pad.t + 20);
        return;
      }}
      const ys = points.map(p => p.y);
      let minY = Math.min(...ys);
      let maxY = Math.max(...ys);
      if (minY === maxY) {{ minY -= 1; maxY += 1; }}
      const xAt = i => pad.l + (points.length === 1 ? w / 2 : (w * i) / (points.length - 1));
      const yAt = v => pad.t + h - ((v - minY) / (maxY - minY)) * h;
      ctx.strokeStyle = color;
      ctx.lineWidth = 2;
      ctx.beginPath();
      points.forEach((p, i) => {{
        const x = xAt(i), y = yAt(p.y);
        if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
      }});
      ctx.stroke();
      ctx.fillStyle = color;
      points.forEach((p, i) => {{
        ctx.beginPath();
        ctx.arc(xAt(i), yAt(p.y), 2.5, 0, Math.PI * 2);
        ctx.fill();
      }});
      ctx.fillStyle = '#8b949e';
      ctx.font = '10px sans-serif';
      ctx.fillText(String(maxY.toFixed ? maxY.toFixed(0) : maxY), 4, pad.t + 8);
      ctx.fillText(String(minY.toFixed ? minY.toFixed(0) : minY), 4, pad.t + h);
      if (yLabel) ctx.fillText(yLabel, pad.l, cssH - 6);
    }}

    function drawResults(canvas, items) {{
      const ctx = canvas.getContext('2d');
      const dpr = window.devicePixelRatio || 1;
      const cssW = canvas.clientWidth || 480;
      const cssH = canvas.clientHeight || 160;
      canvas.width = Math.floor(cssW * dpr);
      canvas.height = Math.floor(cssH * dpr);
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      ctx.clearRect(0, 0, cssW, cssH);
      const pad = {{ l: 10, r: 10, t: 16, b: 24 }};
      const w = cssW - pad.l - pad.r;
      const h = cssH - pad.t - pad.b;
      if (!items.length) {{
        ctx.fillStyle = '#8b949e';
        ctx.font = '12px sans-serif';
        ctx.fillText('No data', pad.l + 8, pad.t + 20);
        return;
      }}
      const colors = {{ win: '#3fb950', loss: '#f85149', draw: '#d29922', incomplete: '#8b949e', unknown: '#8b949e' }};
      const barW = Math.max(4, w / items.length - 2);
      items.forEach((item, i) => {{
        const x = pad.l + (w * i) / items.length + 1;
        const color = colors[item.result] || colors.unknown;
        ctx.fillStyle = color;
        const mid = pad.t + h / 2;
        if (item.result === 'win') {{
          ctx.fillRect(x, pad.t + 8, barW, h / 2 - 8);
        }} else if (item.result === 'loss') {{
          ctx.fillRect(x, mid, barW, h / 2 - 8);
        }} else {{
          ctx.fillRect(x, mid - 8, barW, 16);
        }}
      }});
      ctx.fillStyle = '#8b949e';
      ctx.font = '10px sans-serif';
      ctx.fillText('win ↑ / loss ↓', pad.l, cssH - 6);
    }}

    function drawCharts() {{
      drawResults(document.getElementById('chart-results'), payload.charts.results || []);
      drawLine(
        document.getElementById('chart-apm'),
        (payload.charts.apm || []).map(p => ({{ y: Number(p.value) || 0 }})),
        '#58a6ff',
        'APM'
      );
      const drops = payload.charts.dedup || [];
      // Overlay: draw dedup then rate-limit on same canvas via two passes (second redraws axes — keep simple: two series manually).
      const canvas = document.getElementById('chart-drops');
      const ctx = canvas.getContext('2d');
      const dpr = window.devicePixelRatio || 1;
      const cssW = canvas.clientWidth || 480;
      const cssH = canvas.clientHeight || 160;
      canvas.width = Math.floor(cssW * dpr);
      canvas.height = Math.floor(cssH * dpr);
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      ctx.clearRect(0, 0, cssW, cssH);
      const pad = {{ l: 36, r: 10, t: 12, b: 22 }};
      const w = cssW - pad.l - pad.r;
      const h = cssH - pad.t - pad.b;
      ctx.strokeStyle = '#21262d';
      for (let i = 0; i <= 4; i++) {{
        const y = pad.t + (h * i) / 4;
        ctx.beginPath(); ctx.moveTo(pad.l, y); ctx.lineTo(pad.l + w, y); ctx.stroke();
      }}
      if (!drops.length) {{
        ctx.fillStyle = '#8b949e';
        ctx.font = '12px sans-serif';
        ctx.fillText('No data', pad.l + 8, pad.t + 20);
        return;
      }}
      const vals = drops.flatMap(d => [Number(d.dedup) || 0, Number(d.rate_limit) || 0]);
      let minY = Math.min(...vals), maxY = Math.max(...vals);
      if (minY === maxY) {{ minY = 0; maxY = minY + 1; }}
      const xAt = i => pad.l + (drops.length === 1 ? w / 2 : (w * i) / (drops.length - 1));
      const yAt = v => pad.t + h - ((v - minY) / (maxY - minY)) * h;
      function strokeSeries(key, color) {{
        ctx.strokeStyle = color;
        ctx.lineWidth = 2;
        ctx.beginPath();
        drops.forEach((d, i) => {{
          const x = xAt(i), y = yAt(Number(d[key]) || 0);
          if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
        }});
        ctx.stroke();
      }}
      strokeSeries('dedup', '#d2a8ff');
      strokeSeries('rate_limit', '#ffa657');
      ctx.fillStyle = '#8b949e';
      ctx.font = '10px sans-serif';
      ctx.fillText('dedup', pad.l, cssH - 6);
      ctx.fillStyle = '#d2a8ff'; ctx.fillText('●', pad.l + 40, cssH - 6);
      ctx.fillStyle = '#ffa657'; ctx.fillText('● rate', pad.l + 55, cssH - 6);
      ctx.fillStyle = '#8b949e';
      ctx.fillText(maxY.toFixed(1), 4, pad.t + 8);
      ctx.fillText(minY.toFixed(1), 4, pad.t + h);
    }}

    searchEl.addEventListener('input', renderTable);
    botEl.addEventListener('change', renderTable);
    resultEl.addEventListener('change', renderTable);
    window.addEventListener('resize', drawCharts);
    renderTable();
    drawCharts();
    if (matches.length) {{
      activeId = matches[matches.length - 1].id;
      renderTable();
      renderDetail(matches[matches.length - 1]);
    }}
  }})();
  </script>
</body>
</html>
"""


def resolve_reports_dir(path: str | Path, repo_root: Path | None = None) -> Path:
    p = Path(path)
    if p.is_absolute():
        return p
    if repo_root is None:
        # tools/report-site/ → repo root
        repo_root = Path(__file__).resolve().parents[2]
    return (repo_root / p).resolve()


def write_report(payload: dict[str, Any], output: Path) -> Path:
    output = output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    html_text = render_html(payload)
    output.write_text(html_text, encoding="utf-8")
    return output


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Build a self-contained dark HTML match report from reports/."
    )
    parser.add_argument(
        "--reports-dir",
        default="reports",
        help="Directory with history.csv / match_*.md / series_*.json (default: reports)",
    )
    parser.add_argument(
        "--output",
        default="reports/index.html",
        help="Output HTML path (default: reports/index.html)",
    )
    parser.add_argument(
        "--demo",
        action="store_true",
        help="Generate a synthetic 15-game report (ignores reports-dir contents)",
    )
    parser.add_argument(
        "--repo-root",
        default="",
        help="Repo root for resolving relative paths (default: parent of tools/)",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_arg_parser().parse_args(argv)
    repo_root = Path(args.repo_root).resolve() if args.repo_root else Path(__file__).resolve().parents[2]
    reports_dir = resolve_reports_dir(args.reports_dir, repo_root)
    output = Path(args.output)
    if not output.is_absolute():
        output = (repo_root / output).resolve()

    if args.demo:
        payload = demo_dataset()
    else:
        if not reports_dir.is_dir():
            print(f"reports-dir not found: {reports_dir}", file=sys.stderr)
            print("Hint: pass --demo to generate a sample report.", file=sys.stderr)
            return 2
        payload = collect_reports(reports_dir)

    path = write_report(payload, output)
    print(f"Wrote {path}")
    print(
        "games={total} win_rate={wr:.1%} demo={demo}".format(
            total=payload["summary"]["total_games"],
            wr=payload["summary"]["win_rate"],
            demo=payload["demo"],
        )
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
