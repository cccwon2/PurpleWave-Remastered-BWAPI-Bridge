# Replay vs bridge.log analyzer

Offline compare of a Remaster `.rep` (player commands) against the same match’s `bridge.log` (submitted packets / APM). Writes:

- `reports/replay_<name>.md` — human summary  
- `reports/replay_<name>.json` — machine report (also shown in `tools/dashboard/` when present)

Stdlib Python only. Optional external CLI: [screp](https://github.com/icza/screp).

## Install screp (preferred loader)

screp emits Header + Commands + Computed (APM/EAPM). Without it, the analyzer falls back to a stdlib zlib/struct modern Remaster parser (header + basic cmds; no EAPM).

**Binary release (Windows / Linux / macOS):**  
https://github.com/icza/screp/releases — extract `screp` / `screp.exe` onto `PATH`, or pass `-Screp` / `--screp`.

**From source:**

```bash
git clone https://github.com/icza/screp
cd screp/cmd/screp
go build
# put ./screp on PATH, or set SCREP=/path/to/screp
```

Verify:

```bash
screp -version
screp -cmds -indent=false path\to\match.rep > match.json
```

## Usage

```powershell
# Windows launcher (repo root)
.\tools\replay-analyzer\Analyze-Replay.ps1 `
  -Rep C:\replays\pw.rep `
  -Log .\native\build-win32\Release\bridge.log

# Or plain Python
python tools/replay-analyzer/compare_bridge.py `
  --rep pw.rep --log bridge.log --out-dir reports --window 24
```

| Flag | Meaning |
|---|---|
| `--rep` / `-Rep` | `.rep` or screp `.json` dump |
| `--log` / `-Log` | `bridge.log` (default search like the live dashboard) |
| `--out-dir` / `-OutDir` | default `<repo>/reports` |
| `--window` / `-Window` | frame window for miss detection (default **24**) |
| `--player-id` / `-PlayerId` | replay player id (default: highest cmd count) |
| `--screp` / `-Screp` | screp binary path (`SCREP` env also works) |
| `--name` / `-Name` | report stem (`replay_<name>.*`) |

Loader order for a `.rep`: sidecar `.json` → `screp` on PATH → modern zlib fallback.

## What the report covers

1. **APM / EAPM** — screp Computed (or fallback estimate) vs bridge true actions/min  
   `packets_submitted / (frame / (24*60))`
2. **Miss / drop suspects** — Train `0x1f`, TrainFighter `0x27`, Build `0x0c`, Upgrade `0x32`, Research `0x30` where replay count &gt; bridge submits in a frame window
3. **Build-order timeline** + **opcode histogram diff** (replay type IDs vs submitted `packet_hex` leading byte)

## Dashboard

After a report exists under `reports/replay_*.json`, start the live dashboard; the **Replay vs bridge** panel loads the newest file automatically.

```powershell
python tools/dashboard/server.py --demo   # includes a synthetic replay card
```

## Tests

```powershell
python tools/replay-analyzer/test_replay_analyzer.py
```

Fixtures under `fixtures/` (screp-shaped JSON, minimal modern `.rep`, sample `bridge.log`) — no network and no `screp` binary required.

## Layout

| Path | Role |
|---|---|
| `replay_loader.py` | screp JSON / CLI / modern fallback |
| `compare_bridge.py` | frame-window compare + report writers |
| `Analyze-Replay.ps1` | Windows entrypoint |
| `test_replay_analyzer.py` | unit tests |
| `fixtures/` | offline samples |
