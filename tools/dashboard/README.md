# Bridge live dashboard

Local stdlib Python UI for live bridge APM, opcode mix, dedup/rate-limit drop rates, and recent match history.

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
```

## API

| Path | Meaning |
|---|---|
| `GET /` | Dark SPA (`index.html`) |
| `GET /api/snapshot` | JSON for charts / history table |
| `GET /api/health` | `{ ok, demo }` |

UI polls `/api/snapshot` every 2 seconds.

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

## Scope

This module is self-contained under `tools/dashboard/`. It does not modify `native/`, root `README.md`, or `scripts/Start-*.ps1`.
