# Bridge Control Panel (`tools/gui`)

Windows desktop GUI for one-click Remaster BWAPI bridge ops. Stdlib Python only (`tkinter` + `ttk` dark theme). Headless logic lives in `gui_backend.py` so CI can test without a display.

## Layout (screenshot description)

```
┌─────────────────────────────────────────────────────────────┐
│  Bridge Control Panel                          [LIVE|DEMO]  │
├─────────────────────────────────────────────────────────────┤
│  [ Launch & Control | Live Log & Telemetry | Bridge Config  │
│    | History & Health ]                                     │
│                                                             │
│  Tab 1 — Launch & Control                                   │
│    Preset ▾   JAR/EXE [........] Browse                     │
│    GameWorkingDirectory / BridgeDir pickers                 │
│    ☑ Force  ☑ SingleMatch  ☑ SkipAttach  ☑ SkipMatchReport  │
│    [  START  ]   [  STOP  ]                                 │
│    [ 대시보드 열기 ] [ HUD 오버레이 ] [ HTML 리포트 ]          │
│                                                             │
│  Tab 2 — Live Log & Telemetry                               │
│    Filter All/Errors/Commands/Match · Pause · Clear         │
│    scrollable bridge.log + launcher stdout                  │
│    status: frame · APM · Dedup% · process                   │
│                                                             │
│  Tab 3 — Bridge Config                                      │
│    dedup_window_frames / hot_command_rate_limit_frames      │
│    log_verbosity / pause_bot_commands                       │
│    [ Reload ] [ Save ] [ Reset ]                            │
│                                                             │
│  Tab 4 — History & Health                                   │
│    PASS/WARN/FAIL badges · recent history.csv table         │
└─────────────────────────────────────────────────────────────┘
```

## Run

From the repo root (PowerShell 7+ recommended):

```powershell
pwsh -NoProfile -File tools/gui/Start-Gui.ps1
```

Demo mode (no StarCraft / no real logs; synthetic telemetry + sample history):

```powershell
pwsh -NoProfile -File tools/gui/Start-Gui.ps1 -Demo
```

Override bridge directory:

```powershell
pwsh -NoProfile -File tools/gui/Start-Gui.ps1 -BridgeDir .\native\build-win32\Release
```

Or call Python directly:

```powershell
python tools/gui/app.py --demo
python tools/gui/app.py --bridge-dir native/build-win32/Release
```

Requires a Python build with `tkinter` (Windows embeds usually include it).

## What the buttons do

| Control | Invokes |
|---|---|
| **START** | `scripts/Start-RemasterBot.ps1` with preset bot type/path + Force / SingleMatch / SkipAttach / SkipMatchReport |
| **STOP** | Terminate the managed bot subprocess |
| **대시보드 열기** | `tools/dashboard/Start-Dashboard.ps1` |
| **HUD 오버레이** | `tools/overlay/Start-Overlay.ps1` |
| **HTML 리포트** | `tools/report-site/Build-ReportSite.ps1` |
| Config Save | Writes `[pluto]` keys in `BridgeDir\bridge.ini` (memory-only in `--demo`) |
| Environment check | PowerShell 7+, Java path/bitness, SCR path, `pluto-scr.dll`, leftover processes |

Presets load from `tools/bot-presets/presets.json` when present. The Launch dropdown shows
**PurpleWave**, **Stardust**, and **BananaBrain** (other JSON presets stay available to
`tools/bot-presets/Run-Preset.ps1`). Missing ids fall back to built-in stubs. Stardust /
BananaBrain use `bwapi-dll-host.exe --dll … --cwd …`.

## Tests

```text
python tools/gui/test_gui_backend.py
```

Covers preset load/fallback, bridge.ini read/write/validate, history.csv parse, command assembly, and `--demo` state generation.
