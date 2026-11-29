<#
.SYNOPSIS
  Start the local bridge live dashboard (http://127.0.0.1:8765 by default).

.DESCRIPTION
  Thin launcher for tools/dashboard/server.py. Does not touch native/ or other
  Start-*.ps1 scripts. Use -Demo to review the UI without bridge.log.

.EXAMPLE
  pwsh -NoProfile -File tools/dashboard/Start-Dashboard.ps1

.EXAMPLE
  pwsh -NoProfile -File tools/dashboard/Start-Dashboard.ps1 -Demo -Port 8765
#>
[CmdletBinding()]
param(
    [string]$HostAddress = "127.0.0.1",
    [ValidateRange(1, 65535)]
    [int]$Port = 8765,
    [string]$Log = "",
    [string]$History = "",
    [string]$Config = "",
    [string]$RepoRoot = "",
    [switch]$Demo,
    [ValidateRange(1, 65536)]
    [int]$TailKb = 512
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$here = $PSScriptRoot
$server = Join-Path $here "server.py"
if (-not (Test-Path -LiteralPath $server)) {
    throw "server.py not found at $server"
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
    $server,
    "--host", $HostAddress,
    "--port", "$Port",
    "--tail-kb", "$TailKb"
)
if ($Demo) { $argv += "--demo" }
if ($Log) { $argv += @("--log", $Log) }
if ($History) { $argv += @("--history", $History) }
if ($Config) { $argv += @("--config", $Config) }
if ($RepoRoot) { $argv += @("--repo-root", $RepoRoot) }

# Do not print a URL here — server.py prints the real bound port after listen.
Write-Host "Starting dashboard..."
& $python @argv
exit $LASTEXITCODE
