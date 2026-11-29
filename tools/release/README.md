# Win32 release packaging

Offline-friendly packaging under `tools/release/` only. Builds a distributable
ZIP of the Win32 bridge binaries plus `scripts/` and `tools/`, with `INSTALL.md`
and a companion `.sha256` checksum. GitHub Release automation lives in
`.github/workflows/release.yml`.

| Path | Role |
|---|---|
| `Package-Release.ps1` | Stage + ZIP + SHA-256 |
| `Release.Tests.ps1` | `-MockBridge` offline tests |
| `README.md` | This file |

Does **not** modify `native/`, `scripts/`, or other `tools/*` packages.

## Package locally

After an MSVC Win32 Release build (`native/build-win32/Release`):

```powershell
pwsh -NoProfile -File tools/release/Package-Release.ps1 -Version 1.2.3
```

Outputs:

- `dist/PurpleWave-Remastered-BWAPI-Bridge-<version>-win32.zip`
- `dist/PurpleWave-Remastered-BWAPI-Bridge-<version>-win32.zip.sha256`

### Parameters

| Parameter | Default | Meaning |
|---|---|---|
| `-BridgeDir` | `native/build-win32/Release` | Folder with `pluto-scr.dll`, `scr-loader.exe`, `bridge.ini` |
| `-Version` | git describe / tag / `0.0.0-dev` | Version segment in the ZIP name (leading `v` stripped) |
| `-OutDir` | `<repo>/dist` | ZIP + `.sha256` destination |
| `-MockBridge` | off | Synthesize placeholder binaries (no MSVC build required) |
| `-RepoRoot` | auto | Repository root override |

Missing `bridge.ini` under `-BridgeDir` gets a minimal `[pluto]` default written into the package.

### ZIP layout

```text
PurpleWave-Remastered-BWAPI-Bridge-<version>-win32/
  INSTALL.md
  pluto-scr.dll
  scr-loader.exe
  bridge.ini
  scripts/
  tools/
```

`INSTALL.md` points operators at `tools/gui/Start-Gui.ps1` or
`scripts/Start-PurpleWaveRemaster.ps1 -BridgeDir .`.

## Offline tests

```powershell
pwsh -NoProfile -File tools/release/Release.Tests.ps1
```

Uses `-MockBridge` to assert ZIP contents, required files, and SHA-256 match.
No StarCraft / MSVC required.

## GitHub Release workflow

`.github/workflows/release.yml` runs on:

- Push of tags matching `v*`
- `workflow_dispatch` (optional `version` input)

Pipeline on `windows-latest`:

1. Configure + build MSVC Win32 Release (`native/`, `-A Win32`)
2. `ctest -C Release`
3. `Package-Release.ps1` (real binaries from `native/build-win32/Release`)
4. Create a GitHub Release and upload the ZIP + `.sha256`
