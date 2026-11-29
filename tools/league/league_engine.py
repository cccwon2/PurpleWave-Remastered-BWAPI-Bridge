#!/usr/bin/env python3
"""Offline league benchmark engine (stdlib only).

Round-robin schedule from config.json, ELO (1500 / K=32), per-bot aggregates,
REGRESSION flags (winrate -15pp or APM 2x vs baseline), and --demo output
(json / csv / html).
"""

from __future__ import annotations

import argparse
import csv
import html
import json
import math
import random
import sys
from dataclasses import asdict, dataclass, field
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Iterable, Sequence

DEFAULT_ELO = 1500.0
DEFAULT_K = 32.0
DEFAULT_WINRATE_DROP_PP = 15.0
DEFAULT_APM_MULTIPLIER = 2.0
DEMO_BOT_COUNT = 4
DEMO_GAMES_PER_PAIRING = 20


@dataclass
class BotConfig:
    id: str
    name: str
    race: str = "Unknown"
    botType: str = "NativeExe"
    path: str = ""
    javaArgs: list[str] = field(default_factory=list)
    exeArgs: list[str] = field(default_factory=list)


@dataclass
class LeagueConfig:
    bots: list[BotConfig]
    maps: list[str]
    games_per_pairing: int = 1
    elo_initial: float = DEFAULT_ELO
    elo_k: float = DEFAULT_K
    winrate_drop_pp: float = DEFAULT_WINRATE_DROP_PP
    apm_multiplier: float = DEFAULT_APM_MULTIPLIER
    baseline: dict[str, dict[str, float]] = field(default_factory=dict)
    schema_version: int = 1


@dataclass
class MatchSpec:
    match_index: int
    pairing_index: int
    game_in_pairing: int
    bot_a: str
    bot_b: str
    map_name: str


@dataclass
class MatchResult:
    match_index: int
    pairing_index: int
    game_in_pairing: int
    bot_a: str
    bot_b: str
    map_name: str
    winner: str  # bot id, or "draw"
    score_a: float  # 1.0 / 0.5 / 0.0
    duration_frames: int
    apm_a: float
    apm_b: float
    status: str = "completed"  # completed | skipped | timeout | crash


def utc_now_iso() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _as_float(value: Any, default: float) -> float:
    try:
        return float(value)
    except (TypeError, ValueError):
        return default


def _as_int(value: Any, default: int) -> int:
    try:
        return int(value)
    except (TypeError, ValueError):
        return default


def load_config(path: Path | str) -> LeagueConfig:
    raw = json.loads(Path(path).read_text(encoding="utf-8"))
    bots_raw = raw.get("bots") or []
    bots: list[BotConfig] = []
    for entry in bots_raw:
        if not isinstance(entry, dict):
            continue
        bot_id = str(entry.get("id") or entry.get("name") or "").strip()
        if not bot_id:
            continue
        bots.append(
            BotConfig(
                id=bot_id,
                name=str(entry.get("name") or bot_id),
                race=str(entry.get("race") or "Unknown"),
                botType=str(entry.get("botType") or "NativeExe"),
                path=str(entry.get("path") or ""),
                javaArgs=[str(x) for x in (entry.get("javaArgs") or [])],
                exeArgs=[str(x) for x in (entry.get("exeArgs") or [])],
            )
        )
    elo = raw.get("elo") or {}
    regression = raw.get("regression") or {}
    baseline_raw = raw.get("baseline") or {}
    baseline: dict[str, dict[str, float]] = {}
    for key, val in baseline_raw.items():
        if isinstance(val, dict):
            baseline[str(key)] = {
                "winrate": _as_float(val.get("winrate"), 0.5),
                "avgApm": _as_float(val.get("avgApm", val.get("avg_apm")), 1000.0),
            }
    maps = [str(m) for m in (raw.get("maps") or ["(2)Benzene"])]
    if not maps:
        maps = ["(2)Benzene"]
    return LeagueConfig(
        bots=bots,
        maps=maps,
        games_per_pairing=max(1, _as_int(raw.get("gamesPerPairing"), 1)),
        elo_initial=_as_float(elo.get("initial"), DEFAULT_ELO),
        elo_k=_as_float(elo.get("k"), DEFAULT_K),
        winrate_drop_pp=_as_float(
            regression.get("winrateDropPp", regression.get("winrate_drop_pp")),
            DEFAULT_WINRATE_DROP_PP,
        ),
        apm_multiplier=_as_float(
            regression.get("apmMultiplier", regression.get("apm_multiplier")),
            DEFAULT_APM_MULTIPLIER,
        ),
        baseline=baseline,
        schema_version=_as_int(raw.get("schemaVersion"), 1),
    )


def demo_config() -> LeagueConfig:
    """Built-in 4-bot / 20-games-per-pairing demo config."""
    bots = [
        BotConfig("purplewave", "PurpleWave", "Protoss", "JavaJar"),
        BotConfig("krasi0", "krasi0", "Terran", "NativeExe"),
        BotConfig("monster", "Monster", "Zerg", "NativeExe"),
        BotConfig("simplicity", "Simplicity", "Protoss", "NativeExe"),
    ]
    assert len(bots) == DEMO_BOT_COUNT
    return LeagueConfig(
        bots=bots,
        maps=[
            "(2)Benzene",
            "(2)Destination",
            "(2)Heartbreak Ridge",
            "(4)Fighting Spirit",
        ],
        games_per_pairing=DEMO_GAMES_PER_PAIRING,
        elo_initial=DEFAULT_ELO,
        elo_k=DEFAULT_K,
        winrate_drop_pp=DEFAULT_WINRATE_DROP_PP,
        apm_multiplier=DEFAULT_APM_MULTIPLIER,
        baseline={
            "purplewave": {"winrate": 0.55, "avgApm": 1200},
            "krasi0": {"winrate": 0.50, "avgApm": 900},
            "monster": {"winrate": 0.48, "avgApm": 1100},
            "simplicity": {"winrate": 0.45, "avgApm": 800},
        },
    )


def round_robin_schedule(
    bots: Sequence[BotConfig],
    games_per_pairing: int,
    maps: Sequence[str],
) -> list[MatchSpec]:
    """Generate A-vs-B pairings (unordered) with games_per_pairing each."""
    if len(bots) < 2:
        raise ValueError("Need at least 2 bots for a round-robin league")
    if games_per_pairing < 1:
        raise ValueError("games_per_pairing must be >= 1")
    if not maps:
        raise ValueError("Need at least one map")

    schedule: list[MatchSpec] = []
    match_index = 0
    pairing_index = 0
    ids = [b.id for b in bots]
    for i in range(len(ids)):
        for j in range(i + 1, len(ids)):
            for g in range(games_per_pairing):
                # Alternate home/away so each side gets equal starts.
                if g % 2 == 0:
                    a, b = ids[i], ids[j]
                else:
                    a, b = ids[j], ids[i]
                schedule.append(
                    MatchSpec(
                        match_index=match_index,
                        pairing_index=pairing_index,
                        game_in_pairing=g,
                        bot_a=a,
                        bot_b=b,
                        map_name=maps[(match_index) % len(maps)],
                    )
                )
                match_index += 1
            pairing_index += 1
    return schedule


def expected_score(rating_a: float, rating_b: float) -> float:
    """Standard ELO expected score for A."""
    return 1.0 / (1.0 + math.pow(10.0, (rating_b - rating_a) / 400.0))


def update_elo(
    rating_a: float,
    rating_b: float,
    score_a: float,
    k: float = DEFAULT_K,
) -> tuple[float, float]:
    """Return (new_a, new_b) after one game. score_a in {0, 0.5, 1}."""
    ea = expected_score(rating_a, rating_b)
    eb = 1.0 - ea
    new_a = rating_a + k * (score_a - ea)
    new_b = rating_b + k * ((1.0 - score_a) - eb)
    return new_a, new_b


def initial_ratings(bots: Sequence[BotConfig], initial: float) -> dict[str, float]:
    return {b.id: float(initial) for b in bots}


def apply_elo(
    ratings: dict[str, float],
    results: Iterable[MatchResult],
    k: float,
) -> dict[str, float]:
    """Mutate a copy of ratings in match order; return final ratings."""
    out = dict(ratings)
    for r in results:
        if r.status != "completed":
            continue
        if r.bot_a not in out or r.bot_b not in out:
            continue
        ra, rb = out[r.bot_a], out[r.bot_b]
        out[r.bot_a], out[r.bot_b] = update_elo(ra, rb, r.score_a, k=k)
    return out


def simulate_demo_results(
    schedule: Sequence[MatchSpec],
    bots: Sequence[BotConfig],
    *,
    seed: int = 42,
) -> list[MatchResult]:
    """Deterministic synthetic results for --demo.

    Strength order (strong → weak): purplewave > krasi0 > monster > simplicity.
    Simplicity is tuned to look like an APM-flood + winrate regression vs baseline.
    """
    rng = random.Random(seed)
    strength = {
        "purplewave": 0.72,
        "krasi0": 0.58,
        "monster": 0.50,
        "simplicity": 0.28,
    }
    base_apm = {
        "purplewave": 1250.0,
        "krasi0": 920.0,
        "monster": 1080.0,
        # ~2.2× baseline 800 → triggers APM REGRESSION
        "simplicity": 1760.0,
    }
    known = {b.id for b in bots}
    for b in bots:
        strength.setdefault(b.id, 0.5)
        base_apm.setdefault(b.id, 1000.0)

    results: list[MatchResult] = []
    for spec in schedule:
        if spec.bot_a not in known or spec.bot_b not in known:
            continue
        sa = strength[spec.bot_a]
        sb = strength[spec.bot_b]
        # Logistic win probability from relative strength.
        p_a = 1.0 / (1.0 + math.exp(-(sa - sb) * 6.0))
        roll = rng.random()
        if abs(roll - p_a) < 0.02:
            winner = "draw"
            score_a = 0.5
        elif roll < p_a:
            winner = spec.bot_a
            score_a = 1.0
        else:
            winner = spec.bot_b
            score_a = 0.0
        apm_a = max(50.0, rng.gauss(base_apm[spec.bot_a], 40.0))
        apm_b = max(50.0, rng.gauss(base_apm[spec.bot_b], 40.0))
        frames = int(rng.uniform(8000, 18000))
        results.append(
            MatchResult(
                match_index=spec.match_index,
                pairing_index=spec.pairing_index,
                game_in_pairing=spec.game_in_pairing,
                bot_a=spec.bot_a,
                bot_b=spec.bot_b,
                map_name=spec.map_name,
                winner=winner,
                score_a=score_a,
                duration_frames=frames,
                apm_a=round(apm_a, 1),
                apm_b=round(apm_b, 1),
                status="completed",
            )
        )
    return results


def aggregate_standings(
    bots: Sequence[BotConfig],
    results: Sequence[MatchResult],
    ratings: dict[str, float],
) -> list[dict[str, Any]]:
    stats: dict[str, dict[str, Any]] = {}
    for b in bots:
        stats[b.id] = {
            "id": b.id,
            "name": b.name,
            "race": b.race,
            "botType": b.botType,
            "played": 0,
            "wins": 0,
            "losses": 0,
            "draws": 0,
            "winrate": 0.0,
            "avgApm": 0.0,
            "apmSum": 0.0,
            "apmCount": 0,
            "elo": round(float(ratings.get(b.id, DEFAULT_ELO)), 2),
            "regression": [],
        }

    for r in results:
        if r.status != "completed":
            continue
        for bot_id, score, apm in (
            (r.bot_a, r.score_a, r.apm_a),
            (r.bot_b, 1.0 - r.score_a, r.apm_b),
        ):
            if bot_id not in stats:
                continue
            s = stats[bot_id]
            s["played"] += 1
            if score == 1.0:
                s["wins"] += 1
            elif score == 0.0:
                s["losses"] += 1
            else:
                s["draws"] += 1
            s["apmSum"] += float(apm)
            s["apmCount"] += 1

    standings: list[dict[str, Any]] = []
    for s in stats.values():
        played = int(s["played"])
        decisive = int(s["wins"]) + int(s["losses"])
        s["winrate"] = (
            round(float(s["wins"]) / decisive, 4) if decisive > 0 else 0.0
        )
        s["avgApm"] = (
            round(float(s["apmSum"]) / int(s["apmCount"]), 1)
            if int(s["apmCount"]) > 0
            else 0.0
        )
        del s["apmSum"]
        del s["apmCount"]
        # Keep played for transparency even when unused below.
        _ = played
        standings.append(s)

    standings.sort(key=lambda row: (-float(row["elo"]), -float(row["winrate"]), row["id"]))
    return standings


def detect_regressions(
    standings: Sequence[dict[str, Any]],
    baseline: dict[str, dict[str, float]],
    *,
    winrate_drop_pp: float = DEFAULT_WINRATE_DROP_PP,
    apm_multiplier: float = DEFAULT_APM_MULTIPLIER,
) -> list[dict[str, Any]]:
    """Flag REGRESSION when winrate drops by winrate_drop_pp or APM >= multiplier × baseline."""
    drop_frac = winrate_drop_pp / 100.0
    out: list[dict[str, Any]] = []
    for row in standings:
        bot_id = str(row["id"])
        base = baseline.get(bot_id)
        flags: list[dict[str, Any]] = []
        if base:
            base_wr = _as_float(base.get("winrate"), 0.5)
            base_apm = _as_float(base.get("avgApm", base.get("avg_apm")), 1000.0)
            wr = _as_float(row.get("winrate"), 0.0)
            apm = _as_float(row.get("avgApm"), 0.0)
            if wr <= base_wr - drop_frac:
                flags.append(
                    {
                        "kind": "REGRESSION",
                        "metric": "winrate",
                        "detail": (
                            f"winrate {wr:.1%} is "
                            f"{(base_wr - wr) * 100:.1f}pp below baseline {base_wr:.1%} "
                            f"(threshold {winrate_drop_pp:g}pp)"
                        ),
                        "baseline": base_wr,
                        "current": wr,
                    }
                )
            if base_apm > 0 and apm >= apm_multiplier * base_apm:
                flags.append(
                    {
                        "kind": "REGRESSION",
                        "metric": "apm",
                        "detail": (
                            f"avg APM {apm:.1f} is "
                            f"{apm / base_apm:.2f}× baseline {base_apm:.1f} "
                            f"(threshold {apm_multiplier:g}×)"
                        ),
                        "baseline": base_apm,
                        "current": apm,
                    }
                )
        row["regression"] = flags
        for f in flags:
            out.append({"bot": bot_id, **f})
    return out


def build_report(
    config: LeagueConfig,
    schedule: Sequence[MatchSpec],
    results: Sequence[MatchResult],
    *,
    demo: bool = False,
    mode: str = "demo",
) -> dict[str, Any]:
    ratings = apply_elo(
        initial_ratings(config.bots, config.elo_initial),
        results,
        config.elo_k,
    )
    standings = aggregate_standings(config.bots, results, ratings)
    regressions = detect_regressions(
        standings,
        config.baseline,
        winrate_drop_pp=config.winrate_drop_pp,
        apm_multiplier=config.apm_multiplier,
    )
    pairing_count = len({s.pairing_index for s in schedule})
    return {
        "schemaVersion": 1,
        "generatedAtUtc": utc_now_iso(),
        "demo": demo,
        "mode": mode,
        "elo": {"initial": config.elo_initial, "k": config.elo_k},
        "regressionThresholds": {
            "winrateDropPp": config.winrate_drop_pp,
            "apmMultiplier": config.apm_multiplier,
        },
        "baseline": config.baseline,
        "bots": [asdict(b) for b in config.bots],
        "schedule": {
            "botCount": len(config.bots),
            "pairingCount": pairing_count,
            "gamesPerPairing": config.games_per_pairing,
            "matchCount": len(schedule),
            "maps": list(config.maps),
        },
        "standings": standings,
        "regressions": regressions,
        "matches": [asdict(r) for r in results],
    }


def write_json(report: dict[str, Any], path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


def write_csv(report: dict[str, Any], path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    fields = [
        "rank",
        "id",
        "name",
        "race",
        "botType",
        "elo",
        "played",
        "wins",
        "losses",
        "draws",
        "winrate",
        "avgApm",
        "regression",
    ]
    with path.open("w", encoding="utf-8", newline="") as fh:
        writer = csv.DictWriter(fh, fieldnames=fields)
        writer.writeheader()
        for i, row in enumerate(report.get("standings") or [], start=1):
            flags = row.get("regression") or []
            writer.writerow(
                {
                    "rank": i,
                    "id": row.get("id"),
                    "name": row.get("name"),
                    "race": row.get("race"),
                    "botType": row.get("botType"),
                    "elo": row.get("elo"),
                    "played": row.get("played"),
                    "wins": row.get("wins"),
                    "losses": row.get("losses"),
                    "draws": row.get("draws"),
                    "winrate": row.get("winrate"),
                    "avgApm": row.get("avgApm"),
                    "regression": ";".join(
                        f"{f.get('metric')}:{f.get('kind')}" for f in flags
                    ),
                }
            )


def write_html(report: dict[str, Any], path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    standings = report.get("standings") or []
    regressions = report.get("regressions") or []
    schedule = report.get("schedule") or {}
    rows = []
    for i, row in enumerate(standings, start=1):
        flags = row.get("regression") or []
        flag_html = (
            "<br>".join(
                html.escape(f"{f.get('kind')} ({f.get('metric')})") for f in flags
            )
            if flags
            else "—"
        )
        cls = "reg" if flags else ""
        rows.append(
            "<tr class='{cls}'>"
            "<td>{rank}</td>"
            "<td>{name}</td>"
            "<td>{race}</td>"
            "<td>{elo:.1f}</td>"
            "<td>{w}-{l}-{d}</td>"
            "<td>{wr:.1%}</td>"
            "<td>{apm:.1f}</td>"
            "<td>{flags}</td>"
            "</tr>".format(
                cls=cls,
                rank=i,
                name=html.escape(str(row.get("name") or row.get("id"))),
                race=html.escape(str(row.get("race") or "")),
                elo=float(row.get("elo") or 0),
                w=int(row.get("wins") or 0),
                l=int(row.get("losses") or 0),
                d=int(row.get("draws") or 0),
                wr=float(row.get("winrate") or 0),
                apm=float(row.get("avgApm") or 0),
                flags=flag_html,
            )
        )
    reg_items = []
    for r in regressions:
        reg_items.append(
            "<li><strong>{bot}</strong> — {detail}</li>".format(
                bot=html.escape(str(r.get("bot"))),
                detail=html.escape(str(r.get("detail"))),
            )
        )
    if not reg_items:
        reg_items.append("<li>None</li>")

    title = "League benchmark (demo)" if report.get("demo") else "League benchmark"
    body = f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8"/>
<title>{html.escape(title)}</title>
<style>
  :root {{
    --bg: #12141a;
    --panel: #1b1f29;
    --text: #e8ecf4;
    --muted: #9aa3b5;
    --accent: #6cb6ff;
    --warn: #ff6b6b;
    --line: #2a3142;
  }}
  body {{
    margin: 0; padding: 2rem;
    font-family: "Segoe UI", system-ui, sans-serif;
    background: radial-gradient(1200px 600px at 10% -10%, #243049 0%, var(--bg) 55%);
    color: var(--text);
  }}
  h1 {{ margin: 0 0 0.25rem; font-size: 1.75rem; }}
  .meta {{ color: var(--muted); margin-bottom: 1.5rem; }}
  .panel {{
    background: var(--panel); border: 1px solid var(--line);
    border-radius: 10px; padding: 1rem 1.25rem; margin-bottom: 1.25rem;
  }}
  table {{ width: 100%; border-collapse: collapse; }}
  th, td {{ padding: 0.55rem 0.6rem; border-bottom: 1px solid var(--line); text-align: left; }}
  th {{ color: var(--muted); font-weight: 600; font-size: 0.85rem; }}
  tr.reg td {{ color: var(--warn); }}
  code {{ color: var(--accent); }}
  ul {{ margin: 0.4rem 0 0; padding-left: 1.2rem; }}
</style>
</head>
<body>
  <h1>{html.escape(title)}</h1>
  <div class="meta">
    Generated {html.escape(str(report.get("generatedAtUtc") or ""))} ·
    {int(schedule.get("botCount") or 0)} bots ·
    {int(schedule.get("pairingCount") or 0)} pairings ·
    {int(schedule.get("gamesPerPairing") or 0)} games/pairing ·
    {int(schedule.get("matchCount") or 0)} matches ·
    ELO {html.escape(str((report.get("elo") or {}).get("initial")))}/K={html.escape(str((report.get("elo") or {}).get("k")))}
  </div>
  <div class="panel">
    <h2>Standings</h2>
    <table>
      <thead>
        <tr>
          <th>#</th><th>Bot</th><th>Race</th><th>ELO</th>
          <th>W-L-D</th><th>Winrate</th><th>Avg APM</th><th>Flags</th>
        </tr>
      </thead>
      <tbody>
        {''.join(rows)}
      </tbody>
    </table>
  </div>
  <div class="panel">
    <h2>REGRESSION</h2>
    <ul>
      {''.join(reg_items)}
    </ul>
  </div>
</body>
</html>
"""
    path.write_text(body, encoding="utf-8")


def write_reports(report: dict[str, Any], output_dir: Path) -> dict[str, Path]:
    output_dir.mkdir(parents=True, exist_ok=True)
    paths = {
        "json": output_dir / "league.json",
        "csv": output_dir / "league.csv",
        "html": output_dir / "league.html",
    }
    write_json(report, paths["json"])
    write_csv(report, paths["csv"])
    write_html(report, paths["html"])
    return paths


def format_schedule_preview(schedule: Sequence[MatchSpec], bots: Sequence[BotConfig]) -> str:
    names = {b.id: b.name for b in bots}
    lines = [
        f"Round-robin schedule: {len(schedule)} matches, "
        f"{len({s.pairing_index for s in schedule})} pairings"
    ]
    for spec in schedule[:20]:
        lines.append(
            f"  [{spec.match_index:03d}] pair {spec.pairing_index} "
            f"g{spec.game_in_pairing}: "
            f"{names.get(spec.bot_a, spec.bot_a)} vs {names.get(spec.bot_b, spec.bot_b)} "
            f"@ {spec.map_name}"
        )
    if len(schedule) > 20:
        lines.append(f"  ... ({len(schedule) - 20} more)")
    return "\n".join(lines)


def parse_results_jsonl(path: Path) -> list[MatchResult]:
    """Load MatchResult rows from a JSONL file (live runner output)."""
    results: list[MatchResult] = []
    text = path.read_text(encoding="utf-8")
    for line in text.splitlines():
        line = line.strip()
        if not line:
            continue
        raw = json.loads(line)
        results.append(
            MatchResult(
                match_index=_as_int(raw.get("match_index"), len(results)),
                pairing_index=_as_int(raw.get("pairing_index"), 0),
                game_in_pairing=_as_int(raw.get("game_in_pairing"), 0),
                bot_a=str(raw["bot_a"]),
                bot_b=str(raw["bot_b"]),
                map_name=str(raw.get("map_name") or ""),
                winner=str(raw.get("winner") or "draw"),
                score_a=_as_float(raw.get("score_a"), 0.5),
                duration_frames=_as_int(raw.get("duration_frames"), 0),
                apm_a=_as_float(raw.get("apm_a"), 0.0),
                apm_b=_as_float(raw.get("apm_b"), 0.0),
                status=str(raw.get("status") or "completed"),
            )
        )
    return results


def build_arg_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description="PurpleWave Remaster league benchmark engine (stdlib)."
    )
    p.add_argument(
        "--config",
        default="",
        help="Path to config.json (default: tools/league/config.json next to this file)",
    )
    p.add_argument(
        "--output-dir",
        default="reports/league",
        help="Directory for league.json / league.csv / league.html",
    )
    p.add_argument(
        "--demo",
        action="store_true",
        help=f"Synthetic {DEMO_BOT_COUNT} bots × {DEMO_GAMES_PER_PAIRING} games/pairing",
    )
    p.add_argument(
        "--what-if",
        action="store_true",
        help="Print round-robin schedule only (no results / no reports)",
    )
    p.add_argument(
        "--emit-schedule",
        action="store_true",
        help="Write schedule.json under --output-dir and exit",
    )
    p.add_argument(
        "--results",
        default="",
        help="JSONL of MatchResult rows to aggregate (live runner)",
    )
    p.add_argument(
        "--seed",
        type=int,
        default=42,
        help="RNG seed for --demo (default 42)",
    )
    return p


def main(argv: Sequence[str] | None = None) -> int:
    args = build_arg_parser().parse_args(list(argv) if argv is not None else None)
    here = Path(__file__).resolve().parent
    output_dir = Path(args.output_dir)

    if args.demo:
        config = demo_config()
        mode = "demo"
    else:
        cfg_path = Path(args.config) if args.config else here / "config.json"
        if not cfg_path.is_file():
            print(f"config not found: {cfg_path}", file=sys.stderr)
            print("Hint: pass --demo or --config PATH", file=sys.stderr)
            return 2
        config = load_config(cfg_path)
        mode = "live" if args.results else "config"

    if len(config.bots) < 2:
        print("Need at least 2 bots in config", file=sys.stderr)
        return 2

    schedule = round_robin_schedule(
        config.bots, config.games_per_pairing, config.maps
    )

    if args.what_if:
        print(format_schedule_preview(schedule, config.bots))
        print(
            f"WhatIf: would run {len(schedule)} matches "
            f"({len(config.bots)} bots × {config.games_per_pairing} games/pairing)"
        )
        return 0

    if args.emit_schedule:
        output_dir.mkdir(parents=True, exist_ok=True)
        payload = {
            "generatedAtUtc": utc_now_iso(),
            "gamesPerPairing": config.games_per_pairing,
            "bots": [asdict(b) for b in config.bots],
            "matches": [asdict(s) for s in schedule],
        }
        path = output_dir / "schedule.json"
        path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
        print(f"Wrote {path}")
        return 0

    if args.results:
        results = parse_results_jsonl(Path(args.results))
        mode = "results"
    elif args.demo:
        results = simulate_demo_results(schedule, config.bots, seed=args.seed)
    else:
        print(
            "No --demo / --results: use Run-League.ps1 for live Start-RemasterBot, "
            "or pass --what-if / --emit-schedule.",
            file=sys.stderr,
        )
        return 2

    report = build_report(
        config, schedule, results, demo=bool(args.demo), mode=mode
    )
    paths = write_reports(report, output_dir)
    print(
        f"League done: bots={len(config.bots)} matches={len(results)} "
        f"regressions={len(report.get('regressions') or [])}"
    )
    for kind, path in paths.items():
        print(f"Wrote {kind}: {path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
