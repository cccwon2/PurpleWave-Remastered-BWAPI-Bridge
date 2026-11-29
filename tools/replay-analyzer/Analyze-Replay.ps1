<#
.SYNOPSIS
  Compare a Remaster .rep (or screp JSON) to bridge.log and write reports/replay_*.{md,json}.

.PARAMETER Rep
  Path to .rep or screp .json dump.

.PARAMETER Log
  Optional bridge.log path (default: native/build-win32/Release/bridge.log or ./bridge.log).

.PARAMETER OutDir
  Report directory (default: <repo>/reports).

.PARAMETER Window
  Frame window size for miss detection (default 24).

.PARAMETER PlayerId
  Replay player id (default: first human / highest cmd count).

.PARAMETER Screp
  Optional path to screp.exe.

.PARAMETER Name
  Report stem override (default: replay filename).
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)]
  [string]$Rep,

  [string]$Log = "",
  [string]$OutDir = "",
  [int]$Window = 24,
  [Nullable[int]]$PlayerId = $null,
  [string]$Screp = "",
  [string]$Name = ""
)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = (Resolve-Path (Join-Path $here "..\..")).Path
$py = Join-Path $here "compare_bridge.py"

$python = Get-Command python -ErrorAction SilentlyContinue
if (-not $python) {
  $python = Get-Command python3 -ErrorAction SilentlyContinue
}
if (-not $python) {
  throw "python / python3 not found on PATH"
}

$argsList = @(
  $py,
  "--rep", $Rep,
  "--repo-root", $repoRoot,
  "--window", $Window
)
if ($Log) { $argsList += @("--log", $Log) }
if ($OutDir) { $argsList += @("--out-dir", $OutDir) }
if ($null -ne $PlayerId) { $argsList += @("--player-id", $PlayerId) }
if ($Screp) { $argsList += @("--screp", $Screp) }
if ($Name) { $argsList += @("--name", $Name) }

& $python.Source @argsList
exit $LASTEXITCODE
