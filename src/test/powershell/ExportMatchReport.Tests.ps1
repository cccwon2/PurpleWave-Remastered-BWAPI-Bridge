# Offline parser tests for Export-MatchReport.ps1.
# Run: pwsh -File src/test/powershell/ExportMatchReport.Tests.ps1

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Resolve-Path (Join-Path $PSScriptRoot "../../..")
$failed = 0
$pwsh = (Get-Command pwsh).Source
$exportScript = Join-Path $repoRoot "scripts/Export-MatchReport.ps1"
$fixture = Join-Path $PSScriptRoot "fixtures/sample-bridge.log.txt"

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
    $d = Join-Path ([IO.Path]::GetTempPath()) ("pw-report-" + [guid]::NewGuid())
    New-Item -ItemType Directory -Force -Path $d | Out-Null
    return $d
}

Write-Host "RepoRoot=$repoRoot"

Assert-True (Test-Path -LiteralPath $exportScript) "Export-MatchReport.ps1 present"
Assert-True (Test-Path -LiteralPath $fixture) "sample-bridge.log.txt fixture present"

# --- Syntax check ---
$tokens = $null
$errors = $null
$null = [System.Management.Automation.Language.Parser]::ParseFile($exportScript, [ref]$tokens, [ref]$errors)
Assert-True (@($errors).Count -eq 0) "Export-MatchReport.ps1 parses with no errors"

# --- Missing log exits 2 ---
& $pwsh -NoProfile -File $exportScript -BridgeLog "/definitely/missing/bridge.log" 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 2) "Missing BridgeLog exits 2 (code=$LASTEXITCODE)"

# --- Parse fixture → markdown + history.csv ---
$outDir = New-TempDir
$ts = "20260101_120000"
& $pwsh -NoProfile -File $exportScript `
    -BridgeLog $fixture `
    -ReportsDirectory $outDir `
    -BotName "SampleBot" `
    -BotType "JavaJar" `
    -Timestamp $ts 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 0) "Fixture parse exits 0 (code=$LASTEXITCODE)"

$md = Join-Path $outDir "match_$ts.md"
$csv = Join-Path $outDir "history.csv"
Assert-True (Test-Path -LiteralPath $md) "Wrote match_$ts.md"
Assert-True (Test-Path -LiteralPath $csv) "Wrote history.csv"

if (Test-Path -LiteralPath $md) {
    $text = Get-Content -LiteralPath $md -Raw
    Assert-True ($text -match 'SampleBot') "Report names bot"
    Assert-True ($text -match 'win') "Report shows win"
    Assert-True ($text -match '1440') "Report shows duration frames"
    Assert-True ($text -match 'Select' -or $text -match 'Move_RC_Position' -or $text -match 'Train') `
        "Report lists top opcodes"
    Assert-True ($text -match 'Dedup' -or $text -match 'dedup') "Report mentions dedup"
    Assert-True ($text -match 'Bridge APM' -or $text -match 'apm') "Report mentions APM"
}

if (Test-Path -LiteralPath $csv) {
    $csvText = Get-Content -LiteralPath $csv -Raw
    Assert-True ($csvText -match 'exported_utc') "CSV has header"
    Assert-True ($csvText -match 'SampleBot') "CSV row has bot name"
    Assert-True ($csvText -match 'win') "CSV row has result"
}

# --- Second export appends history ---
& $pwsh -NoProfile -File $exportScript `
    -BridgeLog $fixture `
    -ReportsDirectory $outDir `
    -BotName "SampleBot" `
    -BotType "JavaJar" `
    -Timestamp "20260101_120001" 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 0) "Second export exits 0"
$csvLines = @(Get-Content -LiteralPath $csv | Where-Object { $_ -and $_ -notmatch '^exported_utc' })
Assert-True ($csvLines.Count -eq 2) "history.csv has 2 data rows (got $($csvLines.Count))"

Remove-Item -LiteralPath $outDir -Recurse -Force -ErrorAction SilentlyContinue

# --- PassThru / stats content via markdown (cross-process object types are lossy) ---
$passDir = New-TempDir
& $pwsh -NoProfile -File $exportScript `
    -BridgeLog $fixture `
    -ReportsDirectory $passDir `
    -BotName "PassThruBot" `
    -BotType "NativeExe" `
    -Timestamp "20260101_130000" 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 0) "Stats export exits 0"
$passMd = Join-Path $passDir "match_20260101_130000.md"
Assert-True (Test-Path -LiteralPath $passMd) "PassThruBot report written"
if (Test-Path -LiteralPath $passMd) {
    $pt = Get-Content -LiteralPath $passMd -Raw
    Assert-True ($pt -match 'PassThruBot') "Stats report names PassThruBot"
    Assert-True ($pt -match 'NativeExe') "Stats report names BotType"
    Assert-True ($pt -match '\| Result \| win \|') "Stats report Result=win"
    Assert-True ($pt -match '1440 frames') "Stats report DurationFrames=1440"
    Assert-True ($pt -match '\| Packets submitted \| 18 \|') "Stats report PacketsSubmitted=18"
    Assert-True ($pt -match '12/30') "Stats report dedup 12/30"
    Assert-True ($pt -match '6/30') "Stats report rate-limit 6/30"
    Assert-True ($pt -match 'Select' -or $pt -match 'Move_RC_Position' -or $pt -match 'Train') `
        "Stats report has top opcodes"
    Assert-True ($pt -match '\| Bridge APM est\. \| 18 \|') "Stats report BridgeApmEstimate=18 (packets/game_minutes)"
}
Remove-Item -LiteralPath $passDir -Recurse -Force -ErrorAction SilentlyContinue

if ($failed -gt 0) {
    Write-Host "$failed Export-MatchReport smoke test(s) failed" -ForegroundColor Red
    exit 1
}
Write-Host "All Export-MatchReport smoke tests passed" -ForegroundColor Green
exit 0
