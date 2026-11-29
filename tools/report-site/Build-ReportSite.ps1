#Requires -Version 7.0
<#
.SYNOPSIS
  Build the static match report site (reports/index.html) and optionally open it.

.DESCRIPTION
  Thin launcher for tools/report-site/build_report.py. Collects history.csv,
  match_*.md, series_*.json, and optional replay_*.json into one self-contained
  dark HTML file. Use -Demo for a synthetic 15-game report without real logs.

.EXAMPLE
  pwsh -NoProfile -File tools/report-site/Build-ReportSite.ps1 -Demo -NoOpen

.EXAMPLE
  pwsh -NoProfile -File tools/report-site/Build-ReportSite.ps1 -ReportsDir .\reports
#>
[CmdletBinding()]
param(
    [string]$ReportsDir = "reports",
    [string]$Output = "reports/index.html",
    [string]$RepoRoot = "",
    [switch]$Demo,
    [switch]$NoOpen
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$here = $PSScriptRoot
$builder = Join-Path $here "build_report.py"
if (-not (Test-Path -LiteralPath $builder)) {
    throw "build_report.py not found at $builder"
}

if (-not $RepoRoot) {
    $RepoRoot = Split-Path -Parent (Split-Path -Parent $here)
}

$python = $null
foreach ($name in @("python", "python3", "py")) {
    $cmd = Get-Command $name -ErrorAction SilentlyContinue
    if ($null -ne $cmd) {
        $python = $cmd.Source
        break
    }
}
if (-not $python) {
    throw "Python not found on PATH (need python/python3/py)."
}

$argv = @(
    $builder,
    "--reports-dir", $ReportsDir,
    "--output", $Output,
    "--repo-root", $RepoRoot
)
if ($Demo) { $argv += "--demo" }

Write-Host ("Building report site → {0}" -f $Output)
& $python @argv
$code = $LASTEXITCODE
if ($code -ne 0) {
    exit $code
}

$outputPath = $Output
if (-not [System.IO.Path]::IsPathRooted($outputPath)) {
    $outputPath = Join-Path $RepoRoot $Output
}
if (-not (Test-Path -LiteralPath $outputPath -PathType Leaf)) {
    throw "Expected output HTML missing: $outputPath"
}

if (-not $NoOpen) {
    Write-Host ("Opening {0}" -f $outputPath)
    if ($IsWindows -or $env:OS -match 'Windows') {
        Start-Process -FilePath $outputPath | Out-Null
    }
    elseif ($IsMacOS) {
        & open $outputPath
    }
    else {
        $xdg = Get-Command xdg-open -ErrorAction SilentlyContinue
        if ($null -ne $xdg) {
            & $xdg.Source $outputPath
        }
        else {
            Write-Host "No opener found; open the HTML file manually."
        }
    }
}

exit 0
