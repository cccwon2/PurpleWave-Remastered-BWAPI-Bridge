<#
.SYNOPSIS
  PASS/WARN/FAIL checklist for Remaster bridge operator environment.

.DESCRIPTION
  Reports PowerShell 7+, Java bitness, SCR path + bwapi-data writability,
  pluto-scr.dll / scr-loader / bridge.ini presence, leftover java/StarCraft
  processes (unless -Offline), and a short bridge.log summary.

  Does not start StarCraft, inject the DLL, or mutate installs.
  Use -MockRoot for offline fixtures; -Json for machine-readable output.

.EXAMPLE
  pwsh -NoProfile -File tools/diagnostics/Check-Environment.ps1

.EXAMPLE
  pwsh -NoProfile -File tools/diagnostics/Check-Environment.ps1 -MockRoot .\tools\diagnostics\fixtures\mock-root -Offline -Json
#>
[CmdletBinding()]
param(
    [string]$JavaPath = "",
    [string]$GameWorkingDirectory = "",
    [string]$BridgeDir = "",
    [string]$ReportsDir = "",
    [string]$MockRoot = "",
    [switch]$Offline,
    [switch]$Json
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function New-Check {
    param(
        [Parameter(Mandatory = $true)][string]$Name,
        [Parameter(Mandatory = $true)][ValidateSet("PASS", "WARN", "FAIL", "SKIP")][string]$Status,
        [string]$Detail = ""
    )
    [pscustomobject]@{
        Name   = $Name
        Status = $Status
        Detail = $Detail
    }
}

function Resolve-OptionalPath {
    param([string]$Path)
    if ([string]::IsNullOrWhiteSpace($Path)) { return $null }
    if (-not (Test-Path -LiteralPath $Path)) { return $Path }
    return (Resolve-Path -LiteralPath $Path).Path
}

function Get-DefaultBridgeDir {
    param([string]$RepoRoot)
    $candidates = @(
        (Join-Path $RepoRoot "native/build-win32/Release"),
        (Join-Path $RepoRoot "native/build/Release"),
        (Join-Path $RepoRoot "bin")
    )
    foreach ($c in $candidates) {
        if (Test-Path -LiteralPath (Join-Path $c "pluto-scr.dll")) {
            return $c
        }
    }
    return $candidates[0]
}

function Test-DirectoryWritable {
    param([string]$Path)
    $probe = Join-Path $Path (".diag-write-" + [guid]::NewGuid().ToString("N"))
    try {
        Set-Content -LiteralPath $probe -Value "ok" -Encoding utf8 -ErrorAction Stop
        Remove-Item -LiteralPath $probe -Force -ErrorAction SilentlyContinue
        return $true
    }
    catch {
        Remove-Item -LiteralPath $probe -Force -ErrorAction SilentlyContinue
        return $false
    }
}

function Get-JavaBitness {
    param([string]$JavaExe)
    $versionText = ""
    try {
        $versionText = & $JavaExe -version 2>&1 | Out-String
    }
    catch {
        return [pscustomobject]@{ Bitness = "unknown"; VersionText = $_.Exception.Message }
    }
    $bitness = "unknown"
    if ($versionText -match "64-Bit|64-bit") { $bitness = "64" }
    elseif ($versionText -match "32-Bit|32-bit|x86") { $bitness = "32" }
    return [pscustomobject]@{ Bitness = $bitness; VersionText = ($versionText -replace "\r?\n", " | ").Trim() }
}

function Get-BridgeLogSummary {
    param([string]$LogPath, [int]$TailLines = 20)
    if (-not (Test-Path -LiteralPath $LogPath -PathType Leaf)) {
        return $null
    }
    $item = Get-Item -LiteralPath $LogPath
    $lines = @(Get-Content -LiteralPath $LogPath -Encoding utf8 -ErrorAction SilentlyContinue)
    $lineCount = $lines.Count
    $maxFrame = -1
    $stages = [System.Collections.Generic.List[string]]::new()
    $parseErrors = 0
    foreach ($raw in $lines) {
        if ([string]::IsNullOrWhiteSpace($raw)) { continue }
        try {
            $obj = $raw | ConvertFrom-Json -ErrorAction Stop
        }
        catch {
            $parseErrors++
            continue
        }
        if ($null -ne $obj.PSObject.Properties["frame"]) {
            try {
                $f = [int]$obj.frame
                if ($f -gt $maxFrame) { $maxFrame = $f }
            }
            catch { }
        }
        if ($null -ne $obj.PSObject.Properties["stage"]) {
            $s = [string]$obj.stage
            if (-not [string]::IsNullOrWhiteSpace($s)) {
                if ($stages.Count -eq 0 -or $stages[$stages.Count - 1] -ne $s) {
                    $stages.Add($s)
                }
            }
        }
    }
    $tailStages = @()
    if ($stages.Count -gt 0) {
        $start = [Math]::Max(0, $stages.Count - 5)
        $tailStages = @($stages.GetRange($start, $stages.Count - $start))
    }
    $tail = @()
    if ($lineCount -gt 0) {
        $startLine = [Math]::Max(0, $lineCount - $TailLines)
        $tail = @($lines[$startLine..($lineCount - 1)])
    }
    return [pscustomobject]@{
        Path        = $item.FullName
        Bytes       = [int64]$item.Length
        LineCount   = $lineCount
        MaxFrame    = $maxFrame
        ParseErrors = $parseErrors
        RecentStages = $tailStages
        TailPreview = $tail
    }
}

# --- resolve roots ---
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$mockRootResolved = $null
if ($MockRoot) {
    if (-not (Test-Path -LiteralPath $MockRoot -PathType Container)) {
        throw "MockRoot not found: $MockRoot"
    }
    $mockRootResolved = (Resolve-Path -LiteralPath $MockRoot).Path
    if (-not $GameWorkingDirectory) {
        $GameWorkingDirectory = Join-Path $mockRootResolved "scr"
    }
    if (-not $BridgeDir) {
        $BridgeDir = Join-Path $mockRootResolved "bridge"
    }
    if (-not $ReportsDir) {
        $ReportsDir = Join-Path $mockRootResolved "reports"
    }
    if (-not $JavaPath) {
        $candidateCmd = Join-Path $mockRootResolved "java/bin/java.cmd"
        $candidateJava = Join-Path $mockRootResolved "java/bin/java"
        if ($IsWindows -and (Test-Path -LiteralPath $candidateCmd)) {
            $JavaPath = $candidateCmd
        }
        elseif (Test-Path -LiteralPath $candidateJava) {
            $JavaPath = $candidateJava
        }
    }
}
else {
    if (-not $GameWorkingDirectory) {
        $GameWorkingDirectory = "C:\Program Files (x86)\StarCraft\x86"
    }
    if (-not $BridgeDir) {
        $BridgeDir = Get-DefaultBridgeDir -RepoRoot $repoRoot
    }
    if (-not $ReportsDir) {
        $ReportsDir = Join-Path $repoRoot "reports"
    }
}

$checks = [System.Collections.Generic.List[object]]::new()

# 1) PowerShell 7+
$psVer = $PSVersionTable.PSVersion
if ($psVer.Major -ge 7) {
    $checks.Add((New-Check -Name "PowerShell" -Status "PASS" -Detail ("version={0}" -f $psVer)))
}
else {
    $checks.Add((New-Check -Name "PowerShell" -Status "FAIL" -Detail ("Need PowerShell 7+; got {0}" -f $psVer)))
}

# 2) Java + bitness
$javaResolved = $null
if ($JavaPath) {
    if (Test-Path -LiteralPath $JavaPath) {
        $javaResolved = (Resolve-Path -LiteralPath $JavaPath).Path
    }
    else {
        $checks.Add((New-Check -Name "Java" -Status "FAIL" -Detail ("JavaPath not found: {0}" -f $JavaPath)))
    }
}
else {
    $cmd = Get-Command java -ErrorAction SilentlyContinue
    if ($null -ne $cmd) {
        $javaResolved = $cmd.Source
    }
    else {
        $checks.Add((New-Check -Name "Java" -Status "FAIL" -Detail "java not found on PATH; pass -JavaPath"))
    }
}

if ($javaResolved) {
    $bit = Get-JavaBitness -JavaExe $javaResolved
    if ($bit.Bitness -eq "32") {
        $checks.Add((New-Check -Name "Java" -Status "PASS" -Detail ("path={0}; bitness=32; {1}" -f $javaResolved, $bit.VersionText)))
    }
    elseif ($bit.Bitness -eq "64") {
        $checks.Add((New-Check -Name "Java" -Status "WARN" -Detail ("path={0}; bitness=64 (PurpleWave prefers 32-bit JDK 8; JBWAPI may still work); {1}" -f $javaResolved, $bit.VersionText)))
    }
    else {
        $checks.Add((New-Check -Name "Java" -Status "WARN" -Detail ("path={0}; bitness=unknown; {1}" -f $javaResolved, $bit.VersionText)))
    }
}

# 3) SCR path
$scrDir = Resolve-OptionalPath -Path $GameWorkingDirectory
$scrExe = $null
if ($scrDir -and (Test-Path -LiteralPath $scrDir -PathType Container)) {
    $scrExe = Join-Path $scrDir "StarCraft.exe"
    if (Test-Path -LiteralPath $scrExe -PathType Leaf) {
        $checks.Add((New-Check -Name "ScrPath" -Status "PASS" -Detail $scrExe))
    }
    else {
        $checks.Add((New-Check -Name "ScrPath" -Status "FAIL" -Detail ("StarCraft.exe missing under {0}" -f $scrDir)))
    }
}
else {
    $checks.Add((New-Check -Name "ScrPath" -Status "FAIL" -Detail ("GameWorkingDirectory not found: {0}" -f $GameWorkingDirectory)))
}

# 4) bwapi-data + perms
if ($scrDir -and (Test-Path -LiteralPath $scrDir -PathType Container)) {
    $bwapi = Join-Path $scrDir "bwapi-data"
    if (-not (Test-Path -LiteralPath $bwapi -PathType Container)) {
        $checks.Add((New-Check -Name "BwapiData" -Status "WARN" -Detail ("bwapi-data missing under {0} (created at run time by some launchers)" -f $scrDir)))
    }
    else {
        $writable = Test-DirectoryWritable -Path $bwapi
        $subOk = @()
        $subMissing = @()
        foreach ($sub in @("AI", "read", "write")) {
            $p = Join-Path $bwapi $sub
            if (Test-Path -LiteralPath $p -PathType Container) { $subOk += $sub }
            else { $subMissing += $sub }
        }
        if (-not $writable) {
            $checks.Add((New-Check -Name "BwapiData" -Status "FAIL" -Detail ("exists but not writable: {0}" -f $bwapi)))
        }
        elseif ($subMissing.Count -gt 0) {
            $checks.Add((New-Check -Name "BwapiData" -Status "WARN" -Detail ("writable={0}; present=[{1}]; missing=[{2}]" -f $bwapi, ($subOk -join ","), ($subMissing -join ","))))
        }
        else {
            $checks.Add((New-Check -Name "BwapiData" -Status "PASS" -Detail ("writable + AI/read/write under {0}" -f $bwapi)))
        }
    }
}
else {
    $checks.Add((New-Check -Name "BwapiData" -Status "SKIP" -Detail "SCR path unavailable"))
}

# 5-7) bridge binaries + ini
$bridgeResolved = Resolve-OptionalPath -Path $BridgeDir
if ($bridgeResolved -and (Test-Path -LiteralPath $bridgeResolved -PathType Container)) {
    $dll = Join-Path $bridgeResolved "pluto-scr.dll"
    $loader = Join-Path $bridgeResolved "scr-loader.exe"
    $ini = Join-Path $bridgeResolved "bridge.ini"
    $log = Join-Path $bridgeResolved "bridge.log"

    if (Test-Path -LiteralPath $dll -PathType Leaf) {
        $checks.Add((New-Check -Name "PlutoScrDll" -Status "PASS" -Detail $dll))
    }
    else {
        $checks.Add((New-Check -Name "PlutoScrDll" -Status "FAIL" -Detail ("pluto-scr.dll missing under {0}" -f $bridgeResolved)))
    }

    if (Test-Path -LiteralPath $loader -PathType Leaf) {
        $checks.Add((New-Check -Name "ScrLoader" -Status "PASS" -Detail $loader))
    }
    else {
        $checks.Add((New-Check -Name "ScrLoader" -Status "FAIL" -Detail ("scr-loader.exe missing under {0}" -f $bridgeResolved)))
    }

    if (Test-Path -LiteralPath $ini -PathType Leaf) {
        $checks.Add((New-Check -Name "BridgeIni" -Status "PASS" -Detail $ini))
    }
    else {
        $checks.Add((New-Check -Name "BridgeIni" -Status "WARN" -Detail ("bridge.ini missing under {0} (Run-NativeBridge -EnsureBridgeIni can create one)" -f $bridgeResolved)))
    }

    # 9) bridge.log summary
    $summary = Get-BridgeLogSummary -LogPath $log
    if ($null -eq $summary) {
        $checks.Add((New-Check -Name "BridgeLog" -Status "WARN" -Detail ("bridge.log not found at {0}" -f $log)))
    }
    else {
        $detail = "path={0}; bytes={1}; lines={2}; maxFrame={3}; parseErrors={4}; recentStages=[{5}]" -f `
            $summary.Path, $summary.Bytes, $summary.LineCount, $summary.MaxFrame, $summary.ParseErrors, ($summary.RecentStages -join ",")
        $checks.Add((New-Check -Name "BridgeLog" -Status "PASS" -Detail $detail))
    }
}
else {
    $checks.Add((New-Check -Name "PlutoScrDll" -Status "FAIL" -Detail ("BridgeDir not found: {0}" -f $BridgeDir)))
    $checks.Add((New-Check -Name "ScrLoader" -Status "FAIL" -Detail ("BridgeDir not found: {0}" -f $BridgeDir)))
    $checks.Add((New-Check -Name "BridgeIni" -Status "FAIL" -Detail ("BridgeDir not found: {0}" -f $BridgeDir)))
    $checks.Add((New-Check -Name "BridgeLog" -Status "FAIL" -Detail ("BridgeDir not found: {0}" -f $BridgeDir)))
}

# 8) leftover processes
if ($Offline -or $mockRootResolved) {
    $checks.Add((New-Check -Name "LeftoverJava" -Status "SKIP" -Detail "Offline/MockRoot: process scan skipped"))
    $checks.Add((New-Check -Name "LeftoverStarCraft" -Status "SKIP" -Detail "Offline/MockRoot: process scan skipped"))
}
else {
    try {
        $javaProcs = @(Get-Process -Name "java" -ErrorAction SilentlyContinue)
        if ($javaProcs.Count -eq 0) {
            $checks.Add((New-Check -Name "LeftoverJava" -Status "PASS" -Detail "no java processes"))
        }
        else {
            $ids = ($javaProcs | ForEach-Object { $_.Id }) -join ","
            $checks.Add((New-Check -Name "LeftoverJava" -Status "WARN" -Detail ("running PIDs=[{0}] (Stop before rematch or use launcher -Force)" -f $ids)))
        }
    }
    catch {
        $checks.Add((New-Check -Name "LeftoverJava" -Status "WARN" -Detail $_.Exception.Message))
    }

    try {
        $scProcs = @(Get-Process -Name "StarCraft" -ErrorAction SilentlyContinue)
        if ($scProcs.Count -eq 0) {
            $checks.Add((New-Check -Name "LeftoverStarCraft" -Status "PASS" -Detail "no StarCraft processes"))
        }
        else {
            $ids = ($scProcs | ForEach-Object { $_.Id }) -join ","
            $checks.Add((New-Check -Name "LeftoverStarCraft" -Status "WARN" -Detail ("running PIDs=[{0}]" -f $ids)))
        }
    }
    catch {
        $checks.Add((New-Check -Name "LeftoverStarCraft" -Status "WARN" -Detail $_.Exception.Message))
    }
}

$reportsResolved = Resolve-OptionalPath -Path $ReportsDir
$latestMatch = $null
if ($reportsResolved -and (Test-Path -LiteralPath $reportsResolved -PathType Container)) {
    $matches = @(Get-ChildItem -LiteralPath $reportsResolved -Filter "match_*.md" -File -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTimeUtc -Descending)
    if ($matches.Count -gt 0) {
        $latestMatch = $matches[0].FullName
        $checks.Add((New-Check -Name "LatestMatchReport" -Status "PASS" -Detail $latestMatch))
    }
    else {
        $checks.Add((New-Check -Name "LatestMatchReport" -Status "WARN" -Detail ("no match_*.md under {0}" -f $reportsResolved)))
    }
}
else {
    $checks.Add((New-Check -Name "LatestMatchReport" -Status "WARN" -Detail ("ReportsDir missing: {0}" -f $ReportsDir)))
}

$failCount = @($checks | Where-Object { $_.Status -eq "FAIL" }).Count
$warnCount = @($checks | Where-Object { $_.Status -eq "WARN" }).Count
$passCount = @($checks | Where-Object { $_.Status -eq "PASS" }).Count

$result = [pscustomobject]@{
    GeneratedAtUtc = [DateTime]::UtcNow.ToString("o")
    RepoRoot       = $repoRoot
    MockRoot       = $mockRootResolved
    Offline        = [bool]($Offline -or $mockRootResolved)
    Paths          = [pscustomobject]@{
        JavaPath              = $javaResolved
        GameWorkingDirectory  = $scrDir
        BridgeDir             = $bridgeResolved
        ReportsDir            = $reportsResolved
        LatestMatchReport     = $latestMatch
    }
    Summary        = [pscustomobject]@{
        Pass = $passCount
        Warn = $warnCount
        Fail = $failCount
    }
    Checks         = @($checks)
}

if ($Json) {
    $result | ConvertTo-Json -Depth 8
}
else {
    Write-Host ("Environment check  PASS={0}  WARN={1}  FAIL={2}" -f $passCount, $warnCount, $failCount)
    Write-Host ("RepoRoot={0}" -f $repoRoot)
    if ($mockRootResolved) { Write-Host ("MockRoot={0}" -f $mockRootResolved) }
    foreach ($c in $checks) {
        $color = switch ($c.Status) {
            "PASS" { "Green" }
            "WARN" { "Yellow" }
            "FAIL" { "Red" }
            default { "Gray" }
        }
        Write-Host ("[{0}] {1}: {2}" -f $c.Status, $c.Name, $c.Detail) -ForegroundColor $color
    }
}

if ($failCount -gt 0) {
    exit 1
}
exit 0
