# BWAPI bot presets

Named Remaster bot presets that prepare `bwapi-data` and call
`scripts/Start-RemasterBot.ps1` (Java JAR or native EXE).

| Path | Role |
|---|---|
| `presets.json` | purplewave, stardust, bananabrain, krasi0, monster, simplicity |
| `Run-Preset.ps1` | List / validate / dry-run / launch |
| `BotPresets.Tests.ps1` | Offline PowerShell tests (no SCR) |

## Dependency

**Requires** [`Start-RemasterBot.ps1` from PR #24](https://github.com/cccwon2/PurpleWave-Remastered-BWAPI-Bridge/pull/24)
(generic Remaster bot launcher). That script may still be open — not on `main`.

| Mode | Needs PR #24? |
|---|---|
| `-List` | No |
| `-Validate` | No (warns if missing) |
| `-DryRun` / `-WhatIf` | No (prints planned invoke) |
| Live launch | Yes, **or** pass `-TestStartBotScript` stub |

## Presets

| Id | Name | Race | Type |
|---|---|---|---|
| `purplewave` | PurpleWave | Protoss | `JavaJar` |
| `stardust` | Stardust | Protoss | `NativeExe` (`bwapi-dll-host.exe` + DLL) |
| `bananabrain` | BananaBrain | Zerg | `NativeExe` (`bwapi-dll-host.exe` + DLL) |
| `krasi0` | krasi0 | Terran | `NativeExe` |
| `monster` | Monster | Zerg | `NativeExe` |
| `simplicity` | Simplicity | Protoss | `NativeExe` |

GUI dropdown (`tools/gui`) surfaces **PurpleWave / Stardust / BananaBrain**. Stardust and
BananaBrain launch `native\build-win32\Release\bwapi-dll-host.exe` with `--dll` / `--cwd`
under `C:\Bots\<Bot>\`. See also `scripts/Start-ExternalBot.ps1`.

Each preset has `name`, `race`, `botType`, `defaultPath`, `javaArgs` / `exeArgs`,
`requiredDirs`, `notes`, `downloadHint`. Override the binary with `-BotPath`.

Default `requiredDirs` (created under `-GameWorkingDirectory`):

- `bwapi-data\AI`
- `bwapi-data\read`
- `bwapi-data\write`

## Usage

```powershell
cd <BRIDGE_REPO>

# List presets
pwsh -NoProfile -File tools\bot-presets\Run-Preset.ps1 -List

# Dry-run (prints Start-RemasterBot args; no mkdir / no launch)
pwsh -NoProfile -File tools\bot-presets\Run-Preset.ps1 -Bot purplewave -DryRun
pwsh -NoProfile -File tools\bot-presets\Run-Preset.ps1 -Bot krasi0 -WhatIf

# Validate + create bwapi-data dirs (no launch)
pwsh -NoProfile -File tools\bot-presets\Run-Preset.ps1 -Bot monster `
  -GameWorkingDirectory 'C:\Program Files (x86)\StarCraft\x86' -Validate

# Live launch (operator Windows host; needs PR #24 launcher)
pwsh -NoProfile -File tools\bot-presets\Run-Preset.ps1 -Bot purplewave `
  -BotPath 'C:\Bots\PurpleWave\PurpleWave.jar' -SingleMatch -Force

pwsh -NoProfile -File tools\bot-presets\Run-Preset.ps1 -Bot krasi0 `
  -BotPath 'C:\Bots\krasi0\krasi0.exe' -SingleMatch -Force
```

### Parameters

| Param | Meaning |
|---|---|
| `-List` | Print all presets |
| `-Bot` | Preset id (case-insensitive) |
| `-BotPath` | Override `defaultPath` (jar or exe) |
| `-GameWorkingDirectory` | SCR workdir (default Remaster `x86`) |
| `-SingleMatch` | Forwarded to Start-RemasterBot |
| `-DryRun` / `-WhatIf` | Print only |
| `-Validate` | Ensure dirs; warn on missing bot/launcher; exit |
| `-Force`, `-SkipAttach`, `-SkipMatchReport`, … | Forwarded on launch |
| `-TestStartBotScript` | Stub launcher path (tests / pre-#24) |

## Tests

```powershell
pwsh -NoProfile -File tools\bot-presets\BotPresets.Tests.ps1
```

Offline only: JSON schema fields, `-List`, `-DryRun`/`-WhatIf`, `-Validate` mkdir,
unknown bot, stubbed launch via `-TestStartBotScript`. No live SCR.

## Out of scope

- `native/`, `scripts/`, `tools/dashboard/`, `tools/replay-analyzer/`
- Live SCR from cloud agents
