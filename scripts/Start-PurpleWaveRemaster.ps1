#Requires -Version 7.0
<#
.SYNOPSIS
  One-click PurpleWave Remaster launch (compat wrapper around Start-RemasterBot.ps1).

.DESCRIPTION
  Thin compatibility wrapper that forwards to scripts/Start-RemasterBot.ps1 with
  -BotType JavaJar. Auto-syncs Run-Remaster.ps1 from this repo into PurpleWaveDir\scripts
  when needed (no manual Copy-Item). Prefer Start-RemasterBot.ps1 for non-PurpleWave
  clients (krasi0, Monster, Simplicity, …).

  PowerShell 7+ helper that:
    1) Stops leftover java (prior Probe/PW) when -Force; otherwise warns and exits if java is found.
    2) Detects StarCraft. If none, Start-Process (Join-Path GameWorkingDirectory StarCraft.exe)
       -ArgumentList "-launch" (not Battle.net). Then (default) polls until StarCraft.exe exists
       AND MainWindowHandle -ne 0, waits -AutoAttachDelaySeconds (default 8), and continues.
       Pass -WaitForEnter for the old manual "press Enter at remaster menu" prompt after auto-start.
       -SkipMenuPrompt skips Enter when -WaitForEnter is set, and skips window-ready/delay waits
       (tests / non-interactive).
    3) Unless -SkipAttach, runs scripts/Run-NativeBridge.ps1 (attach-menu) against that PID.
    4) Runs PurpleWaveDir\scripts\Run-Remaster.ps1 (synced from this repo) pinned to the SCR PID.
       By default, while that StarCraft PID is still alive, if Run-Remaster exits (typical after
       MATCH_ENDED / broken pipe), waits RematchRestartDelayMs (~2s) and restarts it for rematch.
       Pass -SingleMatch to run once only. Ctrl+C exits the rematch loop cleanly (no restart).
    5) Exports match reports via Export-MatchReport.ps1 unless -SkipMatchReport.

  Does not use the Battle.net launcher. Auto-start binary is always StarCraft.exe under
  -GameWorkingDirectory (default: C:\Program Files (x86)\StarCraft\x86\StarCraft.exe).

.EXAMPLE
  pwsh -NoProfile -File scripts\Start-PurpleWaveRemaster.ps1 -Force

.EXAMPLE
  pwsh -NoProfile -File scripts\Start-PurpleWaveRemaster.ps1 `
    -BridgeDir 'native\build-win32\Release' `
    -JavaPath 'C:\Path\To\java.exe' `
    -Force

.EXAMPLE
  # One match only (disable rematch restart loop)
  pwsh -NoProfile -File scripts\Start-PurpleWaveRemaster.ps1 -Force -SingleMatch

.EXAMPLE
  # Old manual Enter-at-menu behavior
  pwsh -NoProfile -File scripts\Start-PurpleWaveRemaster.ps1 -Force -WaitForEnter

.EXAMPLE
  # Shorter post-window stabilization before attach
  pwsh -NoProfile -File scripts\Start-PurpleWaveRemaster.ps1 -Force -AutoAttachDelaySeconds 4

.NOTES
  Prep/attach helper only — cloud agents must not run live SCR. Offline MOCK coverage lives
  in src/test/powershell/StartPurpleWaveRemaster.Tests.ps1.
#>
[CmdletBinding()]
param(
    [string]$BridgeDir = "",

    [string]$PurpleWaveDir = "C:\Games\PurpleWave",

    [string]$GameWorkingDirectory = "C:\Program Files (x86)\StarCraft\x86",

    [string]$JavaPath = "",

    [string]$JarPath = "",

    [string]$LogDirectory = "logs",

    [string]$ReportsDirectory = "reports",

    # Kill leftover java without interactive confirm. Without -Force, leftover java → warn + exit.
    [switch]$Force,

    # Skip Run-NativeBridge; still launches PurpleWave against the SCR PID.
    [switch]$SkipAttach,

    # Optional: old manual "press Enter at remaster menu" after auto-start (default is auto-attach).
    [switch]$WaitForEnter,

    # With -WaitForEnter: skip the Enter prompt. Without it: skip window-ready poll + AutoAttachDelay
    # (tests / non-interactive).
    [switch]$SkipMenuPrompt,

    # Run Run-Remaster once and exit (disable default rematch restart loop).
    [switch]$SingleMatch,

    # Skip Export-MatchReport.ps1 on client exit.
    [switch]$SkipMatchReport,

    # Max ms to wait for StarCraft process / main window after auto-start (or already-running ready).
    [ValidateRange(1000, 600000)]
    [int]$StarCraftStartTimeoutMs = 180000,

    # Seconds to wait after MainWindowHandle is non-zero before attach (default 8). Ignored with -WaitForEnter
    # unless -SkipMenuPrompt also skips auto waits.
    [ValidateRange(0, 600)]
    [int]$AutoAttachDelaySeconds = 8,

    # Delay before restarting Run-Remaster when SCR is still alive (default ~2s).
    [ValidateRange(0, 600000)]
    [int]$RematchRestartDelayMs = 2000,

    # --- MOCK / test overrides (offline smoke; no live SCR) ---
    [int]$TestStarCraftPid = 0,
    [long]$TestStarCraftStartTicks = 0,
    [string]$TestStarCraftProcessName = "StarCraft",
    [string]$TestStarCraftExe = "",
    [string]$TestNativeBridgeScript = "",
    [string]$TestRemasterScript = "",
    [string]$TestExportReportScript = "",
    [int]$TestAliveAfterExits = -1
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$generic = Join-Path $PSScriptRoot "Start-RemasterBot.ps1"
if (-not (Test-Path -LiteralPath $generic -PathType Leaf)) {
    [Console]::Error.WriteLine("Start-RemasterBot.ps1 not found: $generic")
    exit 2
}

# Compat: PurpleWave path uses JavaJar + synced Run-Remaster.ps1 (ClientScript discovery).
# SkipMatchReport defaults on in MOCK remaster tests unless a report script is injected —
# existing StartPurpleWaveRemaster.Tests.ps1 do not expect report side effects.
$skipReport = [bool]$SkipMatchReport
if (-not $skipReport -and $TestRemasterScript -and -not $TestExportReportScript) {
    $skipReport = $true
}

# Build argv explicitly. Do NOT splat empty strings into an external pwsh -File
# invocation — they shift subsequent named args and break MOCK/tests.
$argv = [System.Collections.Generic.List[string]]::new()
function Add-Arg {
    param([string]$Name, [string]$Value)
    if ($null -eq $Value -or $Value -eq "") { return }
    $argv.Add("-$Name") | Out-Null
    $argv.Add($Value) | Out-Null
}
function Add-Switch {
    param([string]$Name, [bool]$Enabled)
    if ($Enabled) { $argv.Add("-$Name") | Out-Null }
}

$argv.Add("-BotType") | Out-Null
$argv.Add("JavaJar") | Out-Null
$argv.Add("-BotName") | Out-Null
$argv.Add("PurpleWave") | Out-Null
$argv.Add("-SyncRemasterScript") | Out-Null

Add-Arg -Name BridgeDir -Value $BridgeDir
Add-Arg -Name PurpleWaveDir -Value $PurpleWaveDir
Add-Arg -Name GameWorkingDirectory -Value $GameWorkingDirectory
Add-Arg -Name JavaPath -Value $JavaPath
Add-Arg -Name JarPath -Value $JarPath
Add-Arg -Name LogDirectory -Value $LogDirectory
Add-Arg -Name ReportsDirectory -Value $ReportsDirectory
$argv.Add("-StarCraftStartTimeoutMs") | Out-Null
$argv.Add("$StarCraftStartTimeoutMs") | Out-Null
$argv.Add("-AutoAttachDelaySeconds") | Out-Null
$argv.Add("$AutoAttachDelaySeconds") | Out-Null
$argv.Add("-RematchRestartDelayMs") | Out-Null
$argv.Add("$RematchRestartDelayMs") | Out-Null

if ($TestStarCraftPid -gt 0) {
    $argv.Add("-TestStarCraftPid") | Out-Null
    $argv.Add("$TestStarCraftPid") | Out-Null
}
if ($TestStarCraftStartTicks -gt 0) {
    $argv.Add("-TestStarCraftStartTicks") | Out-Null
    $argv.Add("$TestStarCraftStartTicks") | Out-Null
}
Add-Arg -Name TestStarCraftProcessName -Value $TestStarCraftProcessName
Add-Arg -Name TestStarCraftExe -Value $TestStarCraftExe
Add-Arg -Name TestNativeBridgeScript -Value $TestNativeBridgeScript
Add-Arg -Name TestRemasterScript -Value $TestRemasterScript
Add-Arg -Name TestExportReportScript -Value $TestExportReportScript
if ($TestAliveAfterExits -ge 0) {
    $argv.Add("-TestAliveAfterExits") | Out-Null
    $argv.Add("$TestAliveAfterExits") | Out-Null
}

Add-Switch -Name Force -Enabled:$Force
Add-Switch -Name SkipAttach -Enabled:$SkipAttach
Add-Switch -Name WaitForEnter -Enabled:$WaitForEnter
Add-Switch -Name SkipMenuPrompt -Enabled:$SkipMenuPrompt
Add-Switch -Name SingleMatch -Enabled:$SingleMatch
Add-Switch -Name SkipMatchReport -Enabled:$skipReport

& pwsh -NoProfile -File $generic @($argv.ToArray())
exit $LASTEXITCODE
