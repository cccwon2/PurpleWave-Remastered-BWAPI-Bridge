<#
.SYNOPSIS
  Offline PASS/FAIL check for Connection Probe JSONL MATCH_STARTED fields.

.DESCRIPTION
  Reads logs/connection-probe-<runId>.jsonl (or any path). PASS when at least one
  line has event=MATCH_STARTED and playerId, race, minerals, supplyUsed,
  selfUnitCount are all non-null. Exit 0 = PASS, exit 1 = FAIL.

.NOTES
  Does not launch StarCraft, the native bridge, or the Java probe.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true, Position = 0)]
    [string]$JsonlPath,

    # Optional: only accept MATCH_STARTED lines that carry this runId.
    [string]$RunId = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function Write-Result {
    param([string]$Status, [string]$Message, [int]$Code)
    Write-Host ("{0}: {1}" -f $Status, $Message)
    exit $Code
}

function Test-JsonValuePresent {
    param($Value)
    if ($null -eq $Value) { return $false }
    # ConvertFrom-Json may produce empty string for ""; treat empty string as missing.
    if ($Value -is [string] -and [string]::IsNullOrWhiteSpace($Value)) { return $false }
    return $true
}

if (-not (Test-Path -LiteralPath $JsonlPath -PathType Leaf)) {
    Write-Result -Status "FAIL" -Message "JSONL not found: $JsonlPath" -Code 1
}

$required = @("playerId", "race", "minerals", "supplyUsed", "selfUnitCount")
$matchCount = 0
$passLine = $null
$failReasons = [System.Collections.Generic.List[string]]::new()

$lineNumber = 0
foreach ($raw in Get-Content -LiteralPath $JsonlPath -Encoding utf8) {
    $lineNumber++
    if ([string]::IsNullOrWhiteSpace($raw)) { continue }
    $obj = $null
    try {
        $obj = $raw | ConvertFrom-Json -ErrorAction Stop
    }
    catch {
        $failReasons.Add("line ${lineNumber}: invalid JSON")
        continue
    }

    $event = $null
    if ($null -ne $obj.PSObject.Properties["event"]) {
        $event = [string]$obj.event
    }
    if ($event -ne "MATCH_STARTED") { continue }

    if ($RunId) {
        $lineRun = $null
        if ($null -ne $obj.PSObject.Properties["runId"]) {
            $lineRun = [string]$obj.runId
        }
        if ($lineRun -ne $RunId) { continue }
    }

    $matchCount++
    $missing = @()
    foreach ($key in $required) {
        $prop = $obj.PSObject.Properties[$key]
        if ($null -eq $prop -or -not (Test-JsonValuePresent -Value $prop.Value)) {
            $missing += $key
        }
    }
    if ($missing.Count -eq 0) {
        $passLine = $lineNumber
        break
    }
    $failReasons.Add(("line {0}: MATCH_STARTED missing/null fields: {1}" -f $lineNumber, ($missing -join ", ")))
}

if ($passLine) {
    $scope = if ($RunId) { "runId=$RunId" } else { "any runId" }
    Write-Result -Status "PASS" `
        -Message ("MATCH_STARTED with non-null {0} at line {1} ({2})" -f ($required -join ","), $passLine, $scope) `
        -Code 0
}

if ($matchCount -eq 0) {
    $hint = if ($RunId) { " for runId=$RunId" } else { "" }
    Write-Result -Status "FAIL" -Message ("No MATCH_STARTED event found in {0}{1}" -f $JsonlPath, $hint) -Code 1
}

$detail = if ($failReasons.Count -gt 0) { "; " + ($failReasons -join "; ") } else { "" }
Write-Result -Status "FAIL" `
    -Message ("MATCH_STARTED present ({0} line(s)) but required fields null/missing{1}" -f $matchCount, $detail) `
    -Code 1
