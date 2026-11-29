# Local native bridge rebuild (Windows)

Operator checklist to pull, rebuild `pluto-scr.dll`, launch PurpleWave Remaster, and verify `bridge.log`. **Does not build or change the Java Probe.**

## Prerequisites

- PowerShell 7+ (`pwsh`)
- Visual Studio C++ x86 tools (`Microsoft.VisualStudio.Component.VC.Tools.x86.x64`)
- CMake ≥ 3.20 from **one** of:
  1. `cmake` on `PATH`
  2. VS-bundled CMake (`…\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`)
  3. Standalone `C:\Program Files\CMake\bin\cmake.exe`

`scripts/Build-NativeBridge.ps1` searches in that order when cmake is missing from `PATH`.

## Flow

```powershell
cd <YOUR_BRIDGE_REPO>

# 1. Update
git pull

# 2. Build Win32 Release → native\build-win32\Release\pluto-scr.dll
pwsh -NoProfile -File scripts\Build-NativeBridge.ps1

# Optional: only resolve cmake/ctest (no configure/build)
# pwsh -NoProfile -File scripts\Build-NativeBridge.ps1 -ResolveToolsOnly

# 3. One-click SCR + attach + PurpleWave (compat wrapper around Start-RemasterBot.ps1)
# Default: wait until StarCraft main window is ready, AutoAttachDelaySeconds (8), then attach.
# Optional: -WaitForEnter (old manual Enter-at-menu), -AutoAttachDelaySeconds N
# Other BWAPI bots: scripts\Start-RemasterBot.ps1 -BotType JavaJar|NativeExe ...
pwsh -NoProfile -File scripts\Start-PurpleWaveRemaster.ps1 -Force

# 4. After a match (or mid-run), confirm bridge.log next to the loaded DLL
#    Launcher also writes reports/match_<timestamp>.md + reports/history.csv
Get-Item .\native\build-win32\Release\bridge.log
Get-Content .\native\build-win32\Release\bridge.log -Tail 40
Get-ChildItem .\reports\match_*.md | Select-Object -Last 1
```

Default `BridgeDir` for the launcher is `native\build-win32\Release`. If that folder has no DLL, the script searches the repo for the newest `pluto-scr.dll`. After `StarCraft.exe -launch` (or if SCR is already running), the start script polls until `MainWindowHandle -ne 0`, waits `-AutoAttachDelaySeconds` (default 8), then attaches — no Enter key required unless you pass `-WaitForEnter`.

## Verify `bridge.log`

- Path: **same directory as the loaded `pluto-scr.dll`** (typically `native\build-win32\Release\bridge.log`), not Probe `logs/`.
- Expect JSON-ish / structured lines from the native bridge after inject.
- Optional stall analysis:

```powershell
pwsh -NoProfile -File scripts\Analyze-EndgameStall.ps1 `
  -BridgeLog .\native\build-win32\Release\bridge.log `
  -LastMinutes 5
```

## Out of scope

- Probe jar / Maven / `scripts/Build-Probe.ps1` — leave unchanged for this rebuild path.
- Live SCR injection from cloud agents — local operator only.
