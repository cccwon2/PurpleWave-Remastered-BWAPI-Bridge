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

# --- Rematch restart loop (default): SCR "alive" once after first exit → 2 Run-Remaster calls ---
$workLoop = New-TempDir
$dumpLoop = Join-Path $workLoop "remaster-dump.txt"
$env:MOCK_REMASTER_DUMP = $dumpLoop
$env:MOCK_REMASTER_APPEND = "1"
Remove-Item Env:MOCK_REMASTER_EXIT_CODE -ErrorAction SilentlyContinue
$loopOut = & $pwsh -NoProfile -File $startScript `
    -JavaPath (Get-Command java).Source `
    -GameWorkingDirectory $workLoop `
    -TestStarCraftPid 81818 `
    -SkipAttach `
    -TestRemasterScript $mockRemaster `
    -TestAliveAfterExits 1 `
    -RematchRestartDelayMs 50 `
    -Force 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) "Rematch loop exits 0 when SCR dies after restart (code=$LASTEXITCODE)"
Assert-True (Test-Path -LiteralPath $dumpLoop) "Rematch loop dump written"
if (Test-Path -LiteralPath $dumpLoop) {
    $loopDump = Get-Content -LiteralPath $dumpLoop -Raw
    $runMatches = [regex]::Matches($loopDump, '(?m)^Run=')
    Assert-True ($runMatches.Count -eq 2) "Rematch loop invoked Run-Remaster twice (got $($runMatches.Count))"
    Assert-True ($loopDump -match "ServerProcessId=81818") "Rematch loop remaster got ServerProcessId"
}
Assert-True ($loopOut -match "still alive" -or $loopOut -match "restarting for rematch") `
    "Rematch loop logs restart while SCR alive"
Remove-Item -LiteralPath $workLoop -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_REMASTER_DUMP -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_REMASTER_APPEND -ErrorAction SilentlyContinue

# --- -SingleMatch: no restart even if SCR would stay alive ---
$workSingle = New-TempDir
$dumpSingle = Join-Path $workSingle "remaster-dump.txt"
$env:MOCK_REMASTER_DUMP = $dumpSingle
$env:MOCK_REMASTER_APPEND = "1"
& $pwsh -NoProfile -File $startScript `
    -JavaPath (Get-Command java).Source `
    -GameWorkingDirectory $workSingle `
    -TestStarCraftPid 91919 `
    -SkipAttach `
    -TestRemasterScript $mockRemaster `
    -TestAliveAfterExits 5 `
    -RematchRestartDelayMs 50 `
    -SingleMatch `
    -Force 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 0) "-SingleMatch exits 0 (code=$LASTEXITCODE)"
if (Test-Path -LiteralPath $dumpSingle) {
    $singleDump = Get-Content -LiteralPath $dumpSingle -Raw
    $singleRuns = [regex]::Matches($singleDump, '(?m)^Run=')
    Assert-True ($singleRuns.Count -eq 1) "-SingleMatch invoked Run-Remaster once (got $($singleRuns.Count))"
}
else {
    Assert-True $false "-SingleMatch dump missing"
}
Remove-Item -LiteralPath $workSingle -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_REMASTER_DUMP -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_REMASTER_APPEND -ErrorAction SilentlyContinue

# --- Rematch loop restarts even when Run-Remaster exits non-zero (MATCH_ENDED / winerr 109) ---
$workFail = New-TempDir
$dumpFail = Join-Path $workFail "remaster-dump.txt"
$env:MOCK_REMASTER_DUMP = $dumpFail
$env:MOCK_REMASTER_APPEND = "1"
$env:MOCK_REMASTER_EXIT_CODE = "109"
$failOut = & $pwsh -NoProfile -File $startScript `
    -JavaPath (Get-Command java).Source `
    -GameWorkingDirectory $workFail `
    -TestStarCraftPid 92020 `
    -SkipAttach `
    -TestRemasterScript $mockRemaster `
    -TestAliveAfterExits 1 `
    -RematchRestartDelayMs 50 `
    -Force 2>&1 | Out-String
# After second exit SCR "dead" → propagate last non-zero code
Assert-True ($LASTEXITCODE -eq 109) "Rematch loop propagates last exit when SCR dies (code=$LASTEXITCODE)"
if (Test-Path -LiteralPath $dumpFail) {
    $failDump = Get-Content -LiteralPath $dumpFail -Raw
    $failRuns = [regex]::Matches($failDump, '(?m)^Run=')
    Assert-True ($failRuns.Count -eq 2) "Non-zero rematch still restarted once (got $($failRuns.Count))"
}
Assert-True ($failOut -match "restarting for rematch" -or $failOut -match "still alive") `
    "Non-zero exit still triggers rematch restart while SCR alive"
Remove-Item -LiteralPath $workFail -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_REMASTER_DUMP -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_REMASTER_APPEND -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_REMASTER_EXIT_CODE -ErrorAction SilentlyContinue

# --- Compat wrapper forwards to Start-RemasterBot; implementation lives there ---
$genericScript = Join-Path $repoRoot "scripts/Start-RemasterBot.ps1"
Assert-True (Test-Path -LiteralPath $genericScript) "Start-RemasterBot.ps1 present"
$wrapHeader = Get-Content -LiteralPath $startScript -Raw
Assert-True ($wrapHeader -match 'Start-RemasterBot\.ps1') "Compat wrapper calls Start-RemasterBot.ps1"
Assert-True ($wrapHeader -match '\$SingleMatch') "Wrapper exposes -SingleMatch"
Assert-True ($wrapHeader -match 'RematchRestartDelayMs') "Wrapper exposes RematchRestartDelayMs"
Assert-True ($wrapHeader -match '\$WaitForEnter') "Wrapper exposes -WaitForEnter"
Assert-True ($wrapHeader -match 'AutoAttachDelaySeconds') "Wrapper exposes AutoAttachDelaySeconds"

$header = Get-Content -LiteralPath $genericScript -Raw
Assert-True ($header -match '-ArgumentList "-launch"' -or $header -match "-ArgumentList `"-launch`"") `
    "Generic script documents/uses -ArgumentList -launch"
Assert-True ($header -match "Start-Process") "Generic script uses Start-Process for auto-start"
Assert-True ($header -match 'CancelKeyPress') "Generic script registers Ctrl+C CancelKeyPress handler"
Assert-True ($header -match 'MainWindowHandle') "Generic script polls MainWindowHandle for auto-attach"
Assert-True ($header -match 'Wait-ForStarCraftWindowReady' -or $header -match 'Wait-ForAutoAttachReady') `
    "Generic script defines window-ready wait helper"
Assert-True ($header -match 'WaitForExit' -or $header -match 'must block until its java' -or $header -match 'waiting until java exits') `
    "Generic script documents blocking client / java wait"
Assert-True ($header -match 'Export-MatchReport') "Generic script integrates Export-MatchReport"

# --- Stabilized Run-Remaster.ps1 must block on java + refuse duplicate jar ---
$runRemaster = Join-Path $repoRoot "scripts/Run-Remaster.ps1"
if (-not (Test-Path -LiteralPath $runRemaster)) {
    $runRemaster = Join-Path $repoRoot "docs/purplewave-remaster/Run-Remaster.ps1"
}
Assert-True (Test-Path -LiteralPath $runRemaster) "Run-Remaster.ps1 present"
$rr = Get-Content -LiteralPath $runRemaster -Raw
Assert-True ($rr -match 'WaitForExit') "Run-Remaster waits for java (WaitForExit)"
Assert-True ($rr -match 'Refusing duplicate start') "Run-Remaster refuses duplicate jar java"
Assert-True ($rr -match 'exit 10' -or $rr -match 'exit\s+10') "Run-Remaster duplicate guard exits 10"
Assert-True ($rr -match 'CancelKeyPress') "Run-Remaster handles Ctrl+C while waiting"

if ($failed -gt 0) {
    Write-Host "$failed Start-PurpleWaveRemaster smoke test(s) failed" -ForegroundColor Red
    exit 1
}
Write-Host "All Start-PurpleWaveRemaster smoke tests passed" -ForegroundColor Green
exit 0
