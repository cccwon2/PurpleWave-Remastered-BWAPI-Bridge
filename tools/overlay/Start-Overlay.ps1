<#
.SYNOPSIS
  Start the compact bridge HUD overlay (always-on-top tkinter window).

.DESCRIPTION
  Thin launcher for tools/overlay/hud_overlay.py. Does not touch native/ or
  other Start-*.ps1 scripts. Use -Demo to review without bridge.log / dashboard.

.EXAMPLE
  pwsh -NoProfile -File tools/overlay/Start-Overlay.ps1 -Demo

.EXAMPLE
  pwsh -NoProfile -File tools/overlay/Start-Overlay.ps1 -ApiUrl http://127.0.0.1:8765/api/snapshot

.EXAMPLE
  pwsh -NoProfile -File tools/overlay/Start-Overlay.ps1 -LogPath .\native\build-win32\Release\bridge.log -Corner TopLeft
#>
[CmdletBinding()]
param(
    [switch]$Demo,
    [string]$LogPath = "",
    [string]$ApiUrl = "http://127.0.0.1:8765/api/snapshot",
    [ValidateRange(0.2, 1.0)]
    [double]$Opacity = 0.82,
    [ValidateSet("TopRight", "TopLeft", "BottomRight", "BottomLeft")]
    [string]$Corner = "TopRight",
    [ValidateRange(250, 60000)]
    [int]$PollMs = 1000,
    [string]$RepoRoot = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$here = $PSScriptRoot
$hud = Join-Path $here "hud_overlay.py"
if (-not (Test-Path -LiteralPath $hud)) {
    throw "hud_overlay.py not found at $hud"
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

$argv = @(
    $hud,
    "--opacity", "$Opacity",
    "--corner", $Corner,
    "--poll-ms", "$PollMs"
)
if ($RepoRoot) { $argv += @("--repo-root", $RepoRoot) }

if ($Demo) {
    $argv += "--demo"
}
elseif ($LogPath) {
    $argv += @("--log", $LogPath)
}
else {
    $argv += @("--api", $ApiUrl)
}

Write-Host "Starting bridge HUD overlay ($Corner, opacity=$Opacity)…"
& $python @argv
exit $LASTEXITCODE
