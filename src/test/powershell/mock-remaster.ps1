# MOCK Run-Remaster.ps1 for offline Start-PurpleWaveRemaster smoke tests.
# Dumps key params to -MockDumpPath (or env) and exits 0. No Java / no SCR.
# Set MOCK_REMASTER_APPEND=1 to append runs (rematch loop tests) instead of overwrite.
param(
    [Parameter(Mandatory = $true)][string]$JavaPath,
    [Parameter(Mandatory = $true)][string]$GameWorkingDirectory,
    [int]$ServerProcessId = 0,
    [string]$JarPath = "",
    [string]$MockDumpPath = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

if (-not $MockDumpPath) {
    $MockDumpPath = $env:MOCK_REMASTER_DUMP
}
if (-not $MockDumpPath) {
    throw "mock-remaster requires -MockDumpPath or MOCK_REMASTER_DUMP"
}

$runExit = 0
if ($env:MOCK_REMASTER_EXIT_CODE) {
    $parsed = 0
    if ([int]::TryParse($env:MOCK_REMASTER_EXIT_CODE, [ref]$parsed)) {
        $runExit = $parsed
    }
}

$runNum = 1
if ($env:MOCK_REMASTER_APPEND -and (Test-Path -LiteralPath $MockDumpPath)) {
    $prior = @(Get-Content -LiteralPath $MockDumpPath | Where-Object { $_ -match '^Run=' })
    $runNum = $prior.Count + 1
}

$block = @(
    "Run=$runNum"
    "JavaPath=$JavaPath"
    "GameWorkingDirectory=$GameWorkingDirectory"
    "ServerProcessId=$ServerProcessId"
    "JarPath=$JarPath"
    "---"
)

if ($env:MOCK_REMASTER_APPEND) {
    Add-Content -LiteralPath $MockDumpPath -Value ($block -join [Environment]::NewLine) -Encoding utf8
}
else {
    Set-Content -LiteralPath $MockDumpPath -Value ($block -join [Environment]::NewLine) -Encoding utf8
}

Write-Host "MOCK Run-Remaster OK ServerProcessId=$ServerProcessId Run=$runNum exit=$runExit"
exit $runExit
