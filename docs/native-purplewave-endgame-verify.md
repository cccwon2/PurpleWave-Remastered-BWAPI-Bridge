# Native bridge + PurpleWave — endgame stall verify

Prep-only checklist for the unresolved **last corner enemy building** stall and **MATCH_ENDED not reached** symptom. Uses the standalone `native/` JBWAPI bridge (after Bridge PRs #3/#4/#5). **No live SCR from cloud agents** — Won runs the game locally.

Related store note: last-building follow-up (residual risk; do not invent a root cause until paired logs exist).

## Cause candidates (observe-only; unproven)

Up to three plausible bridge-side contributors. None are claimed as the live root cause.

| # | Candidate | Evidence |
|---|---|---|
| 1 | **Fog drops enemy buildings** (`exists=false`) | `native/src/snapshot.cpp` visibility gate skips non-visible enemies (~L114–115); Hide/Evade clears `exists` (~L142–144). Corner buildings leaving vision vanish from the unit table (`exists` / `isVisible` / live `position` / `hitPoints`). |
| 2 | **regions1 walkability vs hasPath** | One-island shim (~L215–236) makes `hasPath` same-island always true, but `isWalkable` paints an artificial map-edge / corner strip unwalkable (~L252–254). Explore/attack toward a corner can “have a path” in JBWAPI while SCR tiles refuse walk. |
| 3 | **Attack encode / sentinel gaps** | `Attack_Move` / `Attack_Unit` encode via `0x15` (`jbwapi_unit_commands.h` ~L267–280). Sentinel `Position.None` patch (`fill_target_position_if_sentinel`, ~L162–168) only runs when `targetIndex >= 0` (`bridge.cpp` ~L219–223) — position-only Attack_Move with `(32000,32032)` is not rewritten. Detail logs historically omitted Attack kinds (~L231–232). |

Do **not** land speculative regions1 or encoder “fixes” from this doc alone — capture a live `bridge.log` first.

## Prerequisites (local Win32)

1. Bridge `main` (or this PR branch) with `native/` built: `pwsh -File scripts\Build-NativeBridge.ps1`
2. Binaries under `native\build-win32\Release\` (`pluto-scr.dll`, `scr-loader.exe`)
3. PurpleWave AI jar + `docs/purplewave-remaster/Run-Remaster.ps1` (or vendor copy)
4. SCR Remastered `1.23.10.13515` x86 — **operator starts the game**

## Run independent native bridge + PurpleWave

Replace placeholders. Do not invent PIDs/paths.

```powershell
cd <YOUR_BRIDGE_REPO>
$BridgeDir = (Resolve-Path 'native\build-win32\Release').Path

# Preflight (no inject)
pwsh -NoProfile -File scripts\Run-NativeBridge.ps1 `
  -BridgeDir $BridgeDir `
  -GameWorkingDirectory '<YOUR_SC_WORKDIR>' `
  -LogDirectory '.\logs' `
  -PreflightOnly -EnsureBridgeIni

# Start SCR yourself → main menu. Record PID + UTC StartTime.Ticks.
$sc = Get-Process -Name StarCraft
$ticks = $sc[0].StartTime.ToUniversalTime().Ticks

# Attach (menu only)
pwsh -NoProfile -File scripts\Run-NativeBridge.ps1 `
  -BridgeDir $BridgeDir `
  -GameWorkingDirectory '<YOUR_SC_WORKDIR>' `
  -LogDirectory '.\logs' `
  -StarCraftPid $sc[0].Id `
  -AttachMode attach-menu `
  -TargetStartTimeTicks $ticks

# Start PurpleWave against the bridge server (see purplewave-remaster/REMASTER-JBWAPI.md)
# Then join / start a 1v1 match in SCR. Play until endgame or stall.
```

`bridge.log` is written **next to** `pluto-scr.dll` (same directory as the loaded module), not under Probe `logs/`.

## Post-game checklist — Analyze-EndgameStall

```powershell
pwsh -NoProfile -File scripts\Analyze-EndgameStall.ps1 `
  -BridgeLog "$BridgeDir\bridge.log" `
  -LastMinutes 5 `
  -OutputJson '.\logs\endgame-stall-summary.json'
```

Optional tighter window:

```powershell
pwsh -NoProfile -File scripts\Analyze-EndgameStall.ps1 `
  -BridgeLog "$BridgeDir\bridge.log" `
  -LastFrames 3000
```

### What to look for

| Check | PASS-ish | Stall signal |
|---|---|---|
| `enemy_buildings(last diag)` | `0` near end | `>= 1` with coords/hp |
| Attack/Move rates | AttackUnit/AttackMove > 0 while buildings remain | Move/RC spam to same tile, Attack = 0 |
| `sentinel_xy` | `0` | `> 0` (Position.None leaking into encode) |
| Repeated coords | Changing | Same `(x,y)` dominating the window |
| MATCH_ENDED path | `reached=True` (`jbwapi_match_end_published` / `match_end`) | `reached=False` while game appeared stuck |
| `jbwapi_endgame_diag` lines | Present every ~96 frames | Missing → rebuild DLL with this PR’s observe-only diag |

Rate-limited observe-only stage (does not change apply/clear behavior):

```text
{"stage":"jbwapi_endgame_diag", ... "enemy_buildings":N, "enemy_building_samples":[...],
 "attack_move":..., "attack_unit":..., "repeated_target_coords":[...], "match_end_events":0}
```

## Offline tests (no SCR)

```powershell
# Contract ctest (Linux: CXX=g++ CC=gcc; Windows: MSVC -A Win32)
cmake -S native -B native/build -DBUILD_TESTING=ON
cmake --build native/build
ctest --test-dir native/build --output-on-failure

# PowerShell MOCK
pwsh -NoProfile -File src/test/powershell/EndgameStall.Tests.ps1
```

## Out of scope

- Editing `pom.xml`, `src/main/java/**`, or `scripts/Run-Probe.ps1`
- Speculative regions1 mesh expansion or Attack encoder rewrites without paired live evidence
- Claiming live PASS from MOCK / analyzer-only runs
