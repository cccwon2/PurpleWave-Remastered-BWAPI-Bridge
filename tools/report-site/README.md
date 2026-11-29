# Static match report site

Offline stdlib Python tool that folds `reports/` match history, series summaries, and optional replay analyses into a **single self-contained dark HTML** file (`reports/index.html`).

## Layout

| Path | Role |
|---|---|
| `build_report.py` | Collector + HTML renderer (stdlib only) |
| `Build-ReportSite.ps1` | Windows one-click launcher (`-Demo`, `-NoOpen`) |
| `test_report_site.py` | Offline unit tests (`unittest`) |
| `README.md` | This file |

## Quick start

```powershell
# Demo — 15 synthetic games (PurpleWave / krasi0 / …), no real logs
pwsh -NoProfile -File tools/report-site/Build-ReportSite.ps1 -Demo -NoOpen

# From an existing reports/ directory
pwsh -NoProfile -File tools/report-site/Build-ReportSite.ps1 -ReportsDir .\reports -NoOpen
```

Or:

```powershell
python tools/report-site/build_report.py --demo --output reports/index.html
python tools/report-site/build_report.py --reports-dir reports --output reports/index.html
```

## Inputs (`--reports-dir`)

Auto-collected when present:

| Pattern | Use |
|---|---|
| `history.csv` | Primary match table (Export-MatchReport schema preferred; dashboard schema also accepted) |
| `match_*.md` | Per-match drilldown body |
| `series_*.json` | Series comparison table |
| `replay_*.json` | Optional replay-vs-bridge summary rows |

### `history.csv` (Export-MatchReport)

```csv
exported_utc,bot_name,bot_type,result,duration_frames,duration_minutes,packets_submitted,bridge_apm_est,ingress,deduped,dedup_ratio_pct,rate_limited,rate_limit_ratio_pct,top_opcodes,report_file,bridge_log,revision
```

Dashboard-style `timestamp,map,opponent,result,frames,packets_submitted,revision,notes` rows are normalized too.

## HTML sections

1. Summary cards — games, win rate, avg duration, avg bridge APM, avg dedup  
2. Charts — result timeline, APM trend, dedup / rate-limit %  
3. Bot × revision table + series table + replay rows  
4. Filterable match list (bot / result / search) with click-through opcode + markdown drilldown  

All CSS/JS/charts are inlined (no CDN / npm).

## Tests

```powershell
python tools/report-site/test_report_site.py
```

## Scope

`tools/report-site/` only. Does not modify `native/`, `scripts/`, `tools/dashboard/`, `tools/replay-analyzer/`, or `tools/bot-presets/`.
