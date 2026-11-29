# MOCK native bot client for offline Start-RemasterBot NativeExe tests.
# Invoked as: pwsh -NoProfile -File mock-native-exe-client.ps1 ...
# Dumps env/args and exits. Set MOCK_NATIVE_EXE_DUMP / MOCK_NATIVE_EXE_EXIT_CODE.
param(
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$Remaining = @()
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$dump = $env:MOCK_NATIVE_EXE_DUMP
if (-not $dump) {
    throw "mock-native-exe-client requires MOCK_NATIVE_EXE_DUMP"
}

$runExit = 0
if ($env:MOCK_NATIVE_EXE_EXIT_CODE) {
    $parsed = 0
    if ([int]::TryParse($env:MOCK_NATIVE_EXE_EXIT_CODE, [ref]$parsed)) {
        $runExit = $parsed
    }
}

$runNum = 1
if ($env:MOCK_NATIVE_EXE_APPEND -and (Test-Path -LiteralPath $dump)) {
    $prior = @(Get-Content -LiteralPath $dump | Where-Object { $_ -match '^Run=' })
    $runNum = $prior.Count + 1
}

$block = @(
    "Run=$runNum"
    "Args=$($Remaining -join ' ')"
    "Cwd=$PWD"
    "---"
)

if ($env:MOCK_NATIVE_EXE_APPEND) {
    Add-Content -LiteralPath $dump -Value ($block -join [Environment]::NewLine) -Encoding utf8
}
else {
    Set-Content -LiteralPath $dump -Value ($block -join [Environment]::NewLine) -Encoding utf8
}

Write-Host "MOCK NativeExe OK Run=$runNum exit=$runExit"
exit $runExit
