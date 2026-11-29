#Requires -Version 7.0
<#
.SYNOPSIS
  Run N consecutive Remaster matches and write a series summary report.

.DESCRIPTION
  Default scenario: PurpleWave (Protoss) vs Computer (Terran).
  For each game:
    1) Calls Start-RemasterBot.ps1 with -SingleMatch -SkipMatchReport
    2) On client exit (or after timeout), runs Export-MatchReport.ps1
    3) On crash / MaxGameMinutes timeout: cleans leftover bot processes and continues

  On series end or Ctrl+C, writes reports/series_<timestamp>.md + .json with
  W/L/incomplete counts, avg duration, avg/max bridge APM, avg dedup ratio,
  and a per-game table.

  Depends on scripts from the generic launcher PR (#24): Start-RemasterBot.ps1
  and Export-MatchReport.ps1. Prep/attach helper only — cloud agents must not
  run live SCR. Offline coverage: -WhatIf + -MockBridgeLogs aggregate tests.

.EXAMPLE
  # 5-game PurpleWave series (operator Windows host)
  pwsh -NoProfile -File scripts\Run-MatchSeries.ps1 -Force

.EXAMPLE
  # Native bot, custom series name
  pwsh -NoProfile -File scripts\Run-MatchSeries.ps1 -BotType NativeExe `
    -ExePath 'C:\Bots\krasi0\krasi0.exe' -Games 3 -SeriesName 'krasi0-vs-terran' -Force

.EXAMPLE
  # Offline aggregate from fixture logs (no SCR)
  pwsh -NoProfile -File scripts\Run-MatchSeries.ps1 -WhatIf `
    -MockBridgeLogs @(
      'src\test\powershell\fixtures\sample-bridge.log.txt',
      'src\test\powershell\fixtures\sample-bridge.log.txt'
    ) -ReportsDirectory .\reports -SeriesName mock-series

.NOTES
  Requires PowerShell 7+. Live SCR is operator-side only.
#>
[CmdletBinding()]
param(
    [ValidateRange(1, 1000)]
    [int]$Games = 5,

    [ValidateSet("JavaJar", "NativeExe")]
    [string]$BotType = "JavaJar",

    [ValidateRange(1, 600)]
    [int]$MaxGameMinutes = 45,

    [string]$SeriesName = "",

    # Scenario metadata (documented defaults; lobby setup is operator-side).
    [string]$BotName = "PurpleWave",
    [string]$BotRace = "Protoss",
    [string]$Opponent = "Computer",
    [string]$OpponentRace = "Terran",

    # --- Forwarded to Start-RemasterBot ---
    [string]$BridgeDir = "",
    [string]$GameWorkingDirectory = "C:\Program Files (x86)\StarCraft\x86",
    [string]$JavaPath = "",
    [string]$JarPath = "",
    [string[]]$JavaArgs = @(),
    [string]$ClientScript = "",
    [string]$ExePath = "",
    [string[]]$ExeArgs = @(),
    [string]$PurpleWaveDir = "",
    [switch]$SyncRemasterScript,
    [string]$LogDirectory = "logs",
    [string]$ReportsDirectory = "reports",
    [switch]$Force,
    [switch]$SkipAttach,
    [switch]$WaitForEnter,
    [switch]$SkipMenuPrompt,
    [ValidateRange(1000, 600000)]
    [int]$StarCraftStartTimeoutMs = 180000,
    [ValidateRange(0, 600)]
    [int]$AutoAttachDelaySeconds = 8,

    # --- Offline / test ---
    # Dry-run: do not call Start-RemasterBot. With -MockBridgeLogs, aggregate those.
    [switch]$WhatIf,
    # Paths to bridge.log fixtures treated as completed games (aggregate only).
    [string[]]$MockBridgeLogs = @(),
    # Fixed timestamp suffix for series report filenames (tests).
    [string]$Timestamp = "",
    # Override Start-RemasterBot.ps1 / Export-MatchReport.ps1 paths.
    [string]$TestStartBotScript = "",
    [string]$TestExportReportScript = "",
    # When set, Start-RemasterBot is invoked with these MOCK overrides (tests).
    [int]$TestStarCraftPid = 0,
    [string]$TestRemasterScript = "",
    [string]$TestNativeBridgeScript = "",
    [string]$TestStarCraftExe = "",
    # Extra ms grace on WaitForExit after MaxGameMinutes (process teardown).
    [ValidateRange(0, 600000)]
    [int]$TimeoutGraceMs = 5000
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
$script:seriesAbort = $false
$script:seriesGames = [System.Collections.Generic.List[object]]::new()
$script:seriesFinalized = $false

function Write-ErrExit {
    param([int]$Code, [string]$Message)
    [Console]::Error.WriteLine($Message)
    exit $Code
}

function Resolve-ReportsDir {
    param([string]$Configured, [string]$RepoRoot)
    $d = $Configured
    if (-not [System.IO.Path]::IsPathRooted($d)) {
        $d = Join-Path $RepoRoot $Configured
    }
    if (-not (Test-Path -LiteralPath $d -PathType Container)) {
        New-Item -ItemType Directory -Path $d -Force | Out-Null
    }
    return (Resolve-Path -LiteralPath $d).Path
}

function Resolve-SeriesName {
    param([string]$Configured, [string]$Bot, [string]$Opp)
    if ($Configured) { return $Configured }
    $safeBot = ($Bot -replace '[^\w\-]+', '_').Trim('_')
    $safeOpp = ($Opp -replace '[^\w\-]+', '_').Trim('_')
    if (-not $safeBot) { $safeBot = "bot" }
    if (-not $safeOpp) { $safeOpp = "opp" }
    return "{0}-vs-{1}" -f $safeBot, $safeOpp
}

function Get-SeriesTimestamp {
    param([string]$Configured)
    if ($Configured) { return $Configured }
    return [datetime]::UtcNow.ToString("yyyyMMdd_HHmmss")
}

function Stop-SeriesClientLeftovers {
    param(
        [string]$Type,
        [string]$NativeExePath
    )
    # Best-effort cleanup between games / after crash-timeout. Never throws.
    try {
        if ($Type -eq "JavaJar") {
            $javas = @(Get-Process -Name "java" -ErrorAction SilentlyContinue)
            foreach ($p in $javas) {
                Write-Host ("Series cleanup: stopping java PID={0}" -f $p.Id)
                try { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue } catch { }
            }
        }
        elseif ($Type -eq "NativeExe" -and $NativeExePath) {
            $leaf = [System.IO.Path]::GetFileNameWithoutExtension($NativeExePath)
            if (-not $leaf) { return }
            # Do not kill the host shell itself.
            $shells = @("pwsh", "powershell", "cmd", "bash", "zsh", "sh")
            if ($shells -contains $leaf.ToLowerInvariant()) {
                Write-Host "Series cleanup: skipping host shell '$leaf'"
                return
            }
            $procs = @(Get-Process -Name $leaf -ErrorAction SilentlyContinue)
            foreach ($p in $procs) {
                Write-Host ("Series cleanup: stopping {0} PID={1}" -f $leaf, $p.Id)
                try { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue } catch { }
            }
        }
    }
    catch {
        Write-Host ("Series cleanup warning: {0}" -f $_.Exception.Message) -ForegroundColor Yellow
    }
}

function ConvertFrom-HistoryCsvRow {
    param([string]$HeaderLine, [string]$DataLine)
    if (-not $HeaderLine -or -not $DataLine) { return $null }
    # Simple CSV split that respects quoted fields.
    function Split-CsvLine([string]$Line) {
        $fields = [System.Collections.Generic.List[string]]::new()
        $sb = New-Object System.Text.StringBuilder
        $inQuotes = $false
        for ($i = 0; $i -lt $Line.Length; $i++) {
            $ch = $Line[$i]
            if ($ch -eq '"') {
                if ($inQuotes -and ($i + 1) -lt $Line.Length -and $Line[$i + 1] -eq '"') {
                    [void]$sb.Append('"')
                    $i++
                }
                else {
                    $inQuotes = -not $inQuotes
                }
            }
            elseif ($ch -eq ',' -and -not $inQuotes) {
                $fields.Add($sb.ToString()) | Out-Null
                [void]$sb.Clear()
            }
            else {
                [void]$sb.Append($ch)
            }
        }
        $fields.Add($sb.ToString()) | Out-Null
        return @($fields)
    }
    $headers = Split-CsvLine $HeaderLine
    $values = Split-CsvLine $DataLine
    $map = @{}
    for ($i = 0; $i -lt $headers.Count; $i++) {
        $map[$headers[$i]] = if ($i -lt $values.Count) { $values[$i] } else { "" }
    }

    $durationMinutes = $null
    $durationFrames = $null
    $apm = $null
    $dedup = $null
    $packets = $null
    $ingress = $null
    $deduped = $null
    if ($map["duration_minutes"] -ne "") {
        $tmp = 0.0
        if ([double]::TryParse($map["duration_minutes"], [ref]$tmp)) { $durationMinutes = $tmp }
    }
    if ($map["duration_frames"] -ne "") {
        $tmpI = 0
        if ([int]::TryParse($map["duration_frames"], [ref]$tmpI)) { $durationFrames = $tmpI }
    }
    if ($map["bridge_apm_est"] -ne "") {
        $tmp = 0.0
        if ([double]::TryParse($map["bridge_apm_est"], [ref]$tmp)) { $apm = $tmp }
    }
    if ($map["dedup_ratio_pct"] -ne "") {
        $tmp = 0.0
        if ([double]::TryParse($map["dedup_ratio_pct"], [ref]$tmp)) { $dedup = $tmp }
    }
    if ($map["packets_submitted"] -ne "") {
        $tmpL = 0L
        if ([long]::TryParse($map["packets_submitted"], [ref]$tmpL)) { $packets = $tmpL }
    }
    if ($map["ingress"] -ne "") {
        $tmpL = 0L
        if ([long]::TryParse($map["ingress"], [ref]$tmpL)) { $ingress = $tmpL }
    }
    if ($map["deduped"] -ne "") {
        $tmpL = 0L
        if ([long]::TryParse($map["deduped"], [ref]$tmpL)) { $deduped = $tmpL }
    }

    return [pscustomobject]@{
        BotName           = $map["bot_name"]
        BotType           = $map["bot_type"]
        Result            = $map["result"]
        DurationFrames    = $durationFrames
        DurationMinutes   = $durationMinutes
        PacketsSubmitted  = $packets
        BridgeApmEstimate = $apm
        DedupRatioPct     = $dedup
        Ingress           = $ingress
        Deduped           = $deduped
        ReportFile        = $map["report_file"]
        BridgeLog         = $map["bridge_log"]
        Revision          = $map["revision"]
    }
}

function Invoke-ExportMatchStats {
    param(
        [string]$RepoRoot,
        [string]$BridgeLogPath,
        [string]$BridgeDirectory,
        [string]$ReportsDir,
        [string]$Name,
        [string]$Type,
        [string]$ExportScriptOverride,
        [string]$MatchTimestamp
    )

    $exportScript = if ($ExportScriptOverride) {
        $ExportScriptOverride
    }
    else {
        Join-Path (Join-Path $RepoRoot "scripts") "Export-MatchReport.ps1"
    }
    if (-not (Test-Path -LiteralPath $exportScript -PathType Leaf)) {
        Write-Host "Export-MatchReport.ps1 not found ($exportScript); skipping" -ForegroundColor Yellow
        return $null
    }

    $argList = [System.Collections.Generic.List[string]]::new()
    $argList.Add("-NoProfile") | Out-Null
    $argList.Add("-File") | Out-Null
    $argList.Add($exportScript) | Out-Null
    $argList.Add("-ReportsDirectory") | Out-Null
    $argList.Add($ReportsDir) | Out-Null
    $argList.Add("-BotName") | Out-Null
    $argList.Add($Name) | Out-Null
    $argList.Add("-BotType") | Out-Null
    $argList.Add($Type) | Out-Null
    if ($MatchTimestamp) {
        $argList.Add("-Timestamp") | Out-Null
        $argList.Add($MatchTimestamp) | Out-Null
    }
    if ($BridgeLogPath) {
        $argList.Add("-BridgeLog") | Out-Null
        $argList.Add($BridgeLogPath) | Out-Null
    }
    elseif ($BridgeDirectory) {
        $argList.Add("-BridgeDir") | Out-Null
        $argList.Add($BridgeDirectory) | Out-Null
    }

    $historyPath = Join-Path $ReportsDir "history.csv"
    $beforeLines = 0
    if (Test-Path -LiteralPath $historyPath -PathType Leaf) {
        $beforeLines = @(Get-Content -LiteralPath $historyPath).Count
    }

    try {
        Write-Host "Exporting match report..."
        $output = & pwsh @argList 2>&1
        $code = $LASTEXITCODE
        if ($code -ne 0) {
            Write-Host ("Export-MatchReport exited {0} (non-fatal)" -f $code) -ForegroundColor Yellow
            if ($output) { Write-Host ($output | Out-String) }
            return $null
        }

        # Prefer history.csv (stable across process boundary); PassThru objects don't serialize cleanly via -File.
        if (-not (Test-Path -LiteralPath $historyPath -PathType Leaf)) {
            Write-Host "history.csv missing after export" -ForegroundColor Yellow
            return $null
        }
        $lines = @(Get-Content -LiteralPath $historyPath)
        if ($lines.Count -lt 2) {
            Write-Host "history.csv has no data rows after export" -ForegroundColor Yellow
            return $null
        }
        if ($lines.Count -le $beforeLines -and $beforeLines -gt 0) {
            Write-Host "history.csv did not grow after export" -ForegroundColor Yellow
        }
        $header = $lines[0]
        $last = $lines[$lines.Count - 1]
        # Prefer the row matching this match timestamp when present.
        if ($MatchTimestamp) {
            $needle = "match_$MatchTimestamp.md"
            $hit = @($lines | Select-Object -Skip 1 | Where-Object { $_ -like "*$needle*" } | Select-Object -Last 1)
            if ($hit.Count -gt 0) { $last = $hit[0] }
        }
        return ConvertFrom-HistoryCsvRow -HeaderLine $header -DataLine $last
    }
    catch {
        Write-Host ("Export-MatchReport failed (non-fatal): {0}" -f $_.Exception.Message) -ForegroundColor Yellow
        return $null
    }
}

function Invoke-StartRemasterBotOnce {
    param(
        [string]$RepoRoot,
        [hashtable]$LauncherParams,
        [string]$StartScriptOverride,
        [int]$TimeoutMs
    )

    $startScript = if ($StartScriptOverride) {
        $StartScriptOverride
    }
    else {
        Join-Path (Join-Path $RepoRoot "scripts") "Start-RemasterBot.ps1"
    }
    if (-not (Test-Path -LiteralPath $startScript -PathType Leaf)) {
        return [pscustomobject]@{
            Ok         = $false
            ExitCode   = 2
            TimedOut   = $false
            Crashed    = $true
            Message    = "Start-RemasterBot.ps1 not found: $startScript"
            DurationMs = 0
        }
    }

    $argList = [System.Collections.Generic.List[string]]::new()
    $argList.Add("-NoProfile") | Out-Null
    $argList.Add("-File") | Out-Null
    $argList.Add($startScript) | Out-Null

    foreach ($key in ($LauncherParams.Keys | Sort-Object)) {
        $val = $LauncherParams[$key]
        if ($null -eq $val) { continue }
        if ($val -is [System.Management.Automation.SwitchParameter]) {
            if ($val.IsPresent) {
                $argList.Add("-$key") | Out-Null
            }
            continue
        }
        if ($val -is [bool]) {
            if ($val) { $argList.Add("-$key") | Out-Null }
            continue
        }
        if ($val -is [System.Array]) {
            if (@($val).Count -eq 0) { continue }
            $argList.Add("-$key") | Out-Null
            foreach ($v in $val) { $argList.Add([string]$v) | Out-Null }
            continue
        }
        if (($val -is [string]) -and ($val -eq "")) { continue }
        if (($val -is [int] -or $val -is [long]) -and $val -eq 0 -and $key -match '^Test') {
            # Skip zero test overrides (means "not set").
            continue
        }
        $argList.Add("-$key") | Out-Null
        $argList.Add([string]$val) | Out-Null
    }

    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = (Get-Command pwsh).Source
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true
    $psi.WorkingDirectory = $RepoRoot
    foreach ($a in $argList) {
        [void]$psi.ArgumentList.Add($a)
    }

    $proc = New-Object System.Diagnostics.Process
    $proc.StartInfo = $psi
    $stdoutBuilder = New-Object System.Text.StringBuilder
    $stderrBuilder = New-Object System.Text.StringBuilder
    $outHandler = {
        if (-not [string]::IsNullOrEmpty($EventArgs.Data)) {
            [void]$Event.MessageData.AppendLine($EventArgs.Data)
            Write-Host $EventArgs.Data
        }
    }
    $errHandler = {
        if (-not [string]::IsNullOrEmpty($EventArgs.Data)) {
            [void]$Event.MessageData.AppendLine($EventArgs.Data)
            [Console]::Error.WriteLine($EventArgs.Data)
        }
    }
    $outEvent = Register-ObjectEvent -InputObject $proc -EventName OutputDataReceived -Action $outHandler -MessageData $stdoutBuilder
    $errEvent = Register-ObjectEvent -InputObject $proc -EventName ErrorDataReceived -Action $errHandler -MessageData $stderrBuilder

    try {
        [void]$proc.Start()
        $proc.BeginOutputReadLine()
        $proc.BeginErrorReadLine()

        $exited = $proc.WaitForExit($TimeoutMs)
        $timedOut = -not $exited
        if ($timedOut) {
            Write-Host ("Game timed out after {0}ms; killing Start-RemasterBot PID={1}" -f $TimeoutMs, $proc.Id) -ForegroundColor Yellow
            try {
                if (-not $proc.HasExited) {
                    $proc.Kill($true)
                }
            }
            catch {
                try { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue } catch { }
            }
            try { [void]$proc.WaitForExit(15000) } catch { }
        }
        else {
            # Drain async handlers briefly.
            try { [void]$proc.WaitForExit(2000) } catch { }
        }

        $exitCode = -1
        try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 }
        $sw.Stop()

        return [pscustomobject]@{
            Ok         = (-not $timedOut -and $exitCode -eq 0)
            ExitCode   = $exitCode
            TimedOut   = $timedOut
            Crashed    = (-not $timedOut -and $exitCode -ne 0)
            Message    = if ($timedOut) { "timeout" } elseif ($exitCode -eq 0) { "ok" } else { "exit $exitCode" }
            DurationMs = [int]$sw.ElapsedMilliseconds
            StdOut     = $stdoutBuilder.ToString()
            StdErr     = $stderrBuilder.ToString()
        }
    }
    finally {
        Unregister-Event -SourceIdentifier $outEvent.Name -ErrorAction SilentlyContinue
        Unregister-Event -SourceIdentifier $errEvent.Name -ErrorAction SilentlyContinue
        if ($outEvent) { Remove-Job -Id $outEvent.Id -Force -ErrorAction SilentlyContinue }
        if ($errEvent) { Remove-Job -Id $errEvent.Id -Force -ErrorAction SilentlyContinue }
        try { $proc.Dispose() } catch { }
    }
}

function New-GameRecord {
    param(
        [int]$Index,
        [string]$Status,
        [object]$Stats,
        [string]$LaunchMessage,
        [bool]$TimedOut,
        [bool]$Crashed,
        [int]$LaunchDurationMs,
        [string]$MatchReport
    )

    $result = "incomplete"
    if ($Status -eq "completed" -and $null -ne $Stats -and $Stats.Result) {
        $result = [string]$Stats.Result
        if ($result -eq "unknown") { $result = "incomplete" }
    }
    elseif ($Status -eq "timeout") {
        $result = "incomplete"
    }
    elseif ($Status -eq "crash") {
        $result = "incomplete"
    }
    elseif ($Status -eq "skipped") {
        $result = "incomplete"
    }

    $durationMin = $null
    $durationFrames = $null
    $apm = $null
    $dedup = $null
    $packets = $null
    if ($null -ne $Stats) {
        if ($null -ne $Stats.DurationMinutes) { $durationMin = [double]$Stats.DurationMinutes }
        if ($null -ne $Stats.DurationFrames) { $durationFrames = [int]$Stats.DurationFrames }
        if ($null -ne $Stats.BridgeApmEstimate) { $apm = [double]$Stats.BridgeApmEstimate }
        if ($null -ne $Stats.DedupRatioPct) { $dedup = [double]$Stats.DedupRatioPct }
        if ($null -ne $Stats.PacketsSubmitted) { $packets = [long]$Stats.PacketsSubmitted }
        if ($Stats.Result -eq "win" -or $Stats.Result -eq "loss") {
            $result = [string]$Stats.Result
        }
    }

    return [pscustomobject]@{
        Game              = $Index
        Status            = $Status
        Result            = $result
        DurationMinutes   = $durationMin
        DurationFrames    = $durationFrames
        BridgeApmEstimate = $apm
        DedupRatioPct     = $dedup
        PacketsSubmitted  = $packets
        TimedOut          = $TimedOut
        Crashed           = $Crashed
        LaunchDurationMs  = $LaunchDurationMs
        LaunchMessage     = $LaunchMessage
        MatchReport       = $MatchReport
    }
}

function Build-SeriesSummary {
    param(
        [string]$Name,
        [string]$Bot,
        [string]$BotTypeValue,
        [string]$Race,
        [string]$Opp,
        [string]$OppRace,
        [int]$PlannedGames,
        [System.Collections.IEnumerable]$GameRecords,
        [string]$Ts,
        [datetime]$StartedUtc,
        [datetime]$EndedUtc
    )

    $games = @($GameRecords)
    $wins = @($games | Where-Object { $_.Result -eq "win" }).Count
    $losses = @($games | Where-Object { $_.Result -eq "loss" }).Count
    $incomplete = @($games | Where-Object { $_.Result -ne "win" -and $_.Result -ne "loss" }).Count
    $played = @($games | Where-Object { $_.Status -ne "skipped" }).Count

    $durations = @($games | Where-Object { $null -ne $_.DurationMinutes } | ForEach-Object { [double]$_.DurationMinutes })
    $apms = @($games | Where-Object { $null -ne $_.BridgeApmEstimate } | ForEach-Object { [double]$_.BridgeApmEstimate })
    $dedups = @($games | Where-Object { $null -ne $_.DedupRatioPct } | ForEach-Object { [double]$_.DedupRatioPct })

    $avgDuration = if ($durations.Count -gt 0) { [Math]::Round(($durations | Measure-Object -Average).Average, 3) } else { $null }
    $avgApm = if ($apms.Count -gt 0) { [Math]::Round(($apms | Measure-Object -Average).Average, 1) } else { $null }
    $maxApm = if ($apms.Count -gt 0) { [Math]::Round(($apms | Measure-Object -Maximum).Maximum, 1) } else { $null }
    $avgDedup = if ($dedups.Count -gt 0) { [Math]::Round(($dedups | Measure-Object -Average).Average, 2) } else { $null }

    return [pscustomobject]@{
        SeriesName        = $Name
        GeneratedAtUtc    = $EndedUtc.ToString("yyyy-MM-ddTHH:mm:ssZ")
        StartedAtUtc      = $StartedUtc.ToString("yyyy-MM-ddTHH:mm:ssZ")
        EndedAtUtc        = $EndedUtc.ToString("yyyy-MM-ddTHH:mm:ssZ")
        Timestamp         = $Ts
        Scenario          = [pscustomobject]@{
            BotName       = $Bot
            BotType       = $BotTypeValue
            BotRace       = $Race
            Opponent      = $Opp
            OpponentRace  = $OppRace
            Description   = ("{0} ({1}) vs {2} ({3})" -f $Bot, $Race, $Opp, $OppRace)
        }
        PlannedGames      = $PlannedGames
        CompletedGames    = $played
        Wins              = $wins
        Losses            = $losses
        Incomplete        = $incomplete
        AvgDurationMinutes = $avgDuration
        AvgBridgeApm      = $avgApm
        MaxBridgeApm      = $maxApm
        AvgDedupRatioPct  = $avgDedup
        Games             = $games
    }
}

function Write-SeriesReports {
    param(
        $Summary,
        [string]$ReportsDir,
        [string]$Ts
    )

    $stem = "series_$Ts"
    $mdPath = Join-Path $ReportsDir "$stem.md"
    $jsonPath = Join-Path $ReportsDir "$stem.json"

    $avgDur = if ($null -eq $Summary.AvgDurationMinutes) { "n/a" } else { [string]$Summary.AvgDurationMinutes }
    $avgApm = if ($null -eq $Summary.AvgBridgeApm) { "n/a" } else { [string]$Summary.AvgBridgeApm }
    $maxApm = if ($null -eq $Summary.MaxBridgeApm) { "n/a" } else { [string]$Summary.MaxBridgeApm }
    $avgDedup = if ($null -eq $Summary.AvgDedupRatioPct) { "n/a" } else { "{0}%" -f $Summary.AvgDedupRatioPct }

    $rows = @()
    foreach ($g in @($Summary.Games)) {
        $dur = if ($null -eq $g.DurationMinutes) { "n/a" } else { [string]$g.DurationMinutes }
        $apm = if ($null -eq $g.BridgeApmEstimate) { "n/a" } else { [string]$g.BridgeApmEstimate }
        $ded = if ($null -eq $g.DedupRatioPct) { "n/a" } else { "{0}%" -f $g.DedupRatioPct }
        $frames = if ($null -eq $g.DurationFrames) { "n/a" } else { [string]$g.DurationFrames }
        $rows += ("| {0} | {1} | {2} | {3} | {4} | {5} | {6} |" -f `
            $g.Game, $g.Status, $g.Result, $frames, $dur, $apm, $ded)
    }
    if ($rows.Count -eq 0) {
        $rows += "| — | — | — | — | — | — | — |"
    }

    $md = @"
# Series report — $($Summary.SeriesName)

| Field | Value |
|---|---|
| Generated (UTC) | $($Summary.GeneratedAtUtc) |
| Series | $($Summary.SeriesName) |
| Scenario | $($Summary.Scenario.Description) |
| BotType | $($Summary.Scenario.BotType) |
| Planned games | $($Summary.PlannedGames) |
| Recorded games | $($Summary.CompletedGames) |
| Wins | $($Summary.Wins) |
| Losses | $($Summary.Losses) |
| Incomplete | $($Summary.Incomplete) |
| Avg duration (min) | $avgDur |
| Avg bridge APM | $avgApm |
| Max bridge APM | $maxApm |
| Avg dedup ratio | $avgDedup |
| Started (UTC) | $($Summary.StartedAtUtc) |
| Ended (UTC) | $($Summary.EndedAtUtc) |

## Per-game

| # | Status | Result | Frames | Duration (min) | Bridge APM | Dedup |
|---:|---|---|---:|---:|---:|---:|
$($rows -join "`n")

## Notes

- Default scenario metadata: PurpleWave (Protoss) vs Computer (Terran). Lobby race/opponent setup is operator-side.
- Incomplete covers timeout, crash, missing ``match_end.winner``, skipped remaining games after Ctrl+C, and unknown export.
- Bridge APM / dedup come from ``Export-MatchReport.ps1`` parsing of ``bridge.log``.
"@
    Set-Content -LiteralPath $mdPath -Value $md.TrimEnd() -Encoding utf8

    # Depth enough for nested Scenario + Games.
    $json = $Summary | ConvertTo-Json -Depth 8
    Set-Content -LiteralPath $jsonPath -Value $json -Encoding utf8

    Write-Host "Wrote $mdPath"
    Write-Host "Wrote $jsonPath"
    return [pscustomobject]@{ Markdown = $mdPath; Json = $jsonPath }
}

function Complete-Series {
    param(
        [string]$Reason
    )
    if ($script:seriesFinalized) { return }
    $script:seriesFinalized = $true
    Write-Host ("Finalizing series report ({0})..." -f $Reason)

    $ended = [datetime]::UtcNow
    $summary = Build-SeriesSummary `
        -Name $script:seriesNameResolved `
        -Bot $BotName `
        -BotTypeValue $BotType `
        -Race $BotRace `
        -Opp $Opponent `
        -OppRace $OpponentRace `
        -PlannedGames $Games `
        -GameRecords $script:seriesGames `
        -Ts $script:seriesTs `
        -StartedUtc $script:seriesStartedUtc `
        -EndedUtc $ended

    $paths = Write-SeriesReports -Summary $summary -ReportsDir $script:reportsDirResolved -Ts $script:seriesTs
    $script:seriesSummary = $summary
    $script:seriesPaths = $paths
}

# --- main ---

if (-not (Get-Command pwsh -ErrorAction SilentlyContinue)) {
    Write-ErrExit -Code 1 -Message "pwsh not found on PATH (PowerShell 7+ required)."
}

$startBotPath = if ($TestStartBotScript) { $TestStartBotScript } else {
    Join-Path (Join-Path $repoRoot "scripts") "Start-RemasterBot.ps1"
}
$exportPath = if ($TestExportReportScript) { $TestExportReportScript } else {
    Join-Path (Join-Path $repoRoot "scripts") "Export-MatchReport.ps1"
}

if (-not $WhatIf) {
    if (-not (Test-Path -LiteralPath $startBotPath -PathType Leaf)) {
        Write-ErrExit -Code 2 -Message ("Start-RemasterBot.ps1 missing ({0}). Merge or stack after PR #24." -f $startBotPath)
    }
}
if (-not (Test-Path -LiteralPath $exportPath -PathType Leaf) -and @($MockBridgeLogs).Count -gt 0) {
    Write-ErrExit -Code 2 -Message ("Export-MatchReport.ps1 missing ({0}). Merge or stack after PR #24." -f $exportPath)
}

$script:reportsDirResolved = Resolve-ReportsDir -Configured $ReportsDirectory -RepoRoot $repoRoot
$script:seriesNameResolved = Resolve-SeriesName -Configured $SeriesName -Bot $BotName -Opp $Opponent
$script:seriesTs = Get-SeriesTimestamp -Configured $Timestamp
$script:seriesStartedUtc = [datetime]::UtcNow
$timeoutMs = [int](($MaxGameMinutes * 60 * 1000) + $TimeoutGraceMs)

Write-Host ("Series '{0}' — {1} ({2}) vs {3} ({4}) × {5} games; MaxGameMinutes={6}; BotType={7}" -f `
    $script:seriesNameResolved, $BotName, $BotRace, $Opponent, $OpponentRace, $Games, $MaxGameMinutes, $BotType)
Write-Host ("Reports → {0} (series_{1}.md/.json)" -f $script:reportsDirResolved, $script:seriesTs)
if ($WhatIf) {
    Write-Host "WhatIf: Start-RemasterBot will NOT be invoked."
}

try {
    [Console]::TreatControlCAsInput = $false
}
catch { }

$null = Register-EngineEvent -SourceIdentifier ConsoleBreak -Action {
    $script:seriesAbort = $true
} -ErrorAction SilentlyContinue

# Ctrl+C via trap (works for interactive + many hosts)
trap [System.Management.Automation.PipelineStoppedException] {
    $script:seriesAbort = $true
    Complete-Series -Reason "Ctrl+C / pipeline stop"
    break
}

try {
    # Normalize MockBridgeLogs: pwsh -File often receives arrays poorly, so also
    # accept a single semicolon/comma-separated string.
    $mockLogs = [System.Collections.Generic.List[string]]::new()
    foreach ($entry in @($MockBridgeLogs)) {
        if (-not $entry) { continue }
        $parts = @([regex]::Split([string]$entry, '[;,]') | ForEach-Object { $_.Trim() } | Where-Object { $_ })
        foreach ($p in $parts) { $mockLogs.Add($p) | Out-Null }
    }
    $mockLogs = @($mockLogs)

    # Aggregate-only (-WhatIf or MockBridgeLogs without launcher Test* overrides):
    # each mock log is one game (cap at -Games). WhatIf without mocks → skipped rows.
    $iterations = $Games
    $aggregateMode = $WhatIf -or ($mockLogs.Count -gt 0 -and $TestStarCraftPid -eq 0 -and -not $TestRemasterScript)
    if ($aggregateMode -and $mockLogs.Count -gt 0) {
        $iterations = [Math]::Min($Games, $mockLogs.Count)
        if ($mockLogs.Count -gt $Games) {
            Write-Host ("Aggregate: using first {0} of {1} MockBridgeLogs" -f $Games, $mockLogs.Count)
        }
    }

    for ($i = 1; $i -le $iterations; $i++) {
        if ($script:seriesAbort) {
            Write-Host "Abort requested; stopping before game $i"
            break
        }

        Write-Host ""
        Write-Host ("===== Series game {0}/{1} =====" -f $i, $Games)

        $status = "completed"
        $timedOut = $false
        $crashed = $false
        $launchMsg = ""
        $launchMs = 0
        $stats = $null
        $matchTs = "{0}_g{1:D2}" -f $script:seriesTs, $i
        $bridgeLogForExport = ""

        $aggregateOnly = $WhatIf -or ($mockLogs.Count -gt 0 -and $TestStarCraftPid -eq 0 -and -not $TestRemasterScript)

        if ($WhatIf -and $mockLogs.Count -eq 0) {
            $status = "skipped"
            $launchMsg = "WhatIf (no MockBridgeLogs)"
            $rec = New-GameRecord -Index $i -Status $status -Stats $null `
                -LaunchMessage $launchMsg -TimedOut $false -Crashed $false `
                -LaunchDurationMs 0 -MatchReport ""
            $script:seriesGames.Add($rec) | Out-Null
            continue
        }

        if ($aggregateOnly) {
            $logRel = $mockLogs[[Math]::Min($i - 1, $mockLogs.Count - 1)]
            $logPath = $logRel
            if (-not [System.IO.Path]::IsPathRooted($logPath)) {
                $logPath = Join-Path $repoRoot $logRel
            }
            if (-not (Test-Path -LiteralPath $logPath -PathType Leaf)) {
                Write-Host ("Mock bridge log missing: {0}" -f $logPath) -ForegroundColor Yellow
                $status = "crash"
                $crashed = $true
                $launchMsg = "missing mock log"
            }
            else {
                $bridgeLogForExport = (Resolve-Path -LiteralPath $logPath).Path
                $launchMsg = $(if ($WhatIf) { "WhatIf mock-log" } else { "mock-log aggregate" })
                Write-Host ("Aggregate from {0}" -f $bridgeLogForExport)
            }
        }
        else {
            # Live / MOCK launcher path
            $launcher = @{
                BotType                 = $BotType
                BotName                 = $BotName
                BridgeDir               = $BridgeDir
                GameWorkingDirectory    = $GameWorkingDirectory
                JavaPath                = $JavaPath
                JarPath                 = $JarPath
                JavaArgs                = $JavaArgs
                ClientScript            = $ClientScript
                ExePath                 = $ExePath
                ExeArgs                 = $ExeArgs
                PurpleWaveDir           = $PurpleWaveDir
                LogDirectory            = $LogDirectory
                ReportsDirectory        = $script:reportsDirResolved
                StarCraftStartTimeoutMs = $StarCraftStartTimeoutMs
                AutoAttachDelaySeconds  = $AutoAttachDelaySeconds
                SingleMatch             = $true
                SkipMatchReport         = $true
                Force                   = [bool]$Force
                SkipAttach              = [bool]$SkipAttach
                WaitForEnter            = [bool]$WaitForEnter
                SkipMenuPrompt          = [bool]$SkipMenuPrompt
                SyncRemasterScript      = [bool]$SyncRemasterScript
            }
            if ($TestStarCraftPid -gt 0) { $launcher["TestStarCraftPid"] = $TestStarCraftPid }
            if ($TestRemasterScript) { $launcher["TestRemasterScript"] = $TestRemasterScript }
            if ($TestNativeBridgeScript) { $launcher["TestNativeBridgeScript"] = $TestNativeBridgeScript }
            if ($TestStarCraftExe) { $launcher["TestStarCraftExe"] = $TestStarCraftExe }
            if ($TestExportReportScript) { $launcher["TestExportReportScript"] = $TestExportReportScript }

            $launch = Invoke-StartRemasterBotOnce `
                -RepoRoot $repoRoot `
                -LauncherParams $launcher `
                -StartScriptOverride $TestStartBotScript `
                -TimeoutMs $timeoutMs
            $launchMs = [int]$launch.DurationMs
            $launchMsg = [string]$launch.Message
            $timedOut = [bool]$launch.TimedOut
            $crashed = [bool]$launch.Crashed

            if ($timedOut) {
                $status = "timeout"
                Stop-SeriesClientLeftovers -Type $BotType -NativeExePath $ExePath
            }
            elseif ($crashed) {
                $status = "crash"
                Stop-SeriesClientLeftovers -Type $BotType -NativeExePath $ExePath
            }

            if ($BridgeDir) {
                $candidate = $BridgeDir
                if (-not [System.IO.Path]::IsPathRooted($candidate)) {
                    $candidate = Join-Path $repoRoot $BridgeDir
                }
                $logCandidate = Join-Path $candidate "bridge.log"
                if (Test-Path -LiteralPath $logCandidate -PathType Leaf) {
                    $bridgeLogForExport = $logCandidate
                }
            }
            if (-not $bridgeLogForExport -and $mockLogs.Count -ge $i) {
                # Optional: after a MOCK launcher run, allow injecting a fixture log by index.
                $logRel = $mockLogs[$i - 1]
                $logPath = $logRel
                if (-not [System.IO.Path]::IsPathRooted($logPath)) {
                    $logPath = Join-Path $repoRoot $logRel
                }
                if (Test-Path -LiteralPath $logPath -PathType Leaf) {
                    $bridgeLogForExport = (Resolve-Path -LiteralPath $logPath).Path
                }
            }
        }

        if ($bridgeLogForExport -or $BridgeDir) {
            $stats = Invoke-ExportMatchStats `
                -RepoRoot $repoRoot `
                -BridgeLogPath $bridgeLogForExport `
                -BridgeDirectory $BridgeDir `
                -ReportsDir $script:reportsDirResolved `
                -Name $BotName `
                -Type $BotType `
                -ExportScriptOverride $TestExportReportScript `
                -MatchTimestamp $matchTs
        }

        # If export succeeded with win/loss, keep status completed even after soft crash codes.
        if ($null -ne $stats -and ($stats.Result -eq "win" -or $stats.Result -eq "loss")) {
            if ($status -eq "crash" -and -not $timedOut) {
                # Client non-zero but match_end present — count as completed.
                $status = "completed"
            }
        }
        elseif ($null -eq $stats -and $status -eq "completed") {
            $status = "incomplete"
        }

        $matchReportName = if ($null -ne $stats) { "match_$matchTs.md" } else { "" }
        $rec = New-GameRecord -Index $i -Status $status -Stats $stats `
            -LaunchMessage $launchMsg -TimedOut $timedOut -Crashed $crashed `
            -LaunchDurationMs $launchMs -MatchReport $matchReportName
        # Normalize status label for incomplete exports
        if ($rec.Result -eq "incomplete" -and $rec.Status -eq "completed") {
            $rec.Status = "incomplete"
        }
        $script:seriesGames.Add($rec) | Out-Null
        Write-Host ("Game {0} → status={1} result={2}" -f $i, $rec.Status, $rec.Result)

        if ($script:seriesAbort) { break }
    }

    # Mark remaining planned games as skipped when aborted early.
    if ($script:seriesAbort -or $script:seriesGames.Count -lt $Games) {
        for ($j = $script:seriesGames.Count + 1; $j -le $Games; $j++) {
            $rec = New-GameRecord -Index $j -Status "skipped" -Stats $null `
                -LaunchMessage "not started" -TimedOut $false -Crashed $false `
                -LaunchDurationMs 0 -MatchReport ""
            $script:seriesGames.Add($rec) | Out-Null
        }
    }
}
finally {
    Complete-Series -Reason $(if ($script:seriesAbort) { "abort" } else { "end" })
}

$summary = $script:seriesSummary
Write-Host ""
Write-Host ("Series done: W={0} L={1} Incomplete={2} avgDur={3} avgAPM={4} maxAPM={5} avgDedup={6}" -f `
    $summary.Wins, $summary.Losses, $summary.Incomplete, `
    $(if ($null -eq $summary.AvgDurationMinutes) { "n/a" } else { $summary.AvgDurationMinutes }), `
    $(if ($null -eq $summary.AvgBridgeApm) { "n/a" } else { $summary.AvgBridgeApm }), `
    $(if ($null -eq $summary.MaxBridgeApm) { "n/a" } else { $summary.MaxBridgeApm }), `
    $(if ($null -eq $summary.AvgDedupRatioPct) { "n/a" } else { $summary.AvgDedupRatioPct }))

# Exit 0 for completed series; 1 if aborted; 3 if all incomplete with crashes/timeouts.
if ($script:seriesAbort) { exit 1 }
$hardFails = @($script:seriesGames | Where-Object { $_.TimedOut -or $_.Crashed }).Count
$decisive = $summary.Wins + $summary.Losses
if ($decisive -eq 0 -and $hardFails -gt 0 -and -not $WhatIf) { exit 3 }
exit 0
