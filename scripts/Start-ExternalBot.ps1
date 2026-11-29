#Requires -Version 7.0
<#
.SYNOPSIS
  Launch the shared BWAPI 4.4 AIModule DLL client host (bwapi-dll-host.exe).

.DESCRIPTION
  Thin wrapper around native/build-win32/Release/bwapi-dll-host.exe for bots that
  ship as AIModule DLLs (Stardust, BananaBrain, …). Resolves the host under
  -BridgeDir, then runs:

    bwapi-dll-host.exe --dll <DllPath> [--cwd <WorkingDirectory>]

  Prefer scripts/Start-RemasterBot.ps1 -BotType NativeExe for full SCR attach +
  rematch. This script is for standalone host smoke / rematch-loop restarts.

.EXAMPLE
  pwsh -NoProfile -File scripts\Start-ExternalBot.ps1 `
    -DllPath 'C:\Bots\Stardust\Stardust.dll' -WorkingDirectory 'C:\Bots\Stardust'

.EXAMPLE
  pwsh -NoProfile -File scripts\Start-ExternalBot.ps1 `
    -DllPath 'C:\Bots\BananaBrain\BananaBrain.dll' `
    -WorkingDirectory 'C:\Bots\BananaBrain' -BridgeDir .\native\build-win32\Release
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$DllPath,

    [string]$WorkingDirectory = "",

    [string]$BridgeDir = "",

    [string]$HostExe = "",

    # MOCK: print argv only (offline tests).
    [switch]$DryRun
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot

function Write-ErrExit {
    param([int]$Code, [string]$Message)
    [Console]::Error.WriteLine($Message)
    exit $Code
}

function Resolve-BridgeDir {
    param([string]$Configured, [string]$RepoRoot)
    if ($Configured) {
        $candidate = $Configured
        if (-not [System.IO.Path]::IsPathRooted($candidate)) {
            $candidate = Join-Path $RepoRoot $Configured
        }
        if (Test-Path -LiteralPath $candidate -PathType Container) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
        Write-ErrExit -Code 2 -Message "BridgeDir not found: $candidate"
    }
    $default = Join-Path $RepoRoot (Join-Path "native" (Join-Path "build-win32" "Release"))
    if (Test-Path -LiteralPath $default -PathType Container) {
        return (Resolve-Path -LiteralPath $default).Path
    }
    return $default
}

function Resolve-HostExe {
    param([string]$Configured, [string]$BridgeDirResolved, [string]$RepoRoot)
    if ($Configured) {
        $candidate = $Configured
        if (-not [System.IO.Path]::IsPathRooted($candidate)) {
            $candidate = Join-Path $RepoRoot $Configured
        }
        if (-not (Test-Path -LiteralPath $candidate -PathType Leaf)) {
            Write-ErrExit -Code 2 -Message "HostExe not found: $candidate"
        }
        return (Resolve-Path -LiteralPath $candidate).Path
    }
    $underBridge = Join-Path $BridgeDirResolved "bwapi-dll-host.exe"
    if (Test-Path -LiteralPath $underBridge -PathType Leaf) {
        return (Resolve-Path -LiteralPath $underBridge).Path
    }
    $rel = Join-Path $RepoRoot (Join-Path "native" (Join-Path "build-win32" (Join-Path "Release" "bwapi-dll-host.exe")))
    if (Test-Path -LiteralPath $rel -PathType Leaf) {
        return (Resolve-Path -LiteralPath $rel).Path
    }
    return $underBridge
}

function Test-WindowsDrivePath {
    param([string]$Path)
    return [bool]($Path -match '^[A-Za-z]:[\\/]')
}

$bridgeResolved = Resolve-BridgeDir -Configured $BridgeDir -RepoRoot $repoRoot
$hostResolved = Resolve-HostExe -Configured $HostExe -BridgeDirResolved $bridgeResolved -RepoRoot $repoRoot

# Keep Windows absolute DLL paths intact on Linux CI; only resolve relative ones.
if ($DllPath -and -not (Test-WindowsDrivePath -Path $DllPath) -and
    -not [System.IO.Path]::IsPathRooted($DllPath)) {
    $DllPath = Join-Path $repoRoot $DllPath
}

$argList = [System.Collections.Generic.List[string]]::new()
$argList.Add("--dll") | Out-Null
$argList.Add($DllPath) | Out-Null
if ($WorkingDirectory) {
    $argList.Add("--cwd") | Out-Null
    $argList.Add($WorkingDirectory) | Out-Null
}

Write-Host "bwapi-dll-host: $hostResolved"
Write-Host ("  args: {0}" -f ($argList -join " "))

if ($DryRun) {
    Write-Host ("DryRun: would start {0} {1}" -f $hostResolved, ($argList -join " "))
    exit 0
}

if (-not (Test-Path -LiteralPath $hostResolved -PathType Leaf)) {
    Write-ErrExit -Code 2 -Message "bwapi-dll-host.exe not found: $hostResolved (build native Win32 Release first)"
}
if (-not (Test-Path -LiteralPath $DllPath -PathType Leaf)) {
    Write-ErrExit -Code 2 -Message "DllPath not found: $DllPath"
}

$psi = [System.Diagnostics.ProcessStartInfo]::new()
$psi.FileName = $hostResolved
$psi.UseShellExecute = $false
if ($WorkingDirectory) {
    $psi.WorkingDirectory = $WorkingDirectory
}
foreach ($a in $argList) {
    $null = $psi.ArgumentList.Add($a)
}

$proc = [System.Diagnostics.Process]::Start($psi)
if ($null -eq $proc) {
    Write-ErrExit -Code 1 -Message "Failed to start bwapi-dll-host: $hostResolved"
}
Write-Host "bwapi-dll-host PID $($proc.Id); waiting…"
$proc.WaitForExit()
exit $proc.ExitCode
