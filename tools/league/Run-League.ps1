#Requires -Version 7.0
<#
.SYNOPSIS
  Run a round-robin Remaster bot league (demo / WhatIf / live SingleMatch).

.DESCRIPTION
  Offline league runner under tools/league/.
  -Demo      → python league_engine.py --demo (4 bots × 20 games/pairing → json/csv/html)
  -WhatIf    → print schedule only (no Start-RemasterBot, no reports)
  otherwise  → emit schedule from config.json, invoke scripts/Start-RemasterBot.ps1
               -SingleMatch per row, append results JSONL, then aggregate reports

  Live SCR is operator-side only. Cloud agents use -Demo / -WhatIf.

.EXAMPLE
  pwsh -NoProfile -File tools/league/Run-League.ps1 -Demo

.EXAMPLE
  pwsh -NoProfile -File tools/league/Run-League.ps1 -WhatIf

.EXAMPLE
  pwsh -NoProfile -File tools/league/Run-League.ps1 -Config tools/league/config.json -Force
#>
[CmdletBinding()]
param(
    [switch]$Demo,
    [switch]$WhatIf,
    [string]$Config = "",
    [string]$OutputDir = "reports/league",
    [string]$RepoRoot = "",
    [int]$Seed = 42,

    # --- Forwarded to Start-RemasterBot (live path) ---
    [string]$BridgeDir = "",
    [string]$GameWorkingDirectory = "C:\Program Files (x86)\StarCraft\x86",
    [string]$JavaPath = "",
    [string]$LogDirectory = "logs",
    [string]$ReportsDirectory = "reports",
    [switch]$Force,
    [switch]$SkipAttach,
    [switch]$SkipMatchReport,
    [ValidateRange(1000, 600000)]
    [int]$StarCraftStartTimeoutMs = 180000,
    [ValidateRange(0, 600)]
    [int]$AutoAttachDelaySeconds = 8,
    [ValidateRange(1, 600)]
    [int]$MaxGameMinutes = 45,

    # --- Test / offline stubs ---
    [string]$TestStartBotScript = "",
    [int]$TestStarCraftPid = 0,
    [string]$TestRemasterScript = "",
    [string]$TestNativeBridgeScript = "",
    [string]$TestStarCraftExe = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$here = $PSScriptRoot
$engine = Join-Path $here "league_engine.py"
if (-not (Test-Path -LiteralPath $engine -PathType Leaf)) {
    throw "league_engine.py not found at $engine"
}

if (-not $RepoRoot) {
    $RepoRoot = Split-Path -Parent (Split-Path -Parent $here)
}
if (-not $Config) {
    $Config = Join-Path $here "config.json"
}

function Resolve-Python {
    foreach ($name in @("python", "python3", "py")) {
        $cmd = Get-Command $name -ErrorAction SilentlyContinue
        if ($null -ne $cmd) { return $cmd.Source }
    }
    throw "Python not found on PATH (need python/python3/py)."
}

function Invoke-LeagueEngine {
    param(
        [string]$Python,
        [string[]]$Argv
    )
    Write-Host ("python {0}" -f ($Argv -join " "))
    & $Python @Argv
    return $LASTEXITCODE
}

$python = Resolve-Python

# --- Demo: fully offline synthetic league ---
if ($Demo) {
    $argv = @(
        $engine,
        "--demo",
        "--output-dir", $OutputDir,
        "--seed", "$Seed"
    )
    $code = Invoke-LeagueEngine -Python $python -Argv $argv
    exit $code
}

# --- WhatIf: schedule preview only ---
if ($WhatIf) {
    $argv = @(
        $engine,
        "--config", $Config,
        "--output-dir", $OutputDir,
        "--what-if"
    )
    $code = Invoke-LeagueEngine -Python $python -Argv $argv
    exit $code
}

# --- Live: schedule → Start-RemasterBot -SingleMatch → aggregate ---
$startBot = if ($TestStartBotScript) {
    $TestStartBotScript
}
else {
    Join-Path (Join-Path $RepoRoot "scripts") "Start-RemasterBot.ps1"
}
if (-not (Test-Path -LiteralPath $startBot -PathType Leaf)) {
    throw ("Start-RemasterBot.ps1 missing ({0}). Use -Demo / -WhatIf offline, or pass -TestStartBotScript." -f $startBot)
}

if (-not (Test-Path -LiteralPath $Config -PathType Leaf)) {
    throw "config not found: $Config"
}

# Resolve output dir under repo when relative.
$outDir = $OutputDir
if (-not [System.IO.Path]::IsPathRooted($outDir)) {
    $outDir = Join-Path $RepoRoot $OutputDir
}
if (-not (Test-Path -LiteralPath $outDir -PathType Container)) {
    New-Item -ItemType Directory -Path $outDir -Force | Out-Null
}

$emitCode = Invoke-LeagueEngine -Python $python -Argv @(
    $engine,
    "--config", $Config,
    "--output-dir", $outDir,
    "--emit-schedule"
)
if ($emitCode -ne 0) { exit $emitCode }

$schedulePath = Join-Path $outDir "schedule.json"
if (-not (Test-Path -LiteralPath $schedulePath -PathType Leaf)) {
    throw "schedule.json missing after --emit-schedule: $schedulePath"
}

$schedule = Get-Content -LiteralPath $schedulePath -Raw | ConvertFrom-Json
$botsById = @{}
foreach ($b in @($schedule.bots)) {
    $botsById[[string]$b.id] = $b
}

$resultsPath = Join-Path $outDir "results.jsonl"
if (Test-Path -LiteralPath $resultsPath -PathType Leaf) {
    Remove-Item -LiteralPath $resultsPath -Force
}

$timeoutMs = [int]($MaxGameMinutes * 60 * 1000)
$matches = @($schedule.matches)
Write-Host ("Live league: {0} matches from {1}" -f $matches.Count, $Config)

$index = 0
foreach ($m in $matches) {
    $index++
    $botA = $botsById[[string]$m.bot_a]
    $botB = $botsById[[string]$m.bot_b]
    if ($null -eq $botA -or $null -eq $botB) {
        throw "Unknown bot id in schedule row match_index=$($m.match_index)"
    }

    Write-Host ""
    Write-Host ("===== League match {0}/{1}: {2} vs {3} @ {4} =====" -f `
        $index, $matches.Count, $botA.name, $botB.name, $m.map_name)
    Write-Host ("Launching home bot via Start-RemasterBot -SingleMatch (opponent '{0}' is operator lobby-side)." -f $botB.name)

    $argList = [System.Collections.Generic.List[string]]::new()
    $argList.Add("-NoProfile") | Out-Null
    $argList.Add("-File") | Out-Null
    $argList.Add($startBot) | Out-Null
    $argList.Add("-BotType") | Out-Null
    $argList.Add([string]$botA.botType) | Out-Null
    $argList.Add("-BotName") | Out-Null
    $argList.Add([string]$botA.name) | Out-Null
    $argList.Add("-SingleMatch") | Out-Null
    $argList.Add("-GameWorkingDirectory") | Out-Null
    $argList.Add($GameWorkingDirectory) | Out-Null
    $argList.Add("-LogDirectory") | Out-Null
    $argList.Add($LogDirectory) | Out-Null
    $argList.Add("-ReportsDirectory") | Out-Null
    $argList.Add($ReportsDirectory) | Out-Null
    $argList.Add("-StarCraftStartTimeoutMs") | Out-Null
    $argList.Add("$StarCraftStartTimeoutMs") | Out-Null
    $argList.Add("-AutoAttachDelaySeconds") | Out-Null
    $argList.Add("$AutoAttachDelaySeconds") | Out-Null

    if ($BridgeDir) {
        $argList.Add("-BridgeDir") | Out-Null
        $argList.Add($BridgeDir) | Out-Null
    }
    if ($JavaPath) {
        $argList.Add("-JavaPath") | Out-Null
        $argList.Add($JavaPath) | Out-Null
    }
    if ($Force) { $argList.Add("-Force") | Out-Null }
    if ($SkipAttach) { $argList.Add("-SkipAttach") | Out-Null }
    if ($SkipMatchReport) { $argList.Add("-SkipMatchReport") | Out-Null }

    if ([string]$botA.botType -eq "JavaJar") {
        if ($botA.path) {
            $argList.Add("-JarPath") | Out-Null
            $argList.Add([string]$botA.path) | Out-Null
        }
        $javaArgs = @($botA.javaArgs)
        if ($javaArgs.Count -gt 0) {
            $argList.Add("-JavaArgs") | Out-Null
            foreach ($ja in $javaArgs) { $argList.Add([string]$ja) | Out-Null }
        }
    }
    else {
        if ($botA.path) {
            $argList.Add("-ExePath") | Out-Null
            $argList.Add([string]$botA.path) | Out-Null
        }
        $exeArgs = @($botA.exeArgs)
        if ($exeArgs.Count -gt 0) {
            $argList.Add("-ExeArgs") | Out-Null
            foreach ($ea in $exeArgs) { $argList.Add([string]$ea) | Out-Null }
        }
    }

    if ($TestStarCraftPid -gt 0) {
        $argList.Add("-TestStarCraftPid") | Out-Null
        $argList.Add("$TestStarCraftPid") | Out-Null
    }
    if ($TestRemasterScript) {
        $argList.Add("-TestRemasterScript") | Out-Null
        $argList.Add($TestRemasterScript) | Out-Null
    }
    if ($TestNativeBridgeScript) {
        $argList.Add("-TestNativeBridgeScript") | Out-Null
        $argList.Add($TestNativeBridgeScript) | Out-Null
    }
    if ($TestStarCraftExe) {
        $argList.Add("-TestStarCraftExe") | Out-Null
        $argList.Add($TestStarCraftExe) | Out-Null
    }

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
    $stdout = New-Object System.Text.StringBuilder
    $stderr = New-Object System.Text.StringBuilder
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
    $outEvent = Register-ObjectEvent -InputObject $proc -EventName OutputDataReceived -Action $outHandler -MessageData $stdout
    $errEvent = Register-ObjectEvent -InputObject $proc -EventName ErrorDataReceived -Action $errHandler -MessageData $stderr

    $status = "completed"
    $exitCode = -1
    try {
        [void]$proc.Start()
        $proc.BeginOutputReadLine()
        $proc.BeginErrorReadLine()
        $exited = $proc.WaitForExit($timeoutMs)
        if (-not $exited) {
            $status = "timeout"
            Write-Host ("Match timed out after {0}ms; killing PID={1}" -f $timeoutMs, $proc.Id) -ForegroundColor Yellow
            try { if (-not $proc.HasExited) { $proc.Kill($true) } } catch { }
            try { [void]$proc.WaitForExit(15000) } catch { }
        }
        else {
            try { [void]$proc.WaitForExit(2000) } catch { }
            try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 }
            if ($exitCode -ne 0) { $status = "crash" }
        }
    }
    finally {
        Unregister-Event -SourceIdentifier $outEvent.Name -ErrorAction SilentlyContinue
        Unregister-Event -SourceIdentifier $errEvent.Name -ErrorAction SilentlyContinue
        if ($outEvent) { Remove-Job -Id $outEvent.Id -Force -ErrorAction SilentlyContinue }
        if ($errEvent) { Remove-Job -Id $errEvent.Id -Force -ErrorAction SilentlyContinue }
        try { $proc.Dispose() } catch { }
    }

    # Live result placeholders: operator / Export-MatchReport can fill winner/APM later.
    # Without a parsed bridge result we record incomplete scores so aggregation still runs.
    $winner = "draw"
    $scoreA = 0.5
    $apmA = 0.0
    $apmB = 0.0
    $frames = 0
    if ($status -ne "completed") {
        $winner = "draw"
        $scoreA = 0.5
    }

    $row = [ordered]@{
        match_index      = [int]$m.match_index
        pairing_index    = [int]$m.pairing_index
        game_in_pairing  = [int]$m.game_in_pairing
        bot_a            = [string]$m.bot_a
        bot_b            = [string]$m.bot_b
        map_name         = [string]$m.map_name
        winner           = $winner
        score_a          = $scoreA
        duration_frames  = $frames
        apm_a            = $apmA
        apm_b            = $apmB
        status           = $status
        launch_exit_code = $exitCode
    }
    ($row | ConvertTo-Json -Compress) | Add-Content -LiteralPath $resultsPath -Encoding utf8
    Write-Host ("Match {0} → status={1}" -f $m.match_index, $status)
}

$aggCode = Invoke-LeagueEngine -Python $python -Argv @(
    $engine,
    "--config", $Config,
    "--output-dir", $outDir,
    "--results", $resultsPath
)
exit $aggCode
