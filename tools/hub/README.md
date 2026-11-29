# Bridge Hub — Remaster ops control center

One entrypoint for Remaster bridge operator tools. Interactive menu by default; `-Action` for shortcuts. Missing tools are marked **`[미설치]`** and never launched.

**Scope:** `tools/hub/` only. This hub does not start StarCraft itself — it forwards to existing scripts.

## Files

| Path | Role |
|---|---|
| `Bridge-Hub.ps1` | Interactive menu + `-Action` dispatcher |
| `BridgeHub.Tests.ps1` | Offline unit tests (syntax, detection, status, DryRun) |
| `README.md` | This doc |

## Actions

| `-Action` | Target |
|---|---|
| `launch` | `scripts/Start-RemasterBot.ps1` |
| `series` | `scripts/Run-MatchSeries.ps1` |
| `dashboard` | `tools/dashboard/Start-Dashboard.ps1` |
| `overlay` | `tools/overlay/Start-Overlay.ps1` |
| `replay` | `tools/replay-analyzer/` (`Analyze-Replay.ps1`) |
| `report` | `tools/report-site/Build-ReportSite.ps1` |
| `preset` | `tools/bot-presets/Run-Preset.ps1` |
| `doctor` | `tools/diagnostics/Check-Environment.ps1` |
| `status` | Built-in: `StarCraft.exe` / `java.exe` / port `8765` + last 5 `reports/history.csv` rows |

Detection is dynamic against `-RepoRoot` (default: repo root = parent of `tools/`). Installed tools are enabled; others show `[미설치]`.

## Usage

```powershell
cd <BRIDGE_REPO>

# Interactive menu
pwsh -NoProfile -File tools\hub\Bridge-Hub.ps1

# Status (CI / offline safe)
pwsh -NoProfile -File tools\hub\Bridge-Hub.ps1 -Action status -NonInteractive

# Dry-run command assembly (no launch)
pwsh -NoProfile -File tools\hub\Bridge-Hub.ps1 -Action dashboard -DryRun
pwsh -NoProfile -File tools\hub\Bridge-Hub.ps1 -Action launch -DryRun -Force -SingleMatch

# Shortcuts
pwsh -NoProfile -File tools\hub\Bridge-Hub.ps1 -Action doctor -NonInteractive
pwsh -NoProfile -File tools\hub\Bridge-Hub.ps1 -Action preset -DryRun -List
pwsh -NoProfile -File tools\hub\Bridge-Hub.ps1 -Action report -DryRun -Demo -NoOpen
```

### Flags

| Flag | Meaning |
|---|---|
| `-Action <name>` | Skip menu; run one action |
| `-DryRun` / `-WhatIf` | Print assembled `pwsh -File …` (or built-in status note); do not invoke |
| `-NonInteractive` | Require `-Action` (no `Read-Host` menu) |
| `-RepoRoot PATH` | Override repo root (tests / alternate checkout) |
| `-HistoryPath PATH` | Override `reports/history.csv` for `status` |
| `-DashboardHost` / `-DashboardPort` | Status TCP probe (default `127.0.0.1:8765`) |
| remaining unknown args | Forwarded to the target script (e.g. `-Demo`, `-List`) |

`-NonInteractive` without `-Action` exits `1`. Invoking a `[미설치]` tool exits `2` without throwing.

## Offline tests

```powershell
pwsh -NoProfile -File tools\hub\BridgeHub.Tests.ps1
```

Covers: parse/syntax, tool detection + `[미설치]`, `-Action status -NonInteractive`, `-DryRun` command assembly.

## Out of scope

- Editing `native/`, `scripts/`, or sibling `tools/*` packages
- Live SCR launches from cloud agents
