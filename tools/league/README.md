# League benchmark engine

Offline round-robin league runner for Remaster bots. Stdlib Python + PowerShell
launcher under `tools/league/` only.

| Path | Role |
|---|---|
| `config.json` | Bots, maps, games/pairing, ELO, baseline, REGRESSION thresholds |
| `league_engine.py` | Schedule, ELO, aggregates, REGRESSION, demo → json/csv/html |
| `Run-League.ps1` | `-Demo` / `-WhatIf` or live `Start-RemasterBot -SingleMatch` |
| `test_league.py` | Offline `unittest` (no SCR) |

## Defaults

| Setting | Value |
|---|---|
| ELO initial | **1500** |
| ELO K | **32** |
| Games per pairing | **20** (config / demo) |
| Demo size | **4 bots × 20** games/pairing (120 matches) |
| REGRESSION winrate | baseline − **15** percentage points |
| REGRESSION APM | current ≥ **2×** baseline avg APM |

## Quick start

```powershell
cd <BRIDGE_REPO>

# Demo — 4 bots × 20 games/pairing → reports/league/{json,csv,html}
pwsh -NoProfile -File tools/league/Run-League.ps1 -Demo

# Schedule only (no launcher, no reports)
pwsh -NoProfile -File tools/league/Run-League.ps1 -WhatIf

# Live operator host: round-robin from config.json via Start-RemasterBot -SingleMatch
pwsh -NoProfile -File tools/league/Run-League.ps1 -Force
```

Or:

```powershell
python tools/league/league_engine.py --demo --output-dir reports/league
python tools/league/league_engine.py --config tools/league/config.json --what-if
```

## Outputs (`--output-dir`, default `reports/league`)

| File | Contents |
|---|---|
| `league.json` | Full report (standings, matches, regressions, schedule meta) |
| `league.csv` | Standings table (rank, elo, W-L-D, winrate, avgApm, flags) |
| `league.html` | Dark single-file standings + REGRESSION list |
| `schedule.json` | Emitted by live / `--emit-schedule` |
| `results.jsonl` | Per-match rows from live `Run-League.ps1` |

## Live path notes

Each schedule row launches the **home** bot with
`scripts/Start-RemasterBot.ps1 -SingleMatch`. The away bot is operator
lobby-side (same pattern as series vs computer). Cloud agents should use
`-Demo` / `-WhatIf` only.

Stub the launcher in tests with `-TestStartBotScript`.

## Tests

```powershell
python tools/league/test_league.py
```

Covers config load, round-robin counts, ELO K=32, aggregates, REGRESSION
(-15pp / 2× APM), and `--demo` artifact generation.

## Scope

`tools/league/` only. Does not modify `native/`, `scripts/`, or other `tools/*`.
