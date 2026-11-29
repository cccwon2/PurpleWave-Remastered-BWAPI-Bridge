# MOCK Run-NativeBridge.ps1 for offline Start-PurpleWaveRemaster smoke tests.
# Records attach args to MOCK_NATIVE_DUMP and exits 0. No inject / no SCR.
param(
    [Parameter(Mandatory = $true)][string]$BridgeDir,
    [string]$GameWorkingDirectory = "",
    [string]$LogDirectory = "logs",
    [int]$StarCraftPid = 0,
    [string]$AttachMode = "",
    [long]$TargetStartTimeTicks = 0,
    [switch]$EnsureBridgeIni,
    [switch]$PreflightOnly
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$dump = $env:MOCK_NATIVE_DUMP
if (-not $dump) {
    throw "mock-native-bridge-attach requires MOCK_NATIVE_DUMP env var"
}

@(
    "BridgeDir=$BridgeDir"
    "GameWorkingDirectory=$GameWorkingDirectory"
    "LogDirectory=$LogDirectory"
    "StarCraftPid=$StarCraftPid"
    "AttachMode=$AttachMode"
    "TargetStartTimeTicks=$TargetStartTimeTicks"
    "EnsureBridgeIni=$([bool]$EnsureBridgeIni)"
) | Set-Content -LiteralPath $dump -Encoding utf8

Write-Host "MOCK Run-NativeBridge OK AttachMode=$AttachMode StarCraftPid=$StarCraftPid"
exit 0
