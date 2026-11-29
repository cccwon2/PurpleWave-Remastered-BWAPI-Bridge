# Offline smoke tests for tools/hub (no live SCR).
# Run: pwsh -NoProfile -File tools/hub/BridgeHub.Tests.ps1

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$here = $PSScriptRoot
$repoRoot = Resolve-Path (Join-Path $here "../..")
$failed = 0
$pwsh = (Get-Command pwsh).Source
$hub = Join-Path $here "Bridge-Hub.ps1"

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
    $d = Join-Path ([IO.Path]::GetTempPath()) ("bridge-hub-" + [guid]::NewGuid().ToString("n"))
    New-Item -ItemType Directory -Force -Path $d | Out-Null
    return $d
}

Write-Host "RepoRoot=$repoRoot"
Write-Host "Hub=$hub"

# --- Files exist ---
Assert-True (Test-Path -LiteralPath $hub -PathType Leaf) "Bridge-Hub.ps1 exists"
Assert-True (Test-Path -LiteralPath (Join-Path $here "README.md") -PathType Leaf) "README.md exists"

# --- Syntax parse ---
$tokens = $null
$errors = $null
$null = [System.Management.Automation.Language.Parser]::ParseFile($hub, [ref]$tokens, [ref]$errors)
Assert-True (@($errors).Count -eq 0) ("Bridge-Hub.ps1 parses cleanly (errors={0})" -f @($errors).Count)
if (@($errors).Count -gt 0) {
    foreach ($e in $errors) { Write-Host ("  parse: {0}" -f $e) -ForegroundColor Yellow }
}

# --- status on real repo ---
$statusReal = & $pwsh -NoProfile -File $hub -Action status -NonInteractive -RepoRoot $repoRoot.Path 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) ("status on real repo exits 0 (code={0})" -f $LASTEXITCODE)
Assert-True ($statusReal -match "StarCraft\.exe") "status mentions StarCraft.exe"
Assert-True ($statusReal -match "java\.exe") "status mentions java.exe"
Assert-True ($statusReal -match "8765") "status mentions dashboard port 8765"
Assert-True ($statusReal -match "history\.csv") "status mentions history.csv"

# --- NonInteractive without Action fails ---
& $pwsh -NoProfile -File $hub -NonInteractive -RepoRoot $repoRoot.Path 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 1) ("NonInteractive without Action exits 1 (code={0})" -f $LASTEXITCODE)

# --- DryRun command assembly for installed tools ---
foreach ($action in @("launch", "series", "dashboard", "overlay", "replay", "report", "preset", "doctor")) {
    $dry = & $pwsh -NoProfile -File $hub -Action $action -DryRun -NonInteractive -RepoRoot $repoRoot.Path 2>&1 | Out-String
    Assert-True ($LASTEXITCODE -eq 0) ("-DryRun $action exits 0 (code={0})" -f $LASTEXITCODE)
    Assert-True ($dry -match "DryRun:") ("-DryRun $action prints DryRun:")
    Assert-True ($dry -match "pwsh" -and $dry -match "-File") ("-DryRun $action assembles pwsh -File")
}

$dryStatus = & $pwsh -NoProfile -File $hub -Action status -DryRun -NonInteractive -RepoRoot $repoRoot.Path 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) ("-DryRun status exits 0 (code={0})" -f $LASTEXITCODE)
Assert-True ($dryStatus -match "DryRun: status") "-DryRun status is built-in"

# ForwardArgs appear in DryRun assembly (remaining args after known params)
$dryFwd = & $pwsh -NoProfile -File $hub -Action dashboard -DryRun -NonInteractive `
    -RepoRoot $repoRoot.Path -Demo -Port 8765 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) ("-DryRun dashboard with forward args exits 0 (code={0})" -f $LASTEXITCODE)
Assert-True ($dryFwd -match "DryRun:") "-DryRun dashboard+args prints DryRun:"
Assert-True ($dryFwd -match "Start-Dashboard") "-DryRun dashboard mentions Start-Dashboard"
Assert-True ($dryFwd -match "-Demo") "-DryRun forwards -Demo"
Assert-True ($dryFwd -match "8765") "-DryRun forwards port 8765"

# --- Detection + [미설치] with sparse mock repo ---
$mock = New-TempDir
New-Item -ItemType Directory -Force -Path (Join-Path $mock "scripts") | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $mock "tools/dashboard") | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $mock "reports") | Out-Null
# Only install launch + dashboard; leave others missing
Set-Content -LiteralPath (Join-Path $mock "scripts/Start-RemasterBot.ps1") -Value "# mock" -Encoding utf8
Set-Content -LiteralPath (Join-Path $mock "tools/dashboard/Start-Dashboard.ps1") -Value "# mock" -Encoding utf8
# history with header + 6 rows → last 5 shown
$csv = @(
    "timestamp,map,opponent,result,frames,packets_submitted,revision,notes"
    "2026-01-01T00:00:00Z,map0,T,loss,100,10,r0,"
    "2026-01-02T00:00:00Z,map1,T,win,200,20,r1,"
    "2026-01-03T00:00:00Z,map2,Z,win,300,30,r2,"
    "2026-01-04T00:00:00Z,map3,P,loss,400,40,r3,"
    "2026-01-05T00:00:00Z,map4,T,win,500,50,r4,"
    "2026-01-06T00:00:00Z,map5,Z,draw,600,60,r5,"
) -join "`n"
Set-Content -LiteralPath (Join-Path $mock "reports/history.csv") -Value $csv -Encoding utf8

# Probe detection via DryRun on missing vs present
$dryLaunch = & $pwsh -NoProfile -File $hub -Action launch -DryRun -NonInteractive -RepoRoot $mock 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) ("mock launch DryRun exits 0 (code={0})" -f $LASTEXITCODE)
Assert-True ($dryLaunch -match "DryRun:" -and $dryLaunch -match "Start-RemasterBot") "mock launch DryRun assembles command"

$drySeries = & $pwsh -NoProfile -File $hub -Action series -DryRun -NonInteractive -RepoRoot $mock 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 2) ("mock series (missing) exits 2 (code={0})" -f $LASTEXITCODE)
Assert-True ($drySeries -match "\[미설치\]") "mock series prints [미설치]"

$dryOverlay = & $pwsh -NoProfile -File $hub -Action overlay -DryRun -NonInteractive -RepoRoot $mock 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 2) ("mock overlay (missing) exits 2 (code={0})" -f $LASTEXITCODE)
Assert-True ($dryOverlay -match "\[미설치\]") "mock overlay prints [미설치]"

$dryReplay = & $pwsh -NoProfile -File $hub -Action replay -DryRun -NonInteractive -RepoRoot $mock 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 2) ("mock replay (missing dir) exits 2 (code={0})" -f $LASTEXITCODE)
Assert-True ($dryReplay -match "\[미설치\]") "mock replay prints [미설치]"

# Interactive menu must tag missing tools — feed "Q" via redirected stdin
$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = $pwsh
$psi.ArgumentList.Add("-NoProfile") | Out-Null
$psi.ArgumentList.Add("-File") | Out-Null
$psi.ArgumentList.Add($hub) | Out-Null
$psi.ArgumentList.Add("-RepoRoot") | Out-Null
$psi.ArgumentList.Add($mock) | Out-Null
$psi.RedirectStandardInput = $true
$psi.RedirectStandardOutput = $true
$psi.RedirectStandardError = $true
$psi.UseShellExecute = $false
$p = [System.Diagnostics.Process]::Start($psi)
$p.StandardInput.WriteLine("Q")
$p.StandardInput.Close()
$stdout = $p.StandardOutput.ReadToEnd()
$stderr = $p.StandardError.ReadToEnd()
if (-not $p.WaitForExit(20000)) {
    try { $p.Kill($true) } catch { }
    Assert-True $false "interactive menu timed out"
}
$menu = $stdout + $stderr
Assert-True ($p.ExitCode -eq 0) ("interactive quit exits 0 (code={0})" -f $p.ExitCode)
Assert-True ($menu -match "Bridge Hub") "menu shows Bridge Hub title"
Assert-True ($menu -match "launch") "menu lists launch"
Assert-True ($menu -match "series") "menu lists series"
Assert-True ($menu -match "\[미설치\]") "menu shows [미설치] for missing tools"
$seriesTagged = @(($menu -split "`n") | Where-Object { $_ -match "series" -and $_ -match "미설치" }).Count -gt 0
Assert-True $seriesTagged "series row tagged [미설치]"

# --- status with history last 5 ---
$histPath = Join-Path $mock "reports/history.csv"
$statusMock = & $pwsh -NoProfile -File $hub -Action status -NonInteractive -RepoRoot $mock -HistoryPath $histPath 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) ("mock status exits 0 (code={0})" -f $LASTEXITCODE)
Assert-True ($statusMock -match "map1") "status includes map1 (within last 5)"
Assert-True ($statusMock -match "map5") "status includes latest map5"
Assert-True ($statusMock -notmatch "map0") "status omits oldest map0 (only last 5)"

# Unknown action — ValidateSet rejects before script body
& $pwsh -NoProfile -File $hub -Action "not-a-real-action" -NonInteractive -RepoRoot $mock 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -ne 0) ("unknown action exits non-zero (code={0})" -f $LASTEXITCODE)

Remove-Item -LiteralPath $mock -Recurse -Force -ErrorAction SilentlyContinue

Write-Host ""
if ($failed -gt 0) {
    Write-Host ("FAILED: {0} assertion(s)" -f $failed) -ForegroundColor Red
    exit 1
}
Write-Host "All BridgeHub tests passed." -ForegroundColor Green
exit 0
