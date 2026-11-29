# Offline diagnostics tests (MockRoot; no StarCraft).
# Run: pwsh -NoProfile -File tools/diagnostics/Diagnostics.Tests.ps1

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$here = $PSScriptRoot
$repoRoot = Split-Path -Parent (Split-Path -Parent $here)
$failed = 0

function Assert-True {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) {
        Write-Host "FAIL: $Message" -ForegroundColor Red
        $script:failed++
    }
    else {
        Write-Host "PASS: $Message" -ForegroundColor Green
    }
}

function New-MockRoot {
    param([string]$Root)

    if (Test-Path -LiteralPath $Root) {
        Remove-Item -LiteralPath $Root -Recurse -Force
    }

    $scr = Join-Path $Root "scr"
    $bwapi = Join-Path $scr "bwapi-data"
    $bridge = Join-Path $Root "bridge"
    $reports = Join-Path $Root "reports"
    $javaBin = Join-Path $Root "java/bin"

    foreach ($d in @($scr, (Join-Path $bwapi "AI"), (Join-Path $bwapi "read"), (Join-Path $bwapi "write"), $bridge, $reports, $javaBin)) {
        New-Item -ItemType Directory -Force -Path $d | Out-Null
    }

    Set-Content -LiteralPath (Join-Path $scr "StarCraft.exe") -Value "mock-starcraft" -Encoding utf8
    Set-Content -LiteralPath (Join-Path $bridge "pluto-scr.dll") -Value "mock-dll" -Encoding utf8
    Set-Content -LiteralPath (Join-Path $bridge "scr-loader.exe") -Value "mock-loader" -Encoding utf8
    @(
        "[pluto]"
        "jbwapi_server=1"
        "jbwapi_client_wait_ms=3000"
        "speed_ms=0"
        "multiplayer=0"
        "operator_path=C:\Users\SecretOp\StarCraft"
    ) | Set-Content -LiteralPath (Join-Path $bridge "bridge.ini") -Encoding utf8

    $logLines = @(
        '{"stage":"initializing","pid":1,"mode":"jbwapi_server","frame":0}',
        '{"stage":"client_connected","frame":10}',
        '{"stage":"match_start","frame":24}',
        '{"stage":"frame","frame":100,"packets_submitted":50}',
        '{"stage":"match_end","frame":200,"winner":0}'
    )
    # Pad so tail-500 still includes everything but exercises the slicer.
    for ($i = 0; $i -lt 20; $i++) {
        $logLines += ('{{"stage":"frame","frame":{0},"note":"pad"}}' -f (201 + $i))
    }
    $logLines | Set-Content -LiteralPath (Join-Path $bridge "bridge.log") -Encoding utf8

    @(
        "# Match report"
        ""
        "- Bot: PurpleWave"
        "- Path: C:\Users\SecretOp\Documents\match"
        "- Result: win"
    ) | Set-Content -LiteralPath (Join-Path $reports "match_20260101T120000.md") -Encoding utf8

    # Mock java -version (64-bit) — bash stub works on Linux; .cmd sibling for Windows hosts.
    $javaStub = Join-Path $javaBin "java"
    $javaCmd = Join-Path $javaBin "java.cmd"
    @'
#!/usr/bin/env bash
echo 'openjdk version "1.8.0_402"' 1>&2
echo 'OpenJDK Runtime Environment (Temurin)(build 1.8.0_402-b06)' 1>&2
echo 'OpenJDK 64-Bit Server VM (Temurin)(build 25.402-b06, mixed mode)' 1>&2
exit 0
'@ | Set-Content -LiteralPath $javaStub -Encoding utf8
    @'
@echo off
echo openjdk version "1.8.0_402" 1>&2
echo OpenJDK Runtime Environment (Temurin)(build 1.8.0_402-b06) 1>&2
echo OpenJDK 64-Bit Server VM (Temurin)(build 25.402-b06, mixed mode) 1>&2
exit /b 0
'@ | Set-Content -LiteralPath $javaCmd -Encoding utf8

    if ($IsWindows) {
        # Prefer .cmd on Windows so -version works without bash.
        Copy-Item -LiteralPath $javaCmd -Destination $javaStub -Force
    }
    else {
        & chmod +x $javaStub 2>$null
    }

    return [pscustomobject]@{
        Root    = $Root
        Java    = $javaStub
        Bridge  = $bridge
        Reports = $reports
        Scr     = $scr
    }
}

Write-Host ("RepoRoot={0}" -f $repoRoot)
Assert-True ($PSVersionTable.PSVersion.Major -ge 7) ("PowerShell 7+ (got {0})" -f $PSVersionTable.PSVersion)

$check = Join-Path $here "Check-Environment.ps1"
$collect = Join-Path $here "Collect-Bundle.ps1"
Assert-True (Test-Path -LiteralPath $check) "Check-Environment.ps1 exists"
Assert-True (Test-Path -LiteralPath $collect) "Collect-Bundle.ps1 exists"

$mockRoot = Join-Path ([IO.Path]::GetTempPath()) ("pw-diag-mock-" + [guid]::NewGuid().ToString("N"))
$mock = New-MockRoot -Root $mockRoot
Write-Host ("MockRoot={0}" -f $mock.Root)

# --- Check-Environment: human + exit 0 (WARN for 64-bit Java is OK) ---
& pwsh -NoProfile -File $check -MockRoot $mock.Root -Offline 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 0) ("Check-Environment MockRoot exit 0 (code={0})" -f $LASTEXITCODE)

# --- Check-Environment: JSON shape ---
$jsonText = & pwsh -NoProfile -File $check -MockRoot $mock.Root -Offline -Json 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) ("Check-Environment -Json exit 0 (code={0})" -f $LASTEXITCODE)
$envObj = $null
try {
    $envObj = $jsonText | ConvertFrom-Json -ErrorAction Stop
}
catch {
    Write-Host ("JSON parse error: {0}" -f $_.Exception.Message)
}
Assert-True ($null -ne $envObj) "JSON parses"
Assert-True ($null -ne $envObj.Checks) "JSON has Checks"
Assert-True ($envObj.Summary.Fail -eq 0) ("Summary.Fail=0 (got {0})" -f $envObj.Summary.Fail)

$byName = @{}
foreach ($c in @($envObj.Checks)) {
    $byName[$c.Name] = $c
}
Assert-True ($byName.ContainsKey("PowerShell") -and $byName["PowerShell"].Status -eq "PASS") "PowerShell PASS"
Assert-True ($byName.ContainsKey("ScrPath") -and $byName["ScrPath"].Status -eq "PASS") "ScrPath PASS"
Assert-True ($byName.ContainsKey("BwapiData") -and $byName["BwapiData"].Status -eq "PASS") "BwapiData PASS"
Assert-True ($byName.ContainsKey("PlutoScrDll") -and $byName["PlutoScrDll"].Status -eq "PASS") "PlutoScrDll PASS"
Assert-True ($byName.ContainsKey("ScrLoader") -and $byName["ScrLoader"].Status -eq "PASS") "ScrLoader PASS"
Assert-True ($byName.ContainsKey("BridgeIni") -and $byName["BridgeIni"].Status -eq "PASS") "BridgeIni PASS"
Assert-True ($byName.ContainsKey("BridgeLog") -and $byName["BridgeLog"].Status -eq "PASS") "BridgeLog PASS"
Assert-True ($byName.ContainsKey("LeftoverJava") -and $byName["LeftoverJava"].Status -eq "SKIP") "LeftoverJava SKIP under MockRoot"
Assert-True ($byName.ContainsKey("Java") -and $byName["Java"].Status -in @("PASS", "WARN")) ("Java PASS/WARN (got {0})" -f $byName["Java"].Status)

# --- Missing DLL → FAIL ---
$badRoot = Join-Path ([IO.Path]::GetTempPath()) ("pw-diag-bad-" + [guid]::NewGuid().ToString("N"))
$bad = New-MockRoot -Root $badRoot
Remove-Item -LiteralPath (Join-Path $bad.Bridge "pluto-scr.dll") -Force
& pwsh -NoProfile -File $check -MockRoot $bad.Root -Offline -Json 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 1) ("Missing DLL → exit 1 (code={0})" -f $LASTEXITCODE)

# --- Collect-Bundle + Sanitize ---
$zipPath = Join-Path ([IO.Path]::GetTempPath()) ("pw-diag-bundle-" + [guid]::NewGuid().ToString("N") + ".zip")
& pwsh -NoProfile -File $collect `
    -MockRoot $mock.Root `
    -Offline `
    -Sanitize `
    -OutPath $zipPath 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 0) ("Collect-Bundle exit 0 (code={0})" -f $LASTEXITCODE)
Assert-True (Test-Path -LiteralPath $zipPath -PathType Leaf) "zip exists"

$extract = Join-Path ([IO.Path]::GetTempPath()) ("pw-diag-extract-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $extract | Out-Null
Expand-Archive -LiteralPath $zipPath -DestinationPath $extract -Force

Assert-True (Test-Path -LiteralPath (Join-Path $extract "environment.json")) "bundle has environment.json"
Assert-True (Test-Path -LiteralPath (Join-Path $extract "bridge.ini")) "bundle has bridge.ini"
Assert-True (Test-Path -LiteralPath (Join-Path $extract "bridge.log.tail.txt")) "bundle has bridge.log.tail.txt"
Assert-True (Test-Path -LiteralPath (Join-Path $extract "match_20260101T120000.md")) "bundle has latest match md"
Assert-True (Test-Path -LiteralPath (Join-Path $extract "manifest.json")) "bundle has manifest.json"

$iniText = Get-Content -LiteralPath (Join-Path $extract "bridge.ini") -Raw -Encoding utf8
Assert-True ($iniText -notmatch "SecretOp") "Sanitize redacts username in bridge.ini"
Assert-True ($iniText -match "<USER>") "Sanitize leaves <USER> placeholder"

$matchText = Get-Content -LiteralPath (Join-Path $extract "match_20260101T120000.md") -Raw -Encoding utf8
Assert-True ($matchText -notmatch "SecretOp") "Sanitize redacts username in match md"

$tailText = Get-Content -LiteralPath (Join-Path $extract "bridge.log.tail.txt") -Raw -Encoding utf8
Assert-True ($tailText -match "match_end") "log tail retains match_end"

# cleanup
Remove-Item -LiteralPath $mockRoot -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $badRoot -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $zipPath -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $extract -Recurse -Force -ErrorAction SilentlyContinue

if ($failed -gt 0) {
    Write-Host ("{0} diagnostics test(s) failed" -f $failed) -ForegroundColor Red
    exit 1
}
Write-Host "All diagnostics tests passed" -ForegroundColor Green
exit 0
