# Offline smoke tests for scripts/Start-ExternalBot.ps1 (no live SCR / no host binary required for -DryRun).
# Run: pwsh -NoProfile -File src/test/powershell/StartExternalBot.Tests.ps1

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Resolve-Path (Join-Path $PSScriptRoot "../../..")
$script = Join-Path $repoRoot "scripts/Start-ExternalBot.ps1"
$failed = 0
$pwsh = (Get-Command pwsh).Source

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

Assert-True (Test-Path -LiteralPath $script -PathType Leaf) "Start-ExternalBot.ps1 exists"

$tokens = $null
$errors = $null
$null = [System.Management.Automation.Language.Parser]::ParseFile($script, [ref]$tokens, [ref]$errors)
Assert-True (@($errors).Count -eq 0) ("Start-ExternalBot.ps1 parses cleanly (errors={0})" -f @($errors).Count)

$dry = & $pwsh -NoProfile -File $script `
    -DllPath 'C:\Bots\Stardust\Stardust.dll' `
    -WorkingDirectory 'C:\Bots\Stardust' `
    -DryRun 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) ("-DryRun exits 0 (code={0})" -f $LASTEXITCODE)
Assert-True ($dry -match "DryRun:") "-DryRun mentions DryRun:"
Assert-True ($dry -match "bwapi-dll-host") "-DryRun mentions bwapi-dll-host"
Assert-True ($dry -match "--dll") "-DryRun mentions --dll"
Assert-True ($dry -match [regex]::Escape("C:\Bots\Stardust\Stardust.dll")) "-DryRun mentions Stardust.dll"
Assert-True ($dry -match "--cwd") "-DryRun mentions --cwd"

$banana = & $pwsh -NoProfile -File $script `
    -DllPath 'C:\Bots\BananaBrain\BananaBrain.dll' `
    -WorkingDirectory 'C:\Bots\BananaBrain' `
    -DryRun 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) ("BananaBrain -DryRun exits 0 (code={0})" -f $LASTEXITCODE)
Assert-True ($banana -match [regex]::Escape("BananaBrain.dll")) "BananaBrain DryRun mentions DLL"

Write-Host ""
if ($failed -gt 0) {
    Write-Host ("FAILED: {0} assertion(s)" -f $failed) -ForegroundColor Red
    exit 1
}
Write-Host "All StartExternalBot tests passed." -ForegroundColor Green
exit 0
