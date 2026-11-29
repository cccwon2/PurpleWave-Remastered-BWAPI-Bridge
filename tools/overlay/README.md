# Bridge HUD overlay

Compact always-on-top corner HUD for live bridge APM, game clock, dedup / rate-limit ratios, and LIVE / STALL / IDLE status. Stdlib Python (`tkinter`) only — no third-party packages.

## Quick start

```powershell
# Demo (no bridge.log / dashboard required)
pwsh -NoProfile -File tools/overlay/Start-Overlay.ps1 -Demo

# Poll local dashboard snapshot API (default)
pwsh -NoProfile -File tools/overlay/Start-Overlay.ps1

# Tail bridge.log directly
pwsh -NoProfile -File tools/overlay/Start-Overlay.ps1 -LogPath .\native\build-win32\Release\bridge.log -Corner TopLeft

# Custom opacity / API
pwsh -NoProfile -File tools/overlay/Start-Overlay.ps1 -ApiUrl http://127.0.0.1:8765/api/snapshot -Opacity 0.7 -Corner BottomRight
```

Or:

```powershell
python tools/overlay/hud_overlay.py --demo
python tools/overlay/hud_overlay.py --api http://127.0.0.1:8765/api/snapshot
python tools/overlay/hud_overlay.py --log path\to\bridge.log --corner TopLeft --opacity 0.82
```

## Controls

| Action | How |
|---|---|
| Move | Left-drag anywhere on the HUD |
| Opacity / reset / quit | Right-click menu |
| Always on top | Enabled by default (borderless) |

## Display

- Game time `MM:SS` + current frame
- Bridge APM + mini sparkline
- Dedup % and rate-limit %
- Connection badge: **LIVE** / **STALL** / **IDLE**
- Red alert highlight on APM spike (`> 5000`) or frame stall (no frame advance for > 10s wall-clock)

## Data sources

| Mode | Flag | Notes |
|---|---|---|
| API | `--api` (default) | Expects dashboard `GET /api/snapshot` JSON (`max_frame`, `apm`, `drops`) |
| Log | `--log PATH` | Tails/parses `jbwapi_unit_commands_result` lines from `bridge.log` |
| Demo | `--demo` | Simulated advancing metrics |

Parse / alert logic lives in `overlay_state.py` (no GUI imports) so CI can test headlessly.

## Tests

```powershell
python tools/overlay/test_overlay.py
```

## Scope

Self-contained under `tools/overlay/`. Does not modify `native/`, root `README.md`, or `scripts/Start-*.ps1`.
