# Offline/MOCK smoke tests for Start-RemasterBot.ps1 (+ syntax of related scripts).
# Run: pwsh -File src/test/powershell/StartRemasterBot.Tests.ps1

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Resolve-Path (Join-Path $PSScriptRoot "../../..")
$failed = 0
$pwsh = (Get-Command pwsh).Source
$startScript = Join-Path $repoRoot "scripts/Start-RemasterBot.ps1"
$pwWrapper = Join-Path $repoRoot "scripts/Start-PurpleWaveRemaster.ps1"
$exportScript = Join-Path $repoRoot "scripts/Export-MatchReport.ps1"
$runRemaster = Join-Path $repoRoot "scripts/Run-Remaster.ps1"
$mockRemaster = Join-Path $PSScriptRoot "mock-remaster.ps1"
$mockNative = Join-Path $PSScriptRoot "mock-native-bridge-attach.ps1"
# Windows CI cannot execute .sh as NativeExe; Linux/mac use the shell mock.
$mockExeClient = if ($IsWindows) {
    Join-Path $PSScriptRoot "mock-native-exe-client.cmd"
}
else {
    Join-Path $PSScriptRoot "mock-native-exe-client.sh"
}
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
    $d = Join-Path ([IO.Path]::GetTempPath()) ("pw-bot-" + [guid]::NewGuid())
    New-Item -ItemType Directory -Force -Path $d | Out-Null
    return $d
}

function Assert-Parses {
    param([string]$Path, [string]$Label)
    $tokens = $null
    $errors = $null
    $null = [System.Management.Automation.Language.Parser]::ParseFile($Path, [ref]$tokens, [ref]$errors)
    Assert-True (@($errors).Count -eq 0) "$Label parses with no errors"
}

Write-Host "RepoRoot=$repoRoot"

Assert-True (Test-Path -LiteralPath $startScript) "Start-RemasterBot.ps1 present"
Assert-True (Test-Path -LiteralPath $pwWrapper) "Start-PurpleWaveRemaster.ps1 present"
Assert-True (Test-Path -LiteralPath $runRemaster) "scripts/Run-Remaster.ps1 present"

Assert-Parses -Path $startScript -Label "Start-RemasterBot.ps1"
Assert-Parses -Path $pwWrapper -Label "Start-PurpleWaveRemaster.ps1"
Assert-Parses -Path $exportScript -Label "Export-MatchReport.ps1"
Assert-Parses -Path $runRemaster -Label "scripts/Run-Remaster.ps1"

# --- Wrapper is thin (calls Start-RemasterBot) ---
$wrapText = Get-Content -LiteralPath $pwWrapper -Raw
Assert-True ($wrapText -match 'Start-RemasterBot\.ps1') "Wrapper references Start-RemasterBot.ps1"
Assert-True ($wrapText -match 'JavaJar') "Wrapper sets BotType JavaJar"
Assert-True ($wrapText -match 'SyncRemasterScript') "Wrapper enables SyncRemasterScript"

# Batch (.cmd) launch must use ProcessStartInfo.Arguments, not ArgumentList (\" breaks cmd /c).
$botSrc = Get-Content -LiteralPath $startScript -Raw
Assert-True ($botSrc -match '\$psi\.Arguments\s*=') "NativeExe batch path sets psi.Arguments"
Assert-True ($botSrc -notmatch 'ArgumentList\.Add\(\(\$cmdParts') `
    "NativeExe batch path does not ArgumentList.Add joined cmdParts"

# --- JavaJar SkipAttach + MOCK remaster ---
$workJar = New-TempDir
$dumpJar = Join-Path $workJar "remaster-dump.txt"
$env:MOCK_REMASTER_DUMP = $dumpJar
& $pwsh -NoProfile -File $startScript `
    -BotType JavaJar `
    -BotName TestJar `
    -JavaPath (Get-Command java).Source `
    -GameWorkingDirectory $workJar `
    -TestStarCraftPid 4242 `
    -SkipAttach `
    -SkipMatchReport `
    -TestRemasterScript $mockRemaster `
    -Force 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 0) "JavaJar SkipAttach exits 0 (code=$LASTEXITCODE)"
Assert-True (Test-Path -LiteralPath $dumpJar) "JavaJar MOCK remaster dump written"
Remove-Item -LiteralPath $workJar -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_REMASTER_DUMP -ErrorAction SilentlyContinue

# --- JavaJar missing jar/script exits 2 ---
$workMissing = New-TempDir
& $pwsh -NoProfile -File $startScript `
    -BotType JavaJar `
    -JavaPath (Get-Command java).Source `
    -GameWorkingDirectory $workMissing `
    -TestStarCraftPid 4243 `
    -SkipAttach `
    -SkipMatchReport `
    -Force 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 2) "JavaJar without JarPath/ClientScript exits 2 (code=$LASTEXITCODE)"
Remove-Item -LiteralPath $workMissing -Recurse -Force -ErrorAction SilentlyContinue

# --- NativeExe via OS mock client (.cmd on Windows, .sh elsewhere) ---
$workExe = New-TempDir
$dumpExe = Join-Path $workExe "exe-dump.txt"
$env:MOCK_NATIVE_EXE_DUMP = $dumpExe
if (-not (Test-Path -LiteralPath $mockExeClient)) {
    Assert-True $false "NativeExe mock missing: $mockExeClient"
}
else {
    if (-not $IsWindows) {
        try { & chmod +x $mockExeClient 2>$null } catch { }
    }
    $nativeOut = & $pwsh -NoProfile -File $startScript `
        -BotType NativeExe `
        -BotName MockNative `
        -ExePath $mockExeClient `
        -ExeArgs "arg1","arg2" `
        -GameWorkingDirectory $workExe `
        -TestStarCraftPid 52525 `
        -SkipAttach `
        -SkipMatchReport `
        -SingleMatch `
        -Force 2>&1 | Out-String
    Assert-True ($LASTEXITCODE -eq 0) "NativeExe SkipAttach exits 0 (code=$LASTEXITCODE)"
    Assert-True (Test-Path -LiteralPath $dumpExe) "NativeExe MOCK dump written"
    if ($LASTEXITCODE -ne 0) {
        Write-Host "NativeExe failure output:`n$nativeOut" -ForegroundColor Yellow
    }
}
Remove-Item -LiteralPath $workExe -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_NATIVE_EXE_DUMP -ErrorAction SilentlyContinue

# --- Comma-joined -ExeArgs (GUI -File form) split into individual process args ---
$workExeComma = New-TempDir
$dumpExeComma = Join-Path $workExeComma "exe-dump.txt"
$env:MOCK_NATIVE_EXE_DUMP = $dumpExeComma
if (-not (Test-Path -LiteralPath $mockExeClient)) {
    Assert-True $false "NativeExe mock missing for comma ExeArgs: $mockExeClient"
}
else {
    if (-not $IsWindows) {
        try { & chmod +x $mockExeClient 2>$null } catch { }
    }
    $commaExeOut = & $pwsh -NoProfile -File $startScript `
        -BotType NativeExe `
        -BotName MockNativeComma `
        -ExePath $mockExeClient `
        -ExeArgs "arg1,arg2" `
        -GameWorkingDirectory $workExeComma `
        -TestStarCraftPid 52527 `
        -SkipAttach `
        -SkipMatchReport `
        -SingleMatch `
        -Force 2>&1 | Out-String
    Assert-True ($LASTEXITCODE -eq 0) "NativeExe comma-joined ExeArgs exits 0 (code=$LASTEXITCODE)"
    Assert-True ($commaExeOut -notmatch "parameter specified more than once") `
        "NativeExe comma-joined ExeArgs did not hit parameter-specified-more-than-once"
    Assert-True (Test-Path -LiteralPath $dumpExeComma) "NativeExe comma ExeArgs dump written"
    if (Test-Path -LiteralPath $dumpExeComma) {
        $exeCommaDump = Get-Content -LiteralPath $dumpExeComma -Raw
        Assert-True ($exeCommaDump -match '(?m)^Args=.*\barg1\b') "Comma ExeArgs split yields arg1"
        Assert-True ($exeCommaDump -match '(?m)^Args=.*\barg2\b') "Comma ExeArgs split yields arg2"
        Assert-True ($exeCommaDump -notmatch '(?m)^Args=.*arg1,arg2') `
            "Comma ExeArgs not passed as single arg1,arg2 token"
    }
    if ($LASTEXITCODE -ne 0) {
        Write-Host "NativeExe comma ExeArgs failure output:`n$commaExeOut" -ForegroundColor Yellow
    }
}
Remove-Item -LiteralPath $workExeComma -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_NATIVE_EXE_DUMP -ErrorAction SilentlyContinue

# --- Comma-joined -JavaArgs (GUI -File form) split into individual java ArgumentList entries ---
# Java path uses ProcessStartInfo.ArgumentList against FileName=java. On Windows a .cmd mock
# does not reliably see ArgumentList in %*, so build a tiny .exe mock there; elsewhere use .sh.
# Log each argv on its own Arg[i]= line so a space-joined single ArgumentList entry is detectable.
$workJarComma = New-TempDir
$dumpJavaComma = Join-Path $workJarComma "java-argv-dump.txt"
$fakeJar = Join-Path $workJarComma "fake.jar"
Set-Content -LiteralPath $fakeJar -Value "fake-jar" -Encoding utf8
$mockJava = $null
$mockJavaReady = $false
if ($IsWindows) {
    $mockJava = Join-Path $workJarComma "mock-java.exe"
    $mockCs = Join-Path $workJarComma "MockJavaDump.cs"
    @'
using System;
using System.IO;
using System.Text;
public static class MockJavaDump {
    public static int Main(string[] args) {
        string dump = Environment.GetEnvironmentVariable("MOCK_JAVA_ARGV_DUMP");
        if (string.IsNullOrEmpty(dump)) {
            Console.Error.WriteLine("mock-java.exe requires MOCK_JAVA_ARGV_DUMP");
            return 2;
        }
        var sb = new StringBuilder();
        // Use \n only — AppendLine() writes \r\n on Windows, which breaks (?m)$ regexes.
        sb.Append("Count=").Append(args.Length).Append("\n");
        for (int i = 0; i < args.Length; i++) {
            sb.Append("Arg[").Append(i).Append("]=").Append(args[i]).Append("\n");
        }
        File.WriteAllText(dump, sb.ToString());
        return 0;
    }
}
'@ | Set-Content -LiteralPath $mockCs -Encoding ascii
    $cscCandidates = @(
        (Join-Path $env:WINDIR "Microsoft.NET\Framework64\v4.0.30319\csc.exe"),
        (Join-Path $env:WINDIR "Microsoft.NET\Framework\v4.0.30319\csc.exe")
    )
    $csc = $cscCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if ($csc) {
        $cscOut = & $csc /nologo /optimize+ /out:$mockJava $mockCs 2>&1 | Out-String
        if ((Test-Path -LiteralPath $mockJava) -and ($LASTEXITCODE -eq 0 -or $null -eq $LASTEXITCODE)) {
            $mockJavaReady = $true
        }
        else {
            Write-Host "mock-java.exe csc failed:`n$cscOut" -ForegroundColor Yellow
        }
    }
    else {
        Write-Host "csc.exe not found; cannot build mock-java.exe" -ForegroundColor Yellow
    }
}
else {
    $mockJava = Join-Path $workJarComma "mock-java.sh"
    @'
#!/usr/bin/env bash
set -euo pipefail
dump="${MOCK_JAVA_ARGV_DUMP:-}"
if [[ -z "$dump" ]]; then
  echo "mock-java.sh requires MOCK_JAVA_ARGV_DUMP" >&2
  exit 2
fi
{
  printf 'Count=%s\n' "$#"
  i=0
  for a in "$@"; do
    printf 'Arg[%s]=%s\n' "$i" "$a"
    i=$((i + 1))
  done
} >"$dump"
exit 0
'@ | Set-Content -LiteralPath $mockJava -Encoding utf8
    try { & chmod +x $mockJava 2>$null } catch { }
    $mockJavaReady = $true
}
if (-not $mockJavaReady) {
    Assert-True $false "JavaJar comma JavaArgs mock binary unavailable"
}
else {
    $env:MOCK_JAVA_ARGV_DUMP = $dumpJavaComma
    $commaJavaOut = & $pwsh -NoProfile -File $startScript `
        -BotType JavaJar `
        -BotName TestJarComma `
        -JavaPath $mockJava `
        -JarPath $fakeJar `
        -JavaArgs "-Xmx512m,-Dfoo=bar" `
        -GameWorkingDirectory $workJarComma `
        -TestStarCraftPid 4244 `
        -SkipAttach `
        -SkipMatchReport `
        -SingleMatch `
        -Force 2>&1 | Out-String
    Assert-True ($LASTEXITCODE -eq 0) "JavaJar comma-joined JavaArgs exits 0 (code=$LASTEXITCODE)"
    Assert-True ($commaJavaOut -notmatch "parameter specified more than once") `
        "JavaJar comma-joined JavaArgs did not hit parameter-specified-more-than-once"
    Assert-True (Test-Path -LiteralPath $dumpJavaComma) "JavaJar comma JavaArgs dump written"
    if (Test-Path -LiteralPath $dumpJavaComma) {
        $javaCommaDump = Get-Content -LiteralPath $dumpJavaComma -Raw
        # Dump content on failure helps Windows CI diagnosis.
        # \r?$ tolerates CRLF if the dump ever uses AppendLine / Windows newlines.
        if ($javaCommaDump -notmatch '(?m)^Arg\[\d+\]=-Xmx512m\r?$') {
            Write-Host "JavaArgs dump content:`n$javaCommaDump" -ForegroundColor Yellow
        }
        Assert-True ($javaCommaDump -match '(?m)^Arg\[\d+\]=-Xmx512m\r?$') `
            "Comma JavaArgs yields separate -Xmx512m ArgumentList entry"
        Assert-True ($javaCommaDump -match '(?m)^Arg\[\d+\]=-Dfoo=bar\r?$') `
            "Comma JavaArgs yields separate -Dfoo=bar ArgumentList entry"
        Assert-True ($javaCommaDump -notmatch '(?m)^Arg\[\d+\]=-Xmx512m -Dfoo=bar\r?$') `
            "Comma JavaArgs not collapsed into one space-joined ArgumentList entry"
        Assert-True ($javaCommaDump -notmatch '-Xmx512m,-Dfoo=bar') `
            "Comma JavaArgs not passed as single -Xmx512m,-Dfoo=bar token"
    }
    if ($LASTEXITCODE -ne 0) {
        Write-Host "JavaJar comma JavaArgs failure output:`n$commaJavaOut" -ForegroundColor Yellow
    }
}
Remove-Item -LiteralPath $workJarComma -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_JAVA_ARGV_DUMP -ErrorAction SilentlyContinue

# --- NativeExe missing ExePath exits 2 ---
& $pwsh -NoProfile -File $startScript `
    -BotType NativeExe `
    -GameWorkingDirectory (New-TempDir) `
    -TestStarCraftPid 52526 `
    -SkipAttach `
    -SkipMatchReport `
    -Force 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 2) "NativeExe without ExePath exits 2 (code=$LASTEXITCODE)"

# --- Match report auto-run after client exit ---
$workReport = New-TempDir
$bridgeDir = Join-Path $workReport "bridge"
New-Item -ItemType Directory -Force -Path $bridgeDir | Out-Null
Copy-Item -LiteralPath $fixture -Destination (Join-Path $bridgeDir "bridge.log") -Force
Set-Content -LiteralPath (Join-Path $bridgeDir "pluto-scr.dll") -Value "mock" -Encoding utf8
$dumpR = Join-Path $workReport "remaster-dump.txt"
$reports = Join-Path $workReport "reports"
$env:MOCK_REMASTER_DUMP = $dumpR
& $pwsh -NoProfile -File $startScript `
    -BotType JavaJar `
    -BotName ReportBot `
    -JavaPath (Get-Command java).Source `
    -GameWorkingDirectory $workReport `
    -BridgeDir $bridgeDir `
    -ReportsDirectory $reports `
    -TestStarCraftPid 62626 `
    -SkipAttach `
    -SingleMatch `
    -TestRemasterScript $mockRemaster `
    -Force 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 0) "Auto report path exits 0 (code=$LASTEXITCODE)"
$mdFiles = @(Get-ChildItem -LiteralPath $reports -Filter "match_*.md" -ErrorAction SilentlyContinue)
$csvFile = Join-Path $reports "history.csv"
Assert-True ($mdFiles.Count -ge 1) "Auto-exported match_*.md"
Assert-True (Test-Path -LiteralPath $csvFile) "Auto-exported history.csv"
Remove-Item -LiteralPath $workReport -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_REMASTER_DUMP -ErrorAction SilentlyContinue

# --- Run-Remaster sync into PurpleWaveDir ---
$pwDir = New-TempDir
$workSync = New-TempDir
$dumpSync = Join-Path $workSync "remaster-dump.txt"
$env:MOCK_REMASTER_DUMP = $dumpSync
# Without TestRemasterScript, sync should copy vendor → PurpleWaveDir\scripts then...
# but that would try to run real Run-Remaster (needs jar). Use TestRemasterScript and
# separately exercise Sync- via a dedicated sync-only check: copy helper ourselves.
$vendor = Join-Path $repoRoot "scripts/Run-Remaster.ps1"
$destScripts = Join-Path $pwDir "scripts"
New-Item -ItemType Directory -Force -Path $destScripts | Out-Null
# Invoke launcher once with TestRemasterScript so sync still runs (PurpleWaveDir set).
# Start-RemasterBot SyncRemasterScript copies vendor even when TestRemasterScript overrides launch.
& $pwsh -NoProfile -File $startScript `
    -BotType JavaJar `
    -PurpleWaveDir $pwDir `
    -SyncRemasterScript `
    -JavaPath (Get-Command java).Source `
    -GameWorkingDirectory $workSync `
    -TestStarCraftPid 72727 `
    -SkipAttach `
    -SkipMatchReport `
    -TestRemasterScript $mockRemaster `
    -Force 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 0) "SyncRemasterScript path exits 0 (code=$LASTEXITCODE)"
$synced = Join-Path $destScripts "Run-Remaster.ps1"
Assert-True (Test-Path -LiteralPath $synced) "Run-Remaster.ps1 synced into PurpleWaveDir\scripts"
if ((Test-Path -LiteralPath $synced) -and (Test-Path -LiteralPath $vendor)) {
    $h1 = (Get-FileHash -LiteralPath $vendor -Algorithm SHA256).Hash
    $h2 = (Get-FileHash -LiteralPath $synced -Algorithm SHA256).Hash
    Assert-True ($h1 -eq $h2) "Synced Run-Remaster hash matches vendor"
}
Remove-Item -LiteralPath $pwDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $workSync -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_REMASTER_DUMP -ErrorAction SilentlyContinue

# --- Attach path still works ---
$workAttach = New-TempDir
$bridgeAttach = Join-Path $workAttach "bridge"
New-Item -ItemType Directory -Force -Path $bridgeAttach | Out-Null
Set-Content -LiteralPath (Join-Path $bridgeAttach "pluto-scr.dll") -Value "mock" -Encoding utf8
Set-Content -LiteralPath (Join-Path $bridgeAttach "scr-loader.exe") -Value "mock" -Encoding utf8
$nativeDump = Join-Path $workAttach "native-dump.txt"
$remasterDump = Join-Path $workAttach "remaster-dump.txt"
$env:MOCK_NATIVE_DUMP = $nativeDump
$env:MOCK_REMASTER_DUMP = $remasterDump
& $pwsh -NoProfile -File $startScript `
    -BotType JavaJar `
    -JavaPath (Get-Command java).Source `
    -GameWorkingDirectory $workAttach `
    -BridgeDir $bridgeAttach `
    -LogDirectory (Join-Path $workAttach "logs") `
    -TestStarCraftPid 82828 `
    -TestStarCraftStartTicks 638000000000000000L `
    -TestNativeBridgeScript $mockNative `
    -TestRemasterScript $mockRemaster `
    -SkipMatchReport `
    -Force 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 0) "Attach + MOCK native/remaster exits 0 (code=$LASTEXITCODE)"
Assert-True (Test-Path -LiteralPath $nativeDump) "MOCK native dump written"
if (Test-Path -LiteralPath $nativeDump) {
    $n = Get-Content -LiteralPath $nativeDump -Raw
    Assert-True ($n -match "AttachMode=attach-menu") "Native got AttachMode=attach-menu"
}
Remove-Item -LiteralPath $workAttach -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_NATIVE_DUMP -ErrorAction SilentlyContinue
Remove-Item Env:MOCK_REMASTER_DUMP -ErrorAction SilentlyContinue

if ($failed -gt 0) {
    Write-Host "$failed Start-RemasterBot smoke test(s) failed" -ForegroundColor Red
    exit 1
}
Write-Host "All Start-RemasterBot smoke tests passed" -ForegroundColor Green
exit 0
