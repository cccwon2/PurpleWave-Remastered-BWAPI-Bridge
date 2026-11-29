# Bridge live dashboard

Local stdlib Python UI for live bridge APM, opcode mix, dedup/rate-limit drop rates, recent match history, operator **alerts**, **bridge.ini** config, a live **event feed**, optional **latency_ms** percentiles, and (when present) a **Replay vs bridge** card fed by `reports/replay_*.json` from `tools/replay-analyzer/`.

Default URL: **http://127.0.0.1:8765**

## Quick start

```powershell
# Demo (no bridge.log required)
pwsh -NoProfile -File tools/dashboard/Start-Dashboard.ps1 -Demo

# Live — auto-finds native/build-win32/Release/bridge.log + reports/history.csv
pwsh -NoProfile -File tools/dashboard/Start-Dashboard.ps1
```

Or:

```powershell
python tools/dashboard/server.py --demo
python tools/dashboard/server.py --log path\to\bridge.log --history path\to\reports\history.csv
python tools/dashboard/server.py --config path\to\bridge.ini
python tools/dashboard/server.py --replay-report path\to\reports\replay_match.json
```

## API

| Path | Meaning |
|---|---|
| `GET /` | Dark SPA (`index.html`) |
| `GET /api/health` | `{ ok, demo }` |
| `GET /api/snapshot` | JSON for charts / history / alerts / events / latency / optional `replay` |
| `GET /api/config` | Tunables (API field names) from `bridge.ini` `[pluto]` |
| `POST /api/config` | Partial JSON update → write ini (or in-memory in `--demo`) |

UI polls `/api/snapshot` every 2 seconds.

### Alerts (snapshot.alerts)

| id | When |
|---|---|
| `apm_high` | current APM > 5000 |
| `frame_stall` | `max_frame` stuck > 10s wall clock |
| `prod_stall` | after minute 5, last 2 min have zero Train/TrainFighter/Build (0x1f/0x27/0x0c) |

### Config field mapping

| API / UI | `bridge.ini` `[pluto]` |
|---|---|
| `hot_command_rate_limit_frames` | `hot_rate_limit_frames` |
| `dedup_window_frames` | `dedup_window_frames` |
| `log_verbose` | `log_verbosity` (0–2) |
| `pause_bot_commands` | `pause_bot_commands` (0/1) |

Default config path: `native/build-win32/Release/bridge.ini` (`--config` / `-Config`). `--demo` keeps config in memory only.

## `reports/history.csv`

```csv
timestamp,map,opponent,result,frames,packets_submitted,revision,notes
2026-11-28T18:01:00,Fighting Spirit,Zerg,win,14500,82000,jbwapi_server_v2_rc6_apm_rate_limit,
```

`result` ∈ `win` | `loss` | `draw` | `unknown`. Win-rate uses wins/(wins+losses).

## Tests

```powershell
python tools/dashboard/test_dashboard.py
```

## Replay vs bridge

Generate a report with `tools/replay-analyzer/` first; the dashboard only reads the JSON (no `.rep` required at serve time). Demo mode embeds a synthetic replay card.

## Scope

This module is self-contained under `tools/dashboard/` (replay tab only for analyzer integration). It does not modify `native/`, root `README.md`, or `scripts/Start-*.ps1`.
