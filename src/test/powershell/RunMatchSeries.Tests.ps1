# Offline tests for Run-MatchSeries.ps1 (syntax + WhatIf/mock-log aggregate).
# Run: pwsh -File src/test/powershell/RunMatchSeries.Tests.ps1

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Resolve-Path (Join-Path $PSScriptRoot "../../..")
$failed = 0
$pwsh = (Get-Command pwsh).Source
$seriesScript = Join-Path $repoRoot "scripts/Run-MatchSeries.ps1"
$exportScript = Join-Path $repoRoot "scripts/Export-MatchReport.ps1"
$startScript = Join-Path $repoRoot "scripts/Start-RemasterBot.ps1"
$fixtureWin = Join-Path $PSScriptRoot "fixtures/sample-bridge.log.txt"
$fixtureLoss = Join-Path $PSScriptRoot "fixtures/sample-bridge-loss.log.txt"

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

function New-TempDir {
    $d = Join-Path ([IO.Path]::GetTempPath()) ("pw-series-" + [guid]::NewGuid())
    New-Item -ItemType Directory -Force -Path $d | Out-Null
    return $d
}

function Assert-Parses {
    param([string]$Path, [string]$Label)
    $tokens = $null
    $errors = $null
    $null = [System.Management.Automation.Language.Parser]::ParseFile($Path, [ref]$tokens, [ref]$errors)
    Assert-True (@($errors).Count -eq 0) "$Label parses with no errors"
    if (@($errors).Count -gt 0) {
        foreach ($e in $errors) { Write-Host ("  parse: {0}" -f $e) -ForegroundColor Yellow }
    }
}

Write-Host "RepoRoot=$repoRoot"

Assert-True (Test-Path -LiteralPath $seriesScript) "Run-MatchSeries.ps1 present"
Assert-True (Test-Path -LiteralPath $exportScript) "Export-MatchReport.ps1 present (PR #24 dep)"
Assert-True (Test-Path -LiteralPath $startScript) "Start-RemasterBot.ps1 present (PR #24 dep)"
Assert-True (Test-Path -LiteralPath $fixtureWin) "win fixture present"

Assert-Parses -Path $seriesScript -Label "Run-MatchSeries.ps1"

Assert-True (Test-Path -LiteralPath $fixtureLoss) "loss fixture present"

# --- WhatIf without mocks: planned skipped games + series reports ---
$outWhatIf = New-TempDir
$tsWhatIf = "20260102_100000"
& $pwsh -NoProfile -File $seriesScript `
    -WhatIf `
    -Games 3 `
    -SeriesName "whatif-empty" `
    -ReportsDirectory $outWhatIf `
    -Timestamp $tsWhatIf `
    -BotName PurpleWave `
    -BotType JavaJar 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 0) "WhatIf empty exits 0 (code=$LASTEXITCODE)"
$mdEmpty = Join-Path $outWhatIf "series_$tsWhatIf.md"
$jsonEmpty = Join-Path $outWhatIf "series_$tsWhatIf.json"
Assert-True (Test-Path -LiteralPath $mdEmpty) "WhatIf empty wrote series md"
Assert-True (Test-Path -LiteralPath $jsonEmpty) "WhatIf empty wrote series json"
if (Test-Path -LiteralPath $jsonEmpty) {
    $j = Get-Content -LiteralPath $jsonEmpty -Raw | ConvertFrom-Json
    Assert-True ($j.PlannedGames -eq 3) "WhatIf empty PlannedGames=3"
    Assert-True ($j.Incomplete -eq 3) "WhatIf empty Incomplete=3"
    Assert-True ($j.Wins -eq 0 -and $j.Losses -eq 0) "WhatIf empty W/L=0"
    Assert-True ($j.Scenario.BotRace -eq "Protoss") "Default BotRace Protoss"
    Assert-True ($j.Scenario.OpponentRace -eq "Terran") "Default OpponentRace Terran"
    Assert-True ($j.SeriesName -eq "whatif-empty") "SeriesName preserved"
}

# --- WhatIf + mock-log aggregate (win + loss) ---
$outAgg = New-TempDir
$tsAgg = "20260102_110000"
# Pass logs as one semicolon-joined string so pwsh -File binds cleanly to [string[]].
$mockLogsArg = "{0};{1}" -f $fixtureWin, $fixtureLoss
$aggOut = & $pwsh -NoProfile -File $seriesScript `
    -WhatIf `
    -Games 2 `
    -SeriesName "mock-aggregate" `
    -ReportsDirectory $outAgg `
    -Timestamp $tsAgg `
    -BotName PurpleWave `
    -BotType JavaJar `
    -MockBridgeLogs $mockLogsArg 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) "WhatIf mock aggregate exits 0 (code=$LASTEXITCODE)"
if ($LASTEXITCODE -ne 0) {
    Write-Host "Aggregate failure output:`n$aggOut" -ForegroundColor Yellow
}
$mdAgg = Join-Path $outAgg "series_$tsAgg.md"
$jsonAgg = Join-Path $outAgg "series_$tsAgg.json"
Assert-True (Test-Path -LiteralPath $mdAgg) "Aggregate wrote series md"
Assert-True (Test-Path -LiteralPath $jsonAgg) "Aggregate wrote series json"

if (Test-Path -LiteralPath $jsonAgg) {
    $j = Get-Content -LiteralPath $jsonAgg -Raw | ConvertFrom-Json
    Assert-True ($j.Wins -eq 1) "Aggregate Wins=1 (got $($j.Wins))"
    Assert-True ($j.Losses -eq 1) "Aggregate Losses=1 (got $($j.Losses))"
    Assert-True ($j.Incomplete -eq 0) "Aggregate Incomplete=0 (got $($j.Incomplete))"
    Assert-True ($j.CompletedGames -eq 2) "Aggregate recorded 2 games (got $($j.CompletedGames))"
    Assert-True ($null -ne $j.AvgDurationMinutes) "Aggregate has AvgDurationMinutes"
    Assert-True ($null -ne $j.AvgBridgeApm) "Aggregate has AvgBridgeApm"
    Assert-True ($null -ne $j.MaxBridgeApm) "Aggregate has MaxBridgeApm"
    Assert-True ($null -ne $j.AvgDedupRatioPct) "Aggregate has AvgDedupRatioPct"
    Assert-True ($j.MaxBridgeApm -ge $j.AvgBridgeApm) "MaxBridgeApm >= AvgBridgeApm"
    Assert-True (@($j.Games).Count -eq 2) "Per-game table has 2 rows"
    $g1 = @($j.Games)[0]
    $g2 = @($j.Games)[1]
    Assert-True ($g1.Result -eq "win") "Game1 result win"
    Assert-True ($g2.Result -eq "loss") "Game2 result loss"
}

if (Test-Path -LiteralPath $mdAgg) {
    $mdText = Get-Content -LiteralPath $mdAgg -Raw
    Assert-True ($mdText -match 'Wins') "MD mentions Wins"
    Assert-True ($mdText -match 'Per-game') "MD has per-game section"
    Assert-True ($mdText -match 'Bridge APM') "MD mentions Bridge APM"
    Assert-True ($mdText -match 'Dedup') "MD mentions Dedup"
    Assert-True ($mdText -match 'PurpleWave \(Protoss\) vs Computer \(Terran\)') `
        "MD scenario default string"
}

# Per-game match reports should exist from Export-MatchReport
$match1 = Join-Path $outAgg "match_${tsAgg}_g01.md"
$match2 = Join-Path $outAgg "match_${tsAgg}_g02.md"
Assert-True (Test-Path -LiteralPath $match1) "Per-game match report g01"
Assert-True (Test-Path -LiteralPath $match2) "Per-game match report g02"
$hist = Join-Path $outAgg "history.csv"
Assert-True (Test-Path -LiteralPath $hist) "history.csv appended"

# --- Defaults: -Games 5, -MaxGameMinutes 45 present on param block ---
$ast = $null
$tokens = $null
$errs = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile($seriesScript, [ref]$tokens, [ref]$errs)
$paramText = Get-Content -LiteralPath $seriesScript -Raw
Assert-True ($paramText -match '\$Games\s*=\s*5') "Default -Games 5"
Assert-True ($paramText -match '\$MaxGameMinutes\s*=\s*45') "Default -MaxGameMinutes 45"
Assert-True ($paramText -match '\$BotType\s*=\s*"JavaJar"') "Default -BotType JavaJar"
Assert-True ($paramText -match '\$SeriesName') "Has -SeriesName"
Assert-True ($paramText -match 'Start-RemasterBot') "Calls Start-RemasterBot"
Assert-True ($paramText -match 'Export-MatchReport') "Calls Export-MatchReport"
Assert-True ($paramText -match 'SingleMatch') "Uses -SingleMatch per game"
Assert-True ($paramText -match 'series_') "Writes series_ reports"

# --- MOCK launcher path: Start-RemasterBot + fixture log inject ---
$outMockLaunch = New-TempDir
$bridgeDir = Join-Path $outMockLaunch "bridge"
New-Item -ItemType Directory -Force -Path $bridgeDir | Out-Null
Copy-Item -LiteralPath $fixtureWin -Destination (Join-Path $bridgeDir "bridge.log") -Force
Set-Content -LiteralPath (Join-Path $bridgeDir "pluto-scr.dll") -Value "mock" -Encoding utf8
$mockRemaster = Join-Path $PSScriptRoot "mock-remaster.ps1"
$dump = Join-Path $outMockLaunch "remaster-dump.txt"
$reports = Join-Path $outMockLaunch "reports"
$tsLaunch = "20260102_120000"
$env:MOCK_REMASTER_DUMP = $dump
$launchOut = & $pwsh -NoProfile -File $seriesScript `
    -Games 1 `
    -SeriesName "mock-launch" `
    -BotType JavaJar `
    -BotName TestJar `
    -JavaPath (Get-Command java -ErrorAction SilentlyContinue).Source `
    -BridgeDir $bridgeDir `
    -GameWorkingDirectory $outMockLaunch `
    -ReportsDirectory $reports `
    -Timestamp $tsLaunch `
    -MaxGameMinutes 1 `
    -TimeoutGraceMs 2000 `
    -SkipAttach `
    -Force `
    -TestStarCraftPid 4242 `
    -TestRemasterScript $mockRemaster 2>&1 | Out-String
$launchCode = $LASTEXITCODE
Remove-Item Env:MOCK_REMASTER_DUMP -ErrorAction SilentlyContinue

# Java may be missing on some agents; still assert series artifacts when launch path ran.
if (-not (Get-Command java -ErrorAction SilentlyContinue)) {
    Write-Host "SKIP: java missing for MOCK launcher series path"
}
else {
    Assert-True ($launchCode -eq 0 -or $launchCode -eq 3) "MOCK launch series exits 0/3 (code=$launchCode)"
    if ($launchCode -ne 0) {
        Write-Host "MOCK launch output:`n$launchOut" -ForegroundColor Yellow
    }
    $jsonLaunch = Join-Path $reports "series_$tsLaunch.json"
    Assert-True (Test-Path -LiteralPath $jsonLaunch) "MOCK launch wrote series json"
    if (Test-Path -LiteralPath $jsonLaunch) {
        $jl = Get-Content -LiteralPath $jsonLaunch -Raw | ConvertFrom-Json
        Assert-True ($jl.SeriesName -eq "mock-launch") "MOCK launch series name"
        Assert-True (@($jl.Games).Count -eq 1) "MOCK launch one game row"
    }
    Assert-True (Test-Path -LiteralPath $dump) "MOCK remaster dump written"
}

Remove-Item -LiteralPath $outWhatIf -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $outAgg -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $outMockLaunch -Recurse -Force -ErrorAction SilentlyContinue

if ($failed -gt 0) {
    Write-Host "$failed Run-MatchSeries test(s) failed" -ForegroundColor Red
    exit 1
}
Write-Host "All Run-MatchSeries tests passed" -ForegroundColor Green
exit 0
