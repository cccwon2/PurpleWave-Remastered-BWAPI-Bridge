# Native JBWAPI server bridge

Standalone extract of the Pluto-Remastered-v2 **JBWAPI server** path
(`jbwapi_server_v2_rc8_bwapi44_audit`) for use with PurpleWave / Connection Probe.
Rematch: after `MATCH_ENDED`, pipe accept only arms on `ERROR_PIPE_CONNECTED`
(not PIPE_NOWAIT “available” TRUE) so a second match can reattach without
restarting SCR. Encode path dedups unit *intent* across frames (unit-target xy
stripped; ground xy quantized to 32px), batches same-frame
Move/Attack/RightClick into Select≤12 + Command, maps Attack_Unit on
Refinery/Extractor/Assimilator to RightClick, TrainFighter for
Interceptor/Scarab, and mirrors BWAPI 4.4 ID/order tables for Use_Tech*.

Source tip: Pluto commit `4ef34187fcbe09e9dc7a57f6465f459c0a34d4d4`
(branch `cursor/jbwapi-regions1-e83e` / PR #45).

## What this is

- Inject DLL (`pluto-scr.dll`) + `scr-loader` that publish classic BWAPI shared
  memory + named pipe for an exclusive external JBWAPI client.
- `Snapshot` fills `GameData` from SCR 1.23.10.13515 x86 (including the
  one-island region shim for `hasPath` / `canBuildHere`).
- Client unit commands are encoded via `jbwapi_unit_commands.h` and submitted
  through the existing legacy→SCR translator.

## What was removed

Pluto bot-only: openings, wall-in, bunker hold, human/scripted opening, Korean
build names/hints, counter notice, overlay, bench partner, team view mode,
worker send/control, AIModule load/run, localized UI messaging library.

## Build

**MSVC Win32 host DLL (recommended on Windows):**

```powershell
pwsh -NoProfile -File scripts/Build-NativeBridge.ps1
```

`Build-NativeBridge.ps1` resolves cmake in order: `PATH` → VS-bundled CMake →
`C:\Program Files\CMake\bin\cmake.exe`, then builds Release under
`native/build-win32` (`pluto-scr.dll`). Use `-ResolveToolsOnly` to print the
resolved cmake/ctest paths without building. Does not build the Java Probe.

Full local loop (pull → build → launcher → `bridge.log`): see
[docs/local-native-rebuild.md](../docs/local-native-rebuild.md).

Equivalent manual steps:

```powershell
cmake -S native -B native/build-win32 -A Win32 -DBUILD_TESTING=ON
cmake --build native/build-win32 --config Release --parallel
ctest --test-dir native/build-win32 -C Release --output-on-failure
```

**Offline contract tests only** (Linux / non-Win32):

```bash
cmake -S native -B native/build -DBUILD_TESTING=ON
cmake --build native/build
ctest --test-dir native/build --output-on-failure
```

- **Offline contract tests** (`region-shim-contract`, layout, snapshot lifetime,
  unit-commands) configure on Linux or Windows.
- **Host DLL + loader + mock IPC** require MSVC `-A Win32` (same as Pluto).
  Output: `native/build-win32/Release/pluto-scr.dll`, `scr-loader.exe`,
  `bwapi-dll-host.exe` (shared AIModule DLL client host for Stardust / BananaBrain).

## Config

`bridge.ini` next to the DLL:

```ini
[pluto]
jbwapi_server=1
jbwapi_client_wait_ms=3000
speed_ms=0
multiplayer=0
```

This standalone DLL always runs in JBWAPI server mode (no Pluto module path).

## One-click PurpleWave (operator)

From the repo root on Windows (PowerShell 7+), after building Win32 Release binaries:

```powershell
pwsh -NoProfile -File scripts\Start-PurpleWaveRemaster.ps1 -Force
```

Auto-starts `GameWorkingDirectory\StarCraft.exe` with `-launch` when no StarCraft process exists (default workdir `C:\Program Files (x86)\StarCraft\x86`), waits for the remaster main menu (Enter prompt), attaches via `scripts/Run-NativeBridge.ps1`, then starts PurpleWave. See root README §2.
