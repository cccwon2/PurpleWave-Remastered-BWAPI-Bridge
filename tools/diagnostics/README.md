# Environment check + diagnostics bundle

Offline-friendly operator tools under `tools/diagnostics/` only.

| Script | Role |
|---|---|
| `Check-Environment.ps1` | PASS/WARN/FAIL checklist (+ optional `-Json`) |
| `Collect-Bundle.ps1` | Zip: env JSON + `bridge.ini` + last 500 `bridge.log` lines + latest `match_*.md` |
| `Diagnostics.Tests.ps1` | MockRoot offline tests (no SCR) |

## Check-Environment

```powershell
# Live host
pwsh -NoProfile -File tools/diagnostics/Check-Environment.ps1

# JSON for tooling / bundles
pwsh -NoProfile -File tools/diagnostics/Check-Environment.ps1 -Json

# Offline fixture tree
pwsh -NoProfile -File tools/diagnostics/Check-Environment.ps1 `
  -MockRoot path\to\mock-root -Offline -Json
```

### Checklist

| Name | Meaning |
|---|---|
| `PowerShell` | Major ≥ 7 |
| `Java` | Found + bitness (32 PASS; 64 WARN) |
| `ScrPath` | `GameWorkingDirectory\StarCraft.exe` |
| `BwapiData` | Exists, writable, prefers `AI`/`read`/`write` |
| `PlutoScrDll` / `ScrLoader` / `BridgeIni` | Next to the DLL (`BridgeDir`) |
| `LeftoverJava` / `LeftoverStarCraft` | Process scan (SKIP with `-Offline` / `-MockRoot`) |
| `BridgeLog` | Size / lines / max frame / recent stages |
| `LatestMatchReport` | Newest `reports/match_*.md` |

Defaults: SCR `C:\Program Files (x86)\StarCraft\x86`, bridge `native/build-win32/Release` (falls back to `native/build/Release` / `bin`), reports `<repo>/reports`.

Exit **0** if no `FAIL`; **1** if any `FAIL` (`WARN` does not fail).

### MockRoot layout

```
mock-root/
  java/bin/java          # stub that prints java -version
  scr/StarCraft.exe
  scr/bwapi-data/{AI,read,write}/
  bridge/pluto-scr.dll
  bridge/scr-loader.exe
  bridge/bridge.ini
  bridge/bridge.log
  reports/match_*.md
```

## Collect-Bundle

```powershell
pwsh -NoProfile -File tools/diagnostics/Collect-Bundle.ps1 -Sanitize

pwsh -NoProfile -File tools/diagnostics/Collect-Bundle.ps1 `
  -MockRoot path\to\mock-root -Offline -Sanitize `
  -OutPath .\reports\diagnostics-bundle.zip
```

Zip contents:

- `environment.json` — from `Check-Environment -Json`
- `bridge.ini`
- `bridge.log.tail.txt` — last **500** lines (override with `-BridgeLogTailLines`)
- latest `match_*.md` (by mtime)
- `manifest.json`

`-Sanitize` redacts home paths and `Users\<name>` / `/home/<name>` / `/Users/<name>` segments.

Bundle exit is **0** even when the environment check reports FAILs (the zip is still useful for support).

## Tests

```powershell
pwsh -NoProfile -File tools/diagnostics/Diagnostics.Tests.ps1
```

Builds a temp MockRoot, asserts checklist JSON, FAIL-on-missing-DLL, and sanitized zip contents.

## Scope

Self-contained under `tools/diagnostics/`. Does not modify `native/`, `scripts/`, `tools/dashboard/`, `tools/replay-analyzer/`, bot-presets, or report-site.
