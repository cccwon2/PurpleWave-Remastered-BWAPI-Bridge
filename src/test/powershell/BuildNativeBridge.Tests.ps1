# Offline smoke for Build-NativeBridge.ps1 discovery/docs contract.
# No MSVC configure/build, no Probe/Java. Run:
#   pwsh -File src/test/powershell/BuildNativeBridge.Tests.ps1

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Resolve-Path (Join-Path $PSScriptRoot "../../..")
$scriptPath = Join-Path $repoRoot "scripts/Build-NativeBridge.ps1"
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

Assert-True (Test-Path -LiteralPath $scriptPath) "Build-NativeBridge.ps1 exists"

$text = Get-Content -LiteralPath $scriptPath -Raw
Assert-True ($text -match 'Resolve-CMakeExe') "defines Resolve-CMakeExe"
Assert-True ($text -match 'Program Files\\CMake\\bin\\cmake\.exe' -or $text -match 'CMake\\bin\\cmake\.exe') `
    "mentions Program Files CMake fallback"
Assert-True ($text -match 'Common7\\IDE\\CommonExtensions\\Microsoft\\CMake') `
    "mentions VS-bundled CMake"
Assert-True ($text -match 'ResolveToolsOnly') "exposes -ResolveToolsOnly"
Assert-True ($text -match 'native/build-win32') "default build dir native/build-win32"
Assert-True ($text -match 'pluto-scr\.dll') "expects pluto-scr.dll"
Assert-True ($text -notmatch 'Build-Probe\.ps1') "does not invoke Build-Probe.ps1"
Assert-True ($text -notmatch 'mvn\b') "does not invoke Maven"

$tokens = $null
$errors = $null
[void][System.Management.Automation.Language.Parser]::ParseFile($scriptPath, [ref]$tokens, [ref]$errors)
Assert-True ($null -eq $errors -or $errors.Count -eq 0) "Build-NativeBridge.ps1 parses cleanly"

$doc = Join-Path $repoRoot "docs/local-native-rebuild.md"
Assert-True (Test-Path -LiteralPath $doc) "docs/local-native-rebuild.md exists"
$docText = Get-Content -LiteralPath $doc -Raw
Assert-True ($docText -match 'git pull') "doc mentions git pull"
Assert-True ($docText -match 'Build-NativeBridge') "doc mentions Build-NativeBridge"
Assert-True ($docText -match 'Start-PurpleWaveRemaster') "doc mentions Start-PurpleWaveRemaster"
Assert-True ($docText -match 'bridge\.log') "doc mentions bridge.log"

if ($failed -gt 0) {
    Write-Host "$failed Build-NativeBridge smoke test(s) failed" -ForegroundColor Red
    exit 1
}
Write-Host "All Build-NativeBridge smoke tests passed" -ForegroundColor Green
exit 0
