#Requires -Version 7.0
<#
.SYNOPSIS
  Parse bridge.log after a match and write reports/match_<timestamp>.md + history.csv.

.DESCRIPTION
  Reads native bridge JSON lines from bridge.log (typically next to pluto-scr.dll).
  Extracts duration (frames → game minutes at 24 fps), win/loss when present,
  bridge APM estimate, top Remaster opcodes from packet_hex, and aggregated
  dedup / rate-limit ratios from jbwapi_unit_commands_result lines.

  Designed for offline use and for auto-invoke from Start-RemasterBot.ps1 on
  bot exit / match end. Does not require live SCR.

.EXAMPLE
  pwsh -NoProfile -File scripts\Export-MatchReport.ps1 `
    -BridgeLog .\native\build-win32\Release\bridge.log `
    -BotName PurpleWave `
    -ReportsDirectory .\reports

.NOTES
  Cloud agents: offline parser only. Live SCR is operator-side.
#>
[CmdletBinding()]
param(
    [string]$BridgeLog = "",

    [string]$BridgeDir = "",

    [string]$ReportsDirectory = "reports",

    [string]$BotName = "unknown",

    [string]$BotType = "",

    # When set, only consider log content at/after this UTC DateTime (match window).
    [nullable[datetime]]$SinceUtc = $null,

    # Optional fixed timestamp suffix for the markdown filename (tests).
    [string]$Timestamp = "",

    # Return the report object to the pipeline (in addition to writing files).
    [switch]$PassThru
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot

function Write-ErrExit {
    param([int]$Code, [string]$Message)
    [Console]::Error.WriteLine($Message)
    exit $Code
}

function Resolve-BridgeLogPath {
    param([string]$LogPath, [string]$Dir, [string]$RepoRoot)
    if ($LogPath) {
        $candidate = $LogPath
        if (-not [System.IO.Path]::IsPathRooted($candidate)) {
            $candidate = Join-Path $RepoRoot $candidate
        }
        if (-not (Test-Path -LiteralPath $candidate -PathType Leaf)) {
            Write-ErrExit -Code 2 -Message "BridgeLog not found: $candidate"
        }
        return (Resolve-Path -LiteralPath $candidate).Path
    }
    if ($Dir) {
        $d = $Dir
        if (-not [System.IO.Path]::IsPathRooted($d)) {
            $d = Join-Path $RepoRoot $d
        }
        $inDir = Join-Path $d "bridge.log"
        if (Test-Path -LiteralPath $inDir -PathType Leaf) {
            return (Resolve-Path -LiteralPath $inDir).Path
        }
        Write-ErrExit -Code 2 -Message "bridge.log not found under BridgeDir: $d"
    }
    $defaultRel = Join-Path "native" (Join-Path "build-win32" "Release")
    $defaultLog = Join-Path (Join-Path $RepoRoot $defaultRel) "bridge.log"
    if (Test-Path -LiteralPath $defaultLog -PathType Leaf) {
        return (Resolve-Path -LiteralPath $defaultLog).Path
    }
    $hits = @(Get-ChildItem -LiteralPath $RepoRoot -Filter "bridge.log" -File -Recurse -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTimeUtc -Descending)
    if ($hits.Count -eq 0) {
        Write-ErrExit -Code 2 -Message "No bridge.log found. Pass -BridgeLog or -BridgeDir."
    }
    return $hits[0].FullName
}

function Get-OpcodeName {
    param([int]$Opcode)
    switch ($Opcode) {
        0x09 { return "Select_legacy" }
        0x0c { return "Build" }
        0x14 { return "RightClick_legacy" }
        0x15 { return "Targeted_legacy" }
        0x1f { return "Train" }
        0x20 { return "CancelTrain" }
        0x21 { return "Cloak" }
        0x22 { return "Decloak" }
        0x25 { return "Unload" }
        0x26 { return "UnloadAll" }
        0x27 { return "TrainFighter" }
        0x28 { return "AbortAddOn" }
        0x2a { return "CancelConstruction" }
        0x2b { return "Siege" }
        0x2c { return "Unsiege" }
        0x2f { return "Morph" }
        0x30 { return "CancelMorph" }
        0x32 { return "Upgrade" }
        0x33 { return "Research" }
        0x35 { return "CancelResearch" }
        0x36 { return "CancelUpgrade" }
        0x5c { return "UseTech" }
        0x60 { return "Move_RC_Position" }
        0x61 { return "Attack_Rally_Unit" }
        0x63 { return "Select" }
        default { return ("Opcode_0x{0:x2}" -f $Opcode) }
    }
}

function ConvertTo-JsonObject {
    param([string]$Line)
    try {
        return ($Line | ConvertFrom-Json -ErrorAction Stop)
    }
    catch {
        return $null
    }
}

function Get-MatchStatsFromBridgeLog {
    param(
        [string]$LogPath,
        [nullable[datetime]]$Since
    )

    $lines = Get-Content -LiteralPath $LogPath -ErrorAction Stop
    if ($null -eq $lines) { $lines = @() }

    $opcodeCounts = @{}
    $ingress = 0L
    $deduped = 0L
    $rateLimited = 0L
    $encoded = 0L
    $packetsFromResults = 0L
    $maxFrame = -1
    $sessionStartFrame = -1
    $matchEnd = $null
    $revision = ""
    $parsedLines = 0

    foreach ($raw in $lines) {
        if (-not $raw -or $raw[0] -ne '{') { continue }
        $obj = ConvertTo-JsonObject -Line $raw
        if ($null -eq $obj) { continue }
        $parsedLines++

        if ($obj.PSObject.Properties.Name -contains "revision" -and $obj.revision) {
            $revision = [string]$obj.revision
        }

        # Submitted command packets (often no "stage"; first byte = Remaster opcode).
        if ($obj.PSObject.Properties.Name -contains "packet_hex" -and $obj.packet_hex) {
            $hex = ([string]$obj.packet_hex).Trim()
            if ($hex.Length -ge 2) {
                $op = [Convert]::ToInt32($hex.Substring(0, 2), 16)
                $key = Get-OpcodeName -Opcode $op
                if (-not $opcodeCounts.ContainsKey($key)) { $opcodeCounts[$key] = 0L }
                $opcodeCounts[$key] = [long]$opcodeCounts[$key] + 1L
            }
            if ($obj.PSObject.Properties.Name -contains "command_frame") {
                $f = [int]$obj.command_frame
                if ($sessionStartFrame -lt 0) { $sessionStartFrame = $f }
                if ($f -gt $maxFrame) { $maxFrame = $f }
            }
            continue
        }

        # Heartbeat / frame progress lines (no stage).
        if (($obj.PSObject.Properties.Name -contains "frame") -and
            -not ($obj.PSObject.Properties.Name -contains "stage")) {
            $f = [int]$obj.frame
            if ($sessionStartFrame -lt 0) { $sessionStartFrame = $f }
            if ($f -gt $maxFrame) { $maxFrame = $f }
            continue
        }

        if (-not ($obj.PSObject.Properties.Name -contains "stage")) { continue }
        $stage = [string]$obj.stage

        if ($stage -eq "jbwapi_unit_commands_result") {
            if ($obj.PSObject.Properties.Name -contains "ingress") { $ingress += [long]$obj.ingress }
            if ($obj.PSObject.Properties.Name -contains "deduped") { $deduped += [long]$obj.deduped }
            if ($obj.PSObject.Properties.Name -contains "rate_limited") { $rateLimited += [long]$obj.rate_limited }
            if ($obj.PSObject.Properties.Name -contains "encoded") { $encoded += [long]$obj.encoded }
            if ($obj.PSObject.Properties.Name -contains "packets_submitted") {
                $packetsFromResults += [long]$obj.packets_submitted
            }
            if ($obj.PSObject.Properties.Name -contains "frame") {
                $f = [int]$obj.frame
                if ($sessionStartFrame -lt 0) { $sessionStartFrame = $f }
                if ($f -gt $maxFrame) { $maxFrame = $f }
            }
            continue
        }

        if ($stage -eq "match_end" -or $stage -eq "jbwapi_match_end_published") {
            # Keep the last match_end in the file (rematch → latest game).
            $winnerVal = $null
            if ($obj.PSObject.Properties.Name -contains "winner") {
                $winnerVal = [bool]$obj.winner
            }
            $packets = $null
            if ($obj.PSObject.Properties.Name -contains "packets_submitted") {
                $packets = [long]$obj.packets_submitted
            }
            $frame = $null
            if ($obj.PSObject.Properties.Name -contains "frame") {
                $frame = [int]$obj.frame
                if ($frame -gt $maxFrame) { $maxFrame = $frame }
            }
            $matchEnd = [pscustomobject]@{
                Stage              = $stage
                Winner             = $winnerVal
                PacketsSubmitted   = $packets
                Frame              = $frame
                Reason             = $(if ($obj.PSObject.Properties.Name -contains "reason") { [string]$obj.reason } else { "" })
            }
            # Rematch resets: on match_end we treat the ended match as the report
            # window; counters above are whole-log totals which is OK for summary.
            continue
        }
    }

    $endFrame = if ($null -ne $matchEnd -and $null -ne $matchEnd.Frame) {
        [int]$matchEnd.Frame
    }
    else {
        [int]$maxFrame
    }
    if ($endFrame -lt 0) { $endFrame = 0 }
    $startFrame = if ($sessionStartFrame -ge 0) { $sessionStartFrame } else { 0 }
    $durationFrames = [Math]::Max(0, $endFrame - $startFrame)
    if ($durationFrames -eq 0 -and $endFrame -gt 0) {
        # Heartbeats often start at frame 0; use end frame as duration.
        $durationFrames = $endFrame
    }
    $durationSeconds = [Math]::Round($durationFrames / 24.0, 1)
    $durationMinutes = [Math]::Round($durationFrames / 1440.0, 3)

    $packetsTotal = if ($null -ne $matchEnd -and $null -ne $matchEnd.PacketsSubmitted) {
        [long]$matchEnd.PacketsSubmitted
    }
    else {
        [long]$packetsFromResults
    }

    # Bridge APM est: packets_submitted / game_minutes (matches dashboard bridge_apm()).
    $bridgeApm = $null
    if ($durationMinutes -gt 0) {
        $bridgeApm = [Math]::Round($packetsTotal / $durationMinutes, 1)
    }

    $dedupRatio = $null
    $rateLimitRatio = $null
    if ($ingress -gt 0) {
        $dedupRatio = [Math]::Round(($deduped * 100.0) / $ingress, 2)
        $rateLimitRatio = [Math]::Round(($rateLimited * 100.0) / $ingress, 2)
    }

    $topOpcodes = @(
        $opcodeCounts.GetEnumerator() |
            Sort-Object { - $_.Value }, { $_.Key } |
            Select-Object -First 10 |
            ForEach-Object {
                [pscustomobject]@{ Name = $_.Key; Count = [long]$_.Value }
            }
    )

    $resultLabel = "unknown"
    if ($null -ne $matchEnd -and $null -ne $matchEnd.Winner) {
        $resultLabel = if ($matchEnd.Winner) { "win" } else { "loss" }
    }

    return [pscustomobject]@{
        BotName            = $null  # filled by caller
        BotType            = $null
        BridgeLog          = $LogPath
        Revision           = $revision
        ParsedJsonLines    = $parsedLines
        DurationFrames     = $durationFrames
        DurationSeconds    = $durationSeconds
        DurationMinutes    = $durationMinutes
        MaxFrame           = $maxFrame
        Result             = $resultLabel
        Winner             = $(if ($null -ne $matchEnd) { $matchEnd.Winner } else { $null })
        PacketsSubmitted   = $packetsTotal
        BridgeApmEstimate  = $bridgeApm
        Ingress            = $ingress
        Encoded            = $encoded
        Deduped            = $deduped
        RateLimited        = $rateLimited
        DedupRatioPct      = $dedupRatio
        RateLimitRatioPct  = $rateLimitRatio
        TopOpcodes         = $topOpcodes
        MatchEndPresent    = ($null -ne $matchEnd)
        ExportedAtUtc      = [datetime]::UtcNow
    }
}

function Write-MatchMarkdown {
    param($Stats, [string]$Path)
    $opLines = @()
    if (@($Stats.TopOpcodes).Count -eq 0) {
        $opLines += "_No packet_hex lines in log (summary verbosity may omit them)._"
    }
    else {
        $rank = 0
        foreach ($op in $Stats.TopOpcodes) {
            $rank++
            $opLines += ("| {0} | {1} | {2} |" -f $rank, $op.Name, $op.Count)
        }
    }
    $winnerText = if ($null -eq $Stats.Winner) { "unknown" } elseif ($Stats.Winner) { "true (win)" } else { "false (loss)" }
    $apmText = if ($null -eq $Stats.BridgeApmEstimate) { "n/a" } else { [string]$Stats.BridgeApmEstimate }
    $dedupText = if ($null -eq $Stats.DedupRatioPct) { "n/a" } else { "{0}% ({1}/{2})" -f $Stats.DedupRatioPct, $Stats.Deduped, $Stats.Ingress }
    $rlText = if ($null -eq $Stats.RateLimitRatioPct) { "n/a" } else { "{0}% ({1}/{2})" -f $Stats.RateLimitRatioPct, $Stats.RateLimited, $Stats.Ingress }

    $md = @"
# Match report — $($Stats.BotName)

| Field | Value |
|---|---|
| Exported (UTC) | $($Stats.ExportedAtUtc.ToString('yyyy-MM-ddTHH:mm:ssZ')) |
| Bot | $($Stats.BotName) |
| BotType | $($Stats.BotType) |
| Result | $($Stats.Result) |
| Winner flag | $winnerText |
| Duration | $($Stats.DurationFrames) frames (~$($Stats.DurationSeconds)s / $($Stats.DurationMinutes) min @ 24fps) |
| Max frame | $($Stats.MaxFrame) |
| Packets submitted | $($Stats.PacketsSubmitted) |
| Bridge APM est. | $apmText |
| Dedup ratio | $dedupText |
| Rate-limit ratio | $rlText |
| Encoded (sum) | $($Stats.Encoded) |
| Bridge revision | $($Stats.Revision) |
| Bridge log | ``$($Stats.BridgeLog)`` |
| Match end seen | $($Stats.MatchEndPresent) |

## Top opcodes (from ``packet_hex``)

| Rank | Opcode | Count |
|---:|---|---:|
$($opLines -join "`n")

## Notes

- Bridge APM estimate = ``packets_submitted / game_minutes`` (game_minutes = frames/1440).
- Dedup / rate-limit ratios sum ``jbwapi_unit_commands_result`` counters over the log window.
- When ``log_verbosity=0``, ``packet_hex`` may be absent and ``jbwapi_unit_commands_result`` lines are batched (~every 24 frames / match_end); opcode table can be empty while APM/dedup still populate from summed counters.
"@
    Set-Content -LiteralPath $Path -Value $md.TrimEnd() -Encoding utf8
}

function Ensure-HistoryCsv {
    param([string]$CsvPath, $Stats, [string]$ReportFile)
    $header = "exported_utc,bot_name,bot_type,result,duration_frames,duration_minutes,packets_submitted,bridge_apm_est,ingress,deduped,dedup_ratio_pct,rate_limited,rate_limit_ratio_pct,top_opcodes,report_file,bridge_log,revision"
    $top = (
        @($Stats.TopOpcodes) |
            ForEach-Object { "{0}:{1}" -f $_.Name, $_.Count }
    ) -join ";"
    $row = @(
        $Stats.ExportedAtUtc.ToString("yyyy-MM-ddTHH:mm:ssZ")
        $Stats.BotName
        $Stats.BotType
        $Stats.Result
        $Stats.DurationFrames
        $Stats.DurationMinutes
        $Stats.PacketsSubmitted
        $(if ($null -eq $Stats.BridgeApmEstimate) { "" } else { $Stats.BridgeApmEstimate })
        $Stats.Ingress
        $Stats.Deduped
        $(if ($null -eq $Stats.DedupRatioPct) { "" } else { $Stats.DedupRatioPct })
        $Stats.RateLimited
        $(if ($null -eq $Stats.RateLimitRatioPct) { "" } else { $Stats.RateLimitRatioPct })
        $top
        $ReportFile
        $Stats.BridgeLog
        $Stats.Revision
    ) | ForEach-Object {
        $s = [string]$_
        if ($s -match '[,"\r\n]') { '"' + ($s.Replace('"', '""')) + '"' } else { $s }
    }
    $line = $row -join ","
    $dir = Split-Path -Parent $CsvPath
    if (-not (Test-Path -LiteralPath $dir -PathType Container)) {
        New-Item -ItemType Directory -Path $dir -Force | Out-Null
    }
    if (-not (Test-Path -LiteralPath $CsvPath -PathType Leaf)) {
        Set-Content -LiteralPath $CsvPath -Value $header -Encoding utf8
    }
    Add-Content -LiteralPath $CsvPath -Value $line -Encoding utf8
}

# --- main ---

$logPath = Resolve-BridgeLogPath -LogPath $BridgeLog -Dir $BridgeDir -RepoRoot $repoRoot
Write-Host "Parsing bridge log: $logPath"

$reportsDir = $ReportsDirectory
if (-not [System.IO.Path]::IsPathRooted($reportsDir)) {
    $reportsDir = Join-Path $repoRoot $reportsDir
}
if (-not (Test-Path -LiteralPath $reportsDir -PathType Container)) {
    New-Item -ItemType Directory -Path $reportsDir -Force | Out-Null
}

$stats = Get-MatchStatsFromBridgeLog -LogPath $logPath -Since $SinceUtc
$stats.BotName = $BotName
$stats.BotType = $BotType

$ts = $Timestamp
if (-not $ts) {
    $ts = [datetime]::UtcNow.ToString("yyyyMMdd_HHmmss")
}
$reportName = "match_$ts.md"
$reportPath = Join-Path $reportsDir $reportName
$historyPath = Join-Path $reportsDir "history.csv"

Write-MatchMarkdown -Stats $stats -Path $reportPath
Ensure-HistoryCsv -CsvPath $historyPath -Stats $stats -ReportFile $reportName

Write-Host "Wrote $reportPath"
Write-Host "Appended $historyPath"
Write-Host ("Result={0} frames={1} packets={2} apm_est={3} dedup={4}% rate_limit={5}%" -f `
    $stats.Result, $stats.DurationFrames, $stats.PacketsSubmitted, `
    $(if ($null -eq $stats.BridgeApmEstimate) { "n/a" } else { $stats.BridgeApmEstimate }), `
    $(if ($null -eq $stats.DedupRatioPct) { "n/a" } else { $stats.DedupRatioPct }), `
    $(if ($null -eq $stats.RateLimitRatioPct) { "n/a" } else { $stats.RateLimitRatioPct }))

if ($PassThru) {
    # Emit only the stats object on the success stream (hosts/CI capture).
    Write-Output -NoEnumerate $stats
}
exit 0
