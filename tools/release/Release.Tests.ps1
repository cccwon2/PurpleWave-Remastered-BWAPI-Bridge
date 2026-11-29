# Offline release packaging tests (-MockBridge; no MSVC / SCR).
# Run: pwsh -NoProfile -File tools/release/Release.Tests.ps1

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

function Get-FileSha256Hex {
    param([string]$Path)
    $algorithm = [System.Security.Cryptography.SHA256]::Create()
    $stream = [System.IO.File]::OpenRead($Path)
    try {
        return [System.BitConverter]::ToString($algorithm.ComputeHash($stream)).Replace("-", "").ToLowerInvariant()
    }
    finally {
        $stream.Dispose()
        $algorithm.Dispose()
    }
}

Write-Host ("RepoRoot={0}" -f $repoRoot)
Assert-True ($PSVersionTable.PSVersion.Major -ge 7) ("PowerShell 7+ (got {0})" -f $PSVersionTable.PSVersion)

$packageScript = Join-Path $here "Package-Release.ps1"
Assert-True (Test-Path -LiteralPath $packageScript) "Package-Release.ps1 exists"

$tokens = $null
$errors = $null
[void][System.Management.Automation.Language.Parser]::ParseFile($packageScript, [ref]$tokens, [ref]$errors)
Assert-True ($null -eq $errors -or $errors.Count -eq 0) "Package-Release.ps1 parses cleanly"

$pkgText = Get-Content -LiteralPath $packageScript -Raw
Assert-True ($pkgText -match 'BridgeDir') "exposes -BridgeDir"
Assert-True ($pkgText -match 'MockBridge') "exposes -MockBridge"
Assert-True ($pkgText -match 'INSTALL\.md') "writes INSTALL.md"
Assert-True ($pkgText -match 'Start-Gui\.ps1') "INSTALL mentions Start-Gui.ps1"
Assert-True ($pkgText -match 'Start-PurpleWaveRemaster\.ps1') "INSTALL mentions Start-PurpleWaveRemaster.ps1"
Assert-True ($pkgText -match '\.sha256') "writes .sha256 checksum file"

$outDir = Join-Path ([IO.Path]::GetTempPath()) ("pw-release-test-" + [guid]::NewGuid().ToString("N"))
$extractDir = Join-Path ([IO.Path]::GetTempPath()) ("pw-release-extract-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$testVersion = "test.0"

try {
    & pwsh -NoProfile -File $packageScript -MockBridge -Version $testVersion -OutDir $outDir -RepoRoot $repoRoot
    Assert-True ($LASTEXITCODE -eq 0) ("Package-Release -MockBridge exit 0 (code={0})" -f $LASTEXITCODE)

    $zipName = "PurpleWave-Remastered-BWAPI-Bridge-$testVersion-win32.zip"
    $zipPath = Join-Path $outDir $zipName
    $shaPath = Join-Path $outDir ($zipName + ".sha256")
    Assert-True (Test-Path -LiteralPath $zipPath -PathType Leaf) "ZIP created"
    Assert-True (Test-Path -LiteralPath $shaPath -PathType Leaf) ".sha256 created"

    $actualHash = Get-FileSha256Hex -Path $zipPath
    $shaLine = (Get-Content -LiteralPath $shaPath -Raw).Trim()
    Assert-True ($shaLine -match '^[0-9a-fA-F]{64}\s+') "sha256 line has 64-hex digest"
    $recordedHash = ($shaLine -split '\s+')[0].ToLowerInvariant()
    Assert-True ($recordedHash -eq $actualHash) ("SHA256 matches ZIP (recorded={0} actual={1})" -f $recordedHash, $actualHash)
    Assert-True ($shaLine.EndsWith($zipName) -or $shaLine -match [regex]::Escape($zipName)) "sha256 line names the ZIP"

    New-Item -ItemType Directory -Force -Path $extractDir | Out-Null
    Expand-Archive -LiteralPath $zipPath -DestinationPath $extractDir -Force

    $pkgRoot = Join-Path $extractDir ("PurpleWave-Remastered-BWAPI-Bridge-$testVersion-win32")
    Assert-True (Test-Path -LiteralPath $pkgRoot -PathType Container) "ZIP has top-level package folder"

    $required = @(
        "INSTALL.md",
        "pluto-scr.dll",
        "scr-loader.exe",
        "bridge.ini",
        "scripts/Start-PurpleWaveRemaster.ps1",
        "tools/release/Package-Release.ps1"
    )
    foreach ($rel in $required) {
        $p = Join-Path $pkgRoot ($rel -replace '/', [IO.Path]::DirectorySeparatorChar)
        Assert-True (Test-Path -LiteralPath $p) ("required: {0}" -f $rel)
    }

    $install = Get-Content -LiteralPath (Join-Path $pkgRoot "INSTALL.md") -Raw
    Assert-True ($install -match 'tools[/\\]gui[/\\]Start-Gui\.ps1') "INSTALL.md guides tools/gui/Start-Gui.ps1"
    Assert-True ($install -match 'scripts[/\\]Start-PurpleWaveRemaster\.ps1') "INSTALL.md guides scripts/Start-PurpleWaveRemaster.ps1"

    $scriptsCount = @(Get-ChildItem -LiteralPath (Join-Path $pkgRoot "scripts") -File -Recurse).Count
    $toolsCount = @(Get-ChildItem -LiteralPath (Join-Path $pkgRoot "tools") -File -Recurse).Count
    Assert-True ($scriptsCount -gt 0) ("scripts/ staged ({0} files)" -f $scriptsCount)
    Assert-True ($toolsCount -gt 0) ("tools/ staged ({0} files)" -f $toolsCount)
}
finally {
    if (Test-Path -LiteralPath $outDir) {
        Remove-Item -LiteralPath $outDir -Recurse -Force -ErrorAction SilentlyContinue
    }
    if (Test-Path -LiteralPath $extractDir) {
        Remove-Item -LiteralPath $extractDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}

if ($failed -gt 0) {
    Write-Host "$failed Release smoke test(s) failed" -ForegroundColor Red
    exit 1
}
Write-Host "All Release smoke tests passed" -ForegroundColor Green
exit 0
