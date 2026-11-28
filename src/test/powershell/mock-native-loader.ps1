# MOCK stand-in for scr-loader.exe (offline; no SCR / no inject).
# Dumps remaining argv to -DumpPath (or stdout) and exits 0.
[CmdletBinding(PositionalBinding = $false)]
param(
    [string]$DumpPath = "",
    [int]$HoldMs = 0,
    [int]$ExitCode = 0,
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$LoaderArgs = @()
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$lines = @($LoaderArgs)
if ($DumpPath) {
    $lines | Set-Content -LiteralPath $DumpPath -Encoding utf8
}
else {
    $lines | ForEach-Object { Write-Output $_ }
}

if ($HoldMs -gt 0) {
    Start-Sleep -Milliseconds $HoldMs
}

exit $ExitCode
