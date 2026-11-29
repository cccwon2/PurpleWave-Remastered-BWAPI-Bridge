<#
.SYNOPSIS
  Start the Remaster bridge desktop GUI control panel (tkinter).

.DESCRIPTION
  Thin launcher for tools/gui/app.py. Does not touch native/ or other
  Start-*.ps1 scripts. Use -Demo to review the full UI without StarCraft/logs.

.EXAMPLE
  pwsh -NoProfile -File tools/gui/Start-Gui.ps1

.EXAMPLE
  pwsh -NoProfile -File tools/gui/Start-Gui.ps1 -Demo

.EXAMPLE
  pwsh -NoProfile -File tools/gui/Start-Gui.ps1 -BridgeDir .\native\build-win32\Release
#>
[CmdletBinding()]
param(
    [switch]$Demo,
    [string]$BridgeDir = "",
    [string]$RepoRoot = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$here = $PSScriptRoot
$app = Join-Path $here "app.py"
if (-not (Test-Path -LiteralPath $app)) {
    throw "app.py not found at $app"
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
    throw "Python not found on PATH (need python/python3/py with tkinter)."
}

$argv = @($app)
if ($Demo) { $argv += "--demo" }
if ($BridgeDir) { $argv += @("--bridge-dir", $BridgeDir) }
if ($RepoRoot) { $argv += @("--repo-root", $RepoRoot) }

Write-Host "Starting Bridge Control Panel$($(if ($Demo) { ' (demo)' } else { '' }))…"
& $python @argv
exit $LASTEXITCODE
