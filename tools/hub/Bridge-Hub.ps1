#Requires -Version 7.0
<#
.SYNOPSIS
  Unified Remaster bridge ops control center (interactive menu + -Action).

.DESCRIPTION
  Discovers sibling ops tools under the repo and launches them from one place.
  Missing tools are marked [미설치] and never invoked. Built-in status shows
  StarCraft.exe / java.exe / dashboard port 8765 and the last 5 history.csv rows.

  Scope: tools/hub only. Does not start StarCraft by itself; forwards to existing
  scripts. Use -DryRun / -NonInteractive for CI and offline tests.

.EXAMPLE
  pwsh -NoProfile -File tools/hub/Bridge-Hub.ps1

.EXAMPLE
  pwsh -NoProfile -File tools/hub/Bridge-Hub.ps1 -Action status -NonInteractive

.EXAMPLE
  pwsh -NoProfile -File tools/hub/Bridge-Hub.ps1 -Action dashboard -DryRun

.NOTES
  Cloud agents must not run live SCR from this hub.
#>
[CmdletBinding()]
param(
    [ValidateSet(
        "launch", "series", "dashboard", "overlay", "replay",
        "report", "preset", "doctor", "status", ""
    )]
    [string]$Action = "",

    [Alias("WhatIf")]
    [switch]$DryRun,

    [switch]$NonInteractive,

    # Repo root override (tests / alternate checkouts). Default: parent of tools/.
    [string]$RepoRoot = "",

    # Optional history.csv override for status (tests).
    [string]$HistoryPath = "",

    # Dashboard listen probe host/port for status.
    [string]$DashboardHost = "127.0.0.1",
    [ValidateRange(1, 65535)]
    [int]$DashboardPort = 8765,

    # Extra args forwarded to the target script (after path).
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$ForwardArgs = @()
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function Write-ErrExit {
    param([int]$Code, [string]$Message)
    [Console]::Error.WriteLine($Message)
    exit $Code
}

function Resolve-RepoRoot {
    param([string]$Configured, [string]$ScriptRoot)
    if ($Configured) {
        if (-not (Test-Path -LiteralPath $Configured -PathType Container)) {
            Write-ErrExit -Code 1 -Message "RepoRoot not found: $Configured"
        }
        return (Resolve-Path -LiteralPath $Configured).Path
    }
    # tools/hub → repo root is two levels up
    $candidate = Split-Path -Parent (Split-Path -Parent $ScriptRoot)
    if (-not (Test-Path -LiteralPath $candidate -PathType Container)) {
        Write-ErrExit -Code 1 -Message "Could not resolve repo root from $ScriptRoot"
    }
    return (Resolve-Path -LiteralPath $candidate).Path
}

function Get-ToolCatalog {
    <#
      RelativePath is checked for existence.
      InvokePath is the script passed to pwsh -File when installed (may differ for dirs).
    #>
    return @(
        [pscustomobject]@{
            Id           = "launch"
            Title        = "Launch bot (Start-RemasterBot)"
            RelativePath = "scripts/Start-RemasterBot.ps1"
            Kind         = "file"
            InvokeRel    = "scripts/Start-RemasterBot.ps1"
        }
        [pscustomobject]@{
            Id           = "series"
            Title        = "Match series (Run-MatchSeries)"
            RelativePath = "scripts/Run-MatchSeries.ps1"
            Kind         = "file"
            InvokeRel    = "scripts/Run-MatchSeries.ps1"
        }
        [pscustomobject]@{
            Id           = "dashboard"
            Title        = "Live dashboard (:8765)"
            RelativePath = "tools/dashboard/Start-Dashboard.ps1"
            Kind         = "file"
            InvokeRel    = "tools/dashboard/Start-Dashboard.ps1"
        }
        [pscustomobject]@{
            Id           = "overlay"
            Title        = "HUD overlay"
            RelativePath = "tools/overlay/Start-Overlay.ps1"
            Kind         = "file"
            InvokeRel    = "tools/overlay/Start-Overlay.ps1"
        }
        [pscustomobject]@{
            Id           = "replay"
            Title        = "Replay analyzer"
            RelativePath = "tools/replay-analyzer"
            Kind         = "dir"
            InvokeRel    = "tools/replay-analyzer/Analyze-Replay.ps1"
        }
        [pscustomobject]@{
            Id           = "report"
            Title        = "Static report site"
            RelativePath = "tools/report-site/Build-ReportSite.ps1"
            Kind         = "file"
            InvokeRel    = "tools/report-site/Build-ReportSite.ps1"
        }
        [pscustomobject]@{
            Id           = "preset"
            Title        = "Bot presets"
            RelativePath = "tools/bot-presets/Run-Preset.ps1"
            Kind         = "file"
            InvokeRel    = "tools/bot-presets/Run-Preset.ps1"
        }
        [pscustomobject]@{
            Id           = "doctor"
            Title        = "Environment doctor"
            RelativePath = "tools/diagnostics/Check-Environment.ps1"
            Kind         = "file"
            InvokeRel    = "tools/diagnostics/Check-Environment.ps1"
        }
    )
}

function Test-ToolInstalled {
    param(
        [Parameter(Mandatory = $true)]$Tool,
        [Parameter(Mandatory = $true)][string]$Root
    )
    $target = Join-Path $Root ($Tool.RelativePath -replace '/', [IO.Path]::DirectorySeparatorChar)
    if ($Tool.Kind -eq "dir") {
        if (-not (Test-Path -LiteralPath $target -PathType Container)) {
            return [pscustomobject]@{ Installed = $false; Path = $target; InvokePath = $null }
        }
        $invoke = Join-Path $Root ($Tool.InvokeRel -replace '/', [IO.Path]::DirectorySeparatorChar)
        $ok = Test-Path -LiteralPath $invoke -PathType Leaf
        return [pscustomobject]@{
            Installed  = $ok
            Path       = $target
            InvokePath = $(if ($ok) { $invoke } else { $null })
        }
    }
    $ok = Test-Path -LiteralPath $target -PathType Leaf
    return [pscustomobject]@{
        Installed  = $ok
        Path       = $target
        InvokePath = $(if ($ok) { $target } else { $null })
    }
}

function Get-DetectedTools {
    param([string]$Root)
    $list = [System.Collections.Generic.List[object]]::new()
    foreach ($tool in (Get-ToolCatalog)) {
        $state = Test-ToolInstalled -Tool $tool -Root $Root
        $list.Add([pscustomobject]@{
                Id           = $tool.Id
                Title        = $tool.Title
                RelativePath = $tool.RelativePath
                Kind         = $tool.Kind
                Installed    = [bool]$state.Installed
                Path         = $state.Path
                InvokePath   = $state.InvokePath
            }) | Out-Null
    }
    return @($list)
}

function Format-MenuLine {
    param($Detected, [int]$Number)
    $tag = if ($Detected.Installed) { "" } else { " [미설치]" }
    return ("{0}) {1} — {2}{3}" -f $Number, $Detected.Id, $Detected.Title, $tag)
}

function Get-ProcessStatusLines {
    param([string]$Name)
    # Match process name with or without .exe (Windows vs Linux/dotnet naming).
    $base = $Name -replace '\.exe$', ''
    $procs = @()
    try {
        $procs = @(Get-Process -ErrorAction SilentlyContinue | Where-Object {
                $_.ProcessName -eq $base -or $_.ProcessName -eq $Name -or
                $_.ProcessName -like ($base + "*")
            })
    }
    catch { $procs = @() }

    if ($procs.Count -eq 0) {
        return @("$Name : not running")
    }
    $lines = [System.Collections.Generic.List[string]]::new()
    $lines.Add(("$Name : running ({0})" -f $procs.Count)) | Out-Null
    foreach ($p in $procs | Select-Object -First 5) {
        $lines.Add(("  pid={0} name={1}" -f $p.Id, $p.ProcessName)) | Out-Null
    }
    return @($lines)
}

function Test-TcpPortOpen {
    param([string]$HostName, [int]$Port, [int]$TimeoutMs = 400)
    try {
        $client = [System.Net.Sockets.TcpClient]::new()
        $iar = $client.BeginConnect($HostName, $Port, $null, $null)
        $ok = $iar.AsyncWaitHandle.WaitOne($TimeoutMs, $false)
        if (-not $ok) {
            $client.Close()
            return $false
        }
        $client.EndConnect($iar)
        $client.Close()
        return $true
    }
    catch {
        return $false
    }
}

function Get-HistoryTail {
    param([string]$CsvPath, [int]$Count = 5)
    if (-not (Test-Path -LiteralPath $CsvPath -PathType Leaf)) {
        return [pscustomobject]@{
            Path    = $CsvPath
            Missing = $true
            Header  = $null
            Rows    = @()
        }
    }
    $lines = @(Get-Content -LiteralPath $CsvPath -Encoding utf8 -ErrorAction SilentlyContinue)
    if ($lines.Count -eq 0) {
        return [pscustomobject]@{
            Path    = $CsvPath
            Missing = $false
            Header  = $null
            Rows    = @()
        }
    }
    $header = $lines[0]
    $data = @()
    if ($lines.Count -gt 1) {
        $data = @($lines[1..($lines.Count - 1)] | Where-Object { -not [string]::IsNullOrWhiteSpace($_) })
    }
    $tail = @()
    if ($data.Count -gt 0) {
        $start = [Math]::Max(0, $data.Count - $Count)
        $tail = @($data[$start..($data.Count - 1)])
    }
    return [pscustomobject]@{
        Path    = $CsvPath
        Missing = $false
        Header  = $header
        Rows    = $tail
    }
}

function Show-Status {
    param(
        [string]$Root,
        [string]$HistoryCsv,
        [string]$HostName,
        [int]$Port
    )
    Write-Host "=== Bridge Hub status ==="
    Write-Host ("RepoRoot: {0}" -f $Root)
    Write-Host ""

    Write-Host "-- Processes --"
    foreach ($line in (Get-ProcessStatusLines -Name "StarCraft.exe")) { Write-Host $line }
    foreach ($line in (Get-ProcessStatusLines -Name "java.exe")) { Write-Host $line }
    Write-Host ""

    Write-Host "-- Dashboard --"
    $open = Test-TcpPortOpen -HostName $HostName -Port $Port
    $state = if ($open) { "OPEN" } else { "closed" }
    Write-Host ("port {0}:{1} : {2}" -f $HostName, $Port, $state)
    Write-Host ""

    Write-Host "-- history.csv (last 5) --"
    $hist = Get-HistoryTail -CsvPath $HistoryCsv -Count 5
    Write-Host ("Path: {0}" -f $hist.Path)
    if ($hist.Missing) {
        Write-Host "history.csv : missing"
    }
    elseif ($hist.Rows.Count -eq 0) {
        if ($hist.Header) { Write-Host ("Header: {0}" -f $hist.Header) }
        Write-Host "No match rows."
    }
    else {
        if ($hist.Header) { Write-Host ("Header: {0}" -f $hist.Header) }
        $i = 0
        foreach ($row in $hist.Rows) {
            $i++
            Write-Host ("{0}. {1}" -f $i, $row)
        }
    }
}

function Build-InvokeCommand {
    param(
        [Parameter(Mandatory = $true)][string]$ScriptPath,
        [string[]]$ExtraArgs = @()
    )
    $pwsh = (Get-Command pwsh -ErrorAction SilentlyContinue)
    $exe = if ($null -ne $pwsh) { $pwsh.Source } else { "pwsh" }
    $parts = [System.Collections.Generic.List[string]]::new()
    $parts.Add($exe) | Out-Null
    $parts.Add("-NoProfile") | Out-Null
    $parts.Add("-File") | Out-Null
    $parts.Add($ScriptPath) | Out-Null
    foreach ($a in @($ExtraArgs)) {
        if ($null -eq $a) { continue }
        $parts.Add([string]$a) | Out-Null
    }
    return [pscustomobject]@{
        Executable = $exe
        Arguments  = @($parts | Select-Object -Skip 1)
        Display    = ($parts -join " ")
    }
}

function Invoke-ToolAction {
    param(
        $Detected,
        [switch]$DryRun,
        [string[]]$ExtraArgs
    )
    if (-not $Detected.Installed -or -not $Detected.InvokePath) {
        Write-Host ("[{0}] [미설치] — {1}" -f $Detected.Id, $Detected.RelativePath)
        Write-Host "설치/머지 후 다시 실행하세요. 이 액션은 건너뜁니다."
        return 2
    }

    $cmd = Build-InvokeCommand -ScriptPath $Detected.InvokePath -ExtraArgs $ExtraArgs
    if ($DryRun) {
        Write-Host ("DryRun: {0}" -f $cmd.Display)
        return 0
    }

    Write-Host ("→ {0}" -f $cmd.Display)
    & $cmd.Executable @($cmd.Arguments)
    return $LASTEXITCODE
}

function Show-InteractiveMenu {
    param($DetectedTools)
    Write-Host "=== Bridge Hub ==="
    Write-Host "통합 Remaster 브리지 운영 메뉴 (없는 도구는 [미설치])"
    Write-Host ""
    $n = 1
    foreach ($t in $DetectedTools) {
        Write-Host (Format-MenuLine -Detected $t -Number $n)
        $n++
    }
    Write-Host ("{0}) status — 프로세스/8765/history.csv" -f $n)
    Write-Host "Q) quit"
    Write-Host ""
}

# --- main ---
$scriptRoot = $PSScriptRoot
if (-not $scriptRoot) {
    $scriptRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
}
$root = Resolve-RepoRoot -Configured $RepoRoot -ScriptRoot $scriptRoot
$detected = Get-DetectedTools -Root $root

if (-not $HistoryPath) {
    $HistoryPath = Join-Path $root "reports/history.csv"
}

function Resolve-ActionId {
    param([string]$Name, $DetectedTools)
    $id = $Name.Trim().ToLowerInvariant()
    if ($id -eq "status") { return "status" }
    $hit = @($DetectedTools | Where-Object { $_.Id -eq $id })
    if ($hit.Count -eq 0) {
        Write-ErrExit -Code 1 -Message "Unknown -Action: $Name"
    }
    return $hit[0].Id
}

function Invoke-ResolvedAction {
    param([string]$Id, $DetectedTools, [switch]$DryRun, [string[]]$ExtraArgs)
    if ($Id -eq "status") {
        if ($DryRun) {
            Write-Host "DryRun: status (built-in; no external script)"
            return 0
        }
        Show-Status -Root $root -HistoryCsv $HistoryPath -HostName $DashboardHost -Port $DashboardPort
        return 0
    }
    $tool = @($DetectedTools | Where-Object { $_.Id -eq $Id })[0]
    return (Invoke-ToolAction -Detected $tool -DryRun:$DryRun -ExtraArgs $ExtraArgs)
}

if ($Action) {
    $resolved = Resolve-ActionId -Name $Action -DetectedTools $detected
    $code = Invoke-ResolvedAction -Id $resolved -DetectedTools $detected -DryRun:$DryRun -ExtraArgs $ForwardArgs
    exit $code
}

if ($NonInteractive) {
    Write-ErrExit -Code 1 -Message "NonInteractive requires -Action <launch|series|dashboard|overlay|replay|report|preset|doctor|status>"
}

# Interactive menu loop
while ($true) {
    Show-InteractiveMenu -DetectedTools $detected
    $choice = Read-Host "Select"
    if ([string]::IsNullOrWhiteSpace($choice)) { continue }
    $c = $choice.Trim()
    if ($c -match '^[Qq]$') {
        Write-Host "Bye."
        exit 0
    }
    $statusIndex = $detected.Count + 1
    if ($c -match '^\d+$') {
        $num = [int]$c
        if ($num -ge 1 -and $num -le $detected.Count) {
            $tool = $detected[$num - 1]
            $code = Invoke-ToolAction -Detected $tool -DryRun:$DryRun -ExtraArgs $ForwardArgs
            if ($DryRun -or $code -eq 2) {
                Write-Host ""
                continue
            }
            exit $code
        }
        if ($num -eq $statusIndex) {
            $null = Invoke-ResolvedAction -Id "status" -DetectedTools $detected -DryRun:$DryRun -ExtraArgs @()
            if ($DryRun) { Write-Host ""; continue }
            # After status, return to menu unless NonInteractive (already handled).
            Write-Host ""
            continue
        }
    }
    # Also accept action id by name
    $byName = @($detected | Where-Object { $_.Id -eq $c.ToLowerInvariant() })
    if ($byName.Count -eq 1) {
        $code = Invoke-ToolAction -Detected $byName[0] -DryRun:$DryRun -ExtraArgs $ForwardArgs
        if ($DryRun -or $code -eq 2) { Write-Host ""; continue }
        exit $code
    }
    if ($c.ToLowerInvariant() -eq "status") {
        $null = Invoke-ResolvedAction -Id "status" -DetectedTools $detected -DryRun:$DryRun -ExtraArgs @()
        Write-Host ""
        continue
    }
    Write-Host "Invalid selection: $choice"
    Write-Host ""
}
