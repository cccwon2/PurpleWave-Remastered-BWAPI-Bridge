# MOCK Run-Remaster.ps1 for offline Start-PurpleWaveRemaster smoke tests.
# Dumps key params to -MockDumpPath (or env) and exits 0. No Java / no SCR.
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

@(
    "JavaPath=$JavaPath"
    "GameWorkingDirectory=$GameWorkingDirectory"
    "ServerProcessId=$ServerProcessId"
    "JarPath=$JarPath"
) | Set-Content -LiteralPath $MockDumpPath -Encoding utf8

Write-Host "MOCK Run-Remaster OK ServerProcessId=$ServerProcessId"
exit 0
