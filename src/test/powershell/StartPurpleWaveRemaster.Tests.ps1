# Offline/MOCK smoke tests for Start-PurpleWaveRemaster.ps1.
# No live SCR / no real inject. Run: pwsh -File src/test/powershell/StartPurpleWaveRemaster.Tests.ps1

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Resolve-Path (Join-Path $PSScriptRoot "../../..")
$failed = 0
$pwsh = (Get-Command pwsh).Source
$startScript = Join-Path $repoRoot "scripts/Start-PurpleWaveRemaster.ps1"
$mockRemaster = Join-Path $PSScriptRoot "mock-remaster.ps1"
$mockNative = Join-Path $PSScriptRoot "mock-native-bridge-attach.ps1"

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
    $d = Join-Path ([IO.Path]::GetTempPath()) ("pw-start-" + [guid]::NewGuid())
    New-Item -ItemType Directory -Force -Path $d | Out-Null
    return $d
}

Write-Host "RepoRoot=$repoRoot"

# --- Bad JavaPath ---
$work1 = New-TempDir
& $pwsh -NoProfile -File $startScript `
    -JavaPath "/definitely/missing/java.exe" `
    -GameWorkingDirectory $work1 `
    -TestStarCraftPid 4242 `
    -SkipAttach `
    -TestRemasterScript $mockRemaster `
    -Force 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 1) "Bad JavaPath exits 1 (code=$LASTEXITCODE)"
Remove-Item -LiteralPath $work1 -Recurse -Force -ErrorAction SilentlyContinue

# --- Missing StarCraft.exe auto-start path (no running SCR, no TestStarCraftPid) ---
$workMissingExe = New-TempDir
# Unique process name so we never collide with a real StarCraft on a Win host.
$missingOut = & $pwsh -NoProfile -File $startScript `
    -JavaPath (Get-Command java).Source `
    -GameWorkingDirectory $workMissingExe `
    -TestStarCraftProcessName "DefinitelyNotStarCraft-PwStartTest" `
    -SkipAttach `
    -SkipMenuPrompt `
    -StarCraftStartTimeoutMs 1000 `
    -TestRemasterScript $mockRemaster `
    -Force 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 5) "Missing StarCraft.exe auto-start exits 5 (code=$LASTEXITCODE)"
Assert-True ($missingOut -match "StarCraft.exe not found" -or $missingOut -match "auto-start") `
    "Missing StarCraft.exe message mentions auto-start"
Remove-Item -LiteralPath $workMissingExe -Recurse -Force -ErrorAction SilentlyContinue

# --- SkipAttach path with MOCK remaster (pretend SCR already running) ---
$workSkip = New-TempDir
$dumpSkip = Join-Path $workSkip "remaster-dump.txt"
$env:MOCK_REMASTER_DUMP = $dumpSkip
$testPid = 51515
$testTicks = [datetime]::UtcNow.Ticks
& $pwsh -NoProfile -File $startScript `
    -JavaPath (Get-Command java).Source `
    -GameWorkingDirectory $workSkip `
    -TestStarCraftPid $testPid `
    -TestStarCraftStartTicks $testTicks `
    -SkipAttach `
    -TestRemasterScript $mockRemaster `
    -Force 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 0) "SkipAttach + TestStarCraftPid exits 0 (code=$LASTEXITCODE)"
Assert-True (Test-Path -LiteralPath $dumpSkip) "MOCK remaster dump written"
if (Test-Path -LiteralPath $dumpSkip) {
    $dumpText = Get-Content -LiteralPath $dumpSkip -Raw
    Assert-True ($dumpText -match "ServerProcessId=$testPid") "Remaster got ServerProcessId=$testPid"
    Assert-True ($dumpText -match [regex]::Escape("GameWorkingDirectory=$workSkip")) "Remaster got GameWorkingDirectory"
}
Remove-Item -LiteralPath $workSkip -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_REMASTER_DUMP -ErrorAction SilentlyContinue

# --- Attach path calls MOCK native bridge with attach-menu + ticks ---
$workAttach = New-TempDir
$bridgeDir = Join-Path $workAttach "bridge"
New-Item -ItemType Directory -Force -Path $bridgeDir | Out-Null
# Minimal placeholder files so Resolve-BridgeDir accepts the dir when script resolves it.
# (MOCK native bridge does not read PE; Start script only resolves path when not SkipAttach.)
Set-Content -LiteralPath (Join-Path $bridgeDir "pluto-scr.dll") -Value "mock" -Encoding utf8
Set-Content -LiteralPath (Join-Path $bridgeDir "scr-loader.exe") -Value "mock" -Encoding utf8
$nativeDump = Join-Path $workAttach "native-dump.txt"
$remasterDump = Join-Path $workAttach "remaster-dump.txt"
$env:MOCK_NATIVE_DUMP = $nativeDump
$env:MOCK_REMASTER_DUMP = $remasterDump
$attachPid = 61616
$attachTicks = 638000000000000000L
& $pwsh -NoProfile -File $startScript `
    -JavaPath (Get-Command java).Source `
    -GameWorkingDirectory $workAttach `
    -BridgeDir $bridgeDir `
    -LogDirectory (Join-Path $workAttach "logs") `
    -TestStarCraftPid $attachPid `
    -TestStarCraftStartTicks $attachTicks `
    -TestNativeBridgeScript $mockNative `
    -TestRemasterScript $mockRemaster `
    -Force 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 0) "Attach + MOCK native/remaster exits 0 (code=$LASTEXITCODE)"
Assert-True (Test-Path -LiteralPath $nativeDump) "MOCK native dump written"
if (Test-Path -LiteralPath $nativeDump) {
    $n = Get-Content -LiteralPath $nativeDump -Raw
    Assert-True ($n -match "StarCraftPid=$attachPid") "Native got StarCraftPid"
    Assert-True ($n -match "AttachMode=attach-menu") "Native got AttachMode=attach-menu"
    Assert-True ($n -match "TargetStartTimeTicks=$attachTicks") "Native got TargetStartTimeTicks"
    Assert-True ($n -match "EnsureBridgeIni=True") "Native got EnsureBridgeIni"
}
if (Test-Path -LiteralPath $remasterDump) {
    $r = Get-Content -LiteralPath $remasterDump -Raw
    Assert-True ($r -match "ServerProcessId=$attachPid") "Remaster after attach got ServerProcessId"
}
Remove-Item -LiteralPath $workAttach -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_NATIVE_DUMP -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_REMASTER_DUMP -ErrorAction SilentlyContinue

# --- Leftover java without -Force → exit 9 ---
$javaCmd = Get-Command java -ErrorAction SilentlyContinue
$javacCmd = Get-Command javac -ErrorAction SilentlyContinue
if ($null -ne $javaCmd -and $null -ne $javacCmd) {
    $sleepDir = New-TempDir
    $src = Join-Path $sleepDir "SleepMain.java"
    @'
public class SleepMain {
  public static void main(String[] args) throws Exception {
    Thread.sleep(120000);
  }
}
'@ | Set-Content -LiteralPath $src -Encoding utf8
    & javac -encoding UTF-8 $src 2>&1 | Out-Null
    $javaProc = Start-Process -FilePath $javaCmd.Source -ArgumentList @("-cp", $sleepDir, "SleepMain") -PassThru
    Start-Sleep -Milliseconds 400
    $workJava = New-TempDir
    & $pwsh -NoProfile -File $startScript `
        -JavaPath $javaCmd.Source `
        -GameWorkingDirectory $workJava `
        -TestStarCraftPid 71717 `
        -SkipAttach `
        -TestRemasterScript $mockRemaster 2>&1 | Out-Null
    Assert-True ($LASTEXITCODE -eq 9) "Leftover java without -Force exits 9 (code=$LASTEXITCODE)"

    # --- Same leftover with -Force then SkipAttach succeeds ---
    $env:MOCK_REMASTER_DUMP = (Join-Path $workJava "remaster-dump.txt")
    & $pwsh -NoProfile -File $startScript `
        -JavaPath $javaCmd.Source `
        -GameWorkingDirectory $workJava `
        -TestStarCraftPid 71717 `
        -SkipAttach `
        -TestRemasterScript $mockRemaster `
        -Force 2>&1 | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) "Leftover java with -Force then SkipAttach exits 0 (code=$LASTEXITCODE)"
    try { Stop-Process -Id $javaProc.Id -Force -ErrorAction SilentlyContinue } catch { }
    Remove-Item -LiteralPath $sleepDir -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $workJava -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item Env:MOCK_REMASTER_DUMP -ErrorAction SilentlyContinue
}
else {
    Write-Host "SKIP: javac/java unavailable for leftover-java Force tests"
}

# --- Script documents -launch auto-start ---
$header = Get-Content -LiteralPath $startScript -Raw
Assert-True ($header -match '-ArgumentList "-launch"' -or $header -match "-ArgumentList `"-launch`"") `
    "Script documents/uses -ArgumentList -launch"
Assert-True ($header -match "Start-Process") "Script uses Start-Process for auto-start"

if ($failed -gt 0) {
    Write-Host "$failed Start-PurpleWaveRemaster smoke test(s) failed" -ForegroundColor Red
    exit 1
}
Write-Host "All Start-PurpleWaveRemaster smoke tests passed" -ForegroundColor Green
exit 0
