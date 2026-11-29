<#
.SYNOPSIS
  Stage Win32 bridge binaries + scripts/tools into a distributable ZIP + SHA-256.

.DESCRIPTION
  Copies pluto-scr.dll, scr-loader.exe, and bridge.ini from -BridgeDir (default
  native/build-win32/Release), plus the repository scripts/ and tools/ trees,
  into a clean layout under dist/, then writes:
    dist/PurpleWave-Remastered-BWAPI-Bridge-<version>-win32.zip
    dist/PurpleWave-Remastered-BWAPI-Bridge-<version>-win32.zip.sha256

  Generates INSTALL.md at the package root (unzip → Start-Gui or
  Start-PurpleWaveRemaster). -MockBridge synthesizes placeholder binaries when
  a real MSVC build is unavailable (offline / Linux CI packaging tests).

  Does not modify native/, scripts/, or other tools/* sources.

.PARAMETER BridgeDir
  Folder containing pluto-scr.dll / scr-loader.exe / bridge.ini.
  Default: <repo>/native/build-win32/Release

.PARAMETER Version
  Version segment in the ZIP name (no leading "v"). Default: git describe,
  else GITHUB_REF_NAME without v, else 0.0.0-dev.

.PARAMETER OutDir
  Directory for the ZIP and .sha256 (default: <repo>/dist).

.PARAMETER MockBridge
  Use mock pluto-scr.dll / scr-loader.exe / bridge.ini instead of requiring a
  real Win32 build under -BridgeDir.

.PARAMETER RepoRoot
  Repository root (default: parent of tools/).

.EXAMPLE
  pwsh -NoProfile -File tools/release/Package-Release.ps1 -Version 1.2.3

.EXAMPLE
  pwsh -NoProfile -File tools/release/Package-Release.ps1 -MockBridge -Version test.0
#>
[CmdletBinding()]
param(
    [string]$BridgeDir = "",
    [string]$Version = "",
    [string]$OutDir = "",
    [string]$RepoRoot = "",
    [switch]$MockBridge
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

if ($PSVersionTable.PSVersion.Major -lt 7) {
    [Console]::Error.WriteLine("PowerShell 7+ required (got $($PSVersionTable.PSVersion))")
    exit 2
}

function Write-ErrExit {
    param([int]$Code, [string]$Message)
    [Console]::Error.WriteLine($Message)
    exit $Code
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

function Resolve-RepoRoot {
    param([string]$Explicit)
    if (-not [string]::IsNullOrWhiteSpace($Explicit)) {
        if (-not (Test-Path -LiteralPath $Explicit -PathType Container)) {
            Write-ErrExit -Code 2 -Message "RepoRoot not found: $Explicit"
        }
        return (Resolve-Path -LiteralPath $Explicit).Path
    }
    # tools/release -> tools -> repo
    return (Resolve-Path -LiteralPath (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))).Path
}

function Remove-VPrefix {
    param([string]$Value)
    $t = $Value.Trim()
    if ($t.Length -ge 2 -and ($t[0] -eq "v" -or $t[0] -eq "V") -and $t.Substring(1, 1) -match '[0-9]') {
        return $t.Substring(1)
    }
    return $t
}

function Resolve-Version {
    param(
        [string]$Explicit,
        [string]$Root
    )
    if (-not [string]::IsNullOrWhiteSpace($Explicit)) {
        return (Remove-VPrefix -Value $Explicit)
    }
    if ($env:GITHUB_REF_TYPE -eq "tag" -and -not [string]::IsNullOrWhiteSpace($env:GITHUB_REF_NAME)) {
        return (Remove-VPrefix -Value $env:GITHUB_REF_NAME)
    }
    $git = Get-Command git -ErrorAction SilentlyContinue
    if ($git) {
        Push-Location -LiteralPath $Root
        try {
            $described = & git describe --tags --always 2>$null
            if ($LASTEXITCODE -eq 0 -and -not [string]::IsNullOrWhiteSpace($described)) {
                return ((Remove-VPrefix -Value $described) -replace '[\\/:\*\?"<>\|]', "-")
            }
        }
        finally {
            Pop-Location
        }
    }
    return "0.0.0-dev"
}

function New-MinimalBridgeIni {
    param([string]$Path)
    @(
        "[pluto]"
        "jbwapi_server=1"
        "jbwapi_client_wait_ms=3000"
        "speed_ms=0"
        "multiplayer=0"
    ) | Set-Content -LiteralPath $Path -Encoding utf8
}

function Copy-TreeFiltered {
    param(
        [string]$Source,
        [string]$Destination
    )
    if (-not (Test-Path -LiteralPath $Source -PathType Container)) {
        Write-ErrExit -Code 2 -Message "Missing source tree: $Source"
    }
    New-Item -ItemType Directory -Force -Path $Destination | Out-Null
    Get-ChildItem -LiteralPath $Source -Force | ForEach-Object {
        $name = $_.Name
        if ($name -in @("__pycache__", ".pytest_cache", ".git", "node_modules")) {
            return
        }
        if ($_.Extension -in @(".pyc", ".pyo")) {
            return
        }
        $dest = Join-Path $Destination $name
        if ($_.PSIsContainer) {
            Copy-TreeFiltered -Source $_.FullName -Destination $dest
        }
        else {
            Copy-Item -LiteralPath $_.FullName -Destination $dest -Force
        }
    }
}

function Get-InstallMarkdown {
    param([string]$PackageVersion)
    $fence = [string]::new([char]96, 3)
    $guiBlock = @(
        "$fence" + "powershell",
        "# Desktop GUI control panel (when present)",
        "pwsh -NoProfile -File .\tools\gui\Start-Gui.ps1",
        $fence
    ) -join "`n"
    $remasterBlock = @(
        "$fence" + "powershell",
        "# One-click Remaster + bridge attach + PurpleWave client",
        "pwsh -NoProfile -File .\scripts\Start-PurpleWaveRemaster.ps1 -BridgeDir . -Force",
        $fence
    ) -join "`n"
    $hashBlock = @(
        "$fence" + "powershell",
        "Get-FileHash .\PurpleWave-Remastered-BWAPI-Bridge-$PackageVersion-win32.zip -Algorithm SHA256",
        $fence
    ) -join "`n"

    return @"
# PurpleWave Remastered BWAPI Bridge — Install

Version: **$PackageVersion** (Win32)

## 1. Extract

Unzip this archive to a folder of your choice. You should see:

- ``pluto-scr.dll``, ``scr-loader.exe``, ``bridge.ini`` (bridge binaries)
- ``scripts/`` — operator launchers
- ``tools/`` — dashboard, overlay, diagnostics, GUI, and other helpers
- ``INSTALL.md`` (this file)

## 2. Run

Open **PowerShell 7+** in the extracted folder, then start either the GUI or the one-click Remaster launcher:

$guiBlock

or:

$remasterBlock

``-BridgeDir .`` points the launcher at the extracted ``pluto-scr.dll`` / ``scr-loader.exe`` / ``bridge.ini``.

## 3. Requirements

- StarCraft: Remastered (x86)
- PowerShell 7+
- Java (for PurpleWave / JBWAPI clients)
- Visual C++ x86 runtime as needed by the Win32 DLL

## 4. Verify integrity

Compare the ZIP against the companion ``.sha256`` file published with this release.

$hashBlock
"@
}

$root = Resolve-RepoRoot -Explicit $RepoRoot
$ver = Resolve-Version -Explicit $Version -Root $root

if ([string]::IsNullOrWhiteSpace($OutDir)) {
    $OutDir = Join-Path $root "dist"
}
elseif (-not [System.IO.Path]::IsPathRooted($OutDir)) {
    $OutDir = Join-Path $root $OutDir
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$OutDir = (Resolve-Path -LiteralPath $OutDir).Path

if ([string]::IsNullOrWhiteSpace($BridgeDir)) {
    $BridgeDir = Join-Path $root "native/build-win32/Release"
}
elseif (-not [System.IO.Path]::IsPathRooted($BridgeDir)) {
    $BridgeDir = Join-Path $root $BridgeDir
}

$packageName = "PurpleWave-Remastered-BWAPI-Bridge-$ver-win32"
$stageRoot = Join-Path $OutDir ("_stage-" + [guid]::NewGuid().ToString("N"))
$stagePkg = Join-Path $stageRoot $packageName
$zipPath = Join-Path $OutDir ($packageName + ".zip")
$shaPath = Join-Path $OutDir ($packageName + ".zip.sha256")

try {
    New-Item -ItemType Directory -Force -Path $stagePkg | Out-Null

    $dllName = "pluto-scr.dll"
    $loaderName = "scr-loader.exe"
    $iniName = "bridge.ini"

    $srcDll = Join-Path $BridgeDir $dllName
    $srcLoader = Join-Path $BridgeDir $loaderName
    $srcIni = Join-Path $BridgeDir $iniName

    if ($MockBridge) {
        Write-Host "MockBridge: synthesizing placeholder bridge binaries"
        Set-Content -LiteralPath (Join-Path $stagePkg $dllName) -Value "mock-pluto-scr-dll" -Encoding utf8
        Set-Content -LiteralPath (Join-Path $stagePkg $loaderName) -Value "mock-scr-loader-exe" -Encoding utf8
        if (Test-Path -LiteralPath $srcIni -PathType Leaf) {
            Copy-Item -LiteralPath $srcIni -Destination (Join-Path $stagePkg $iniName) -Force
        }
        else {
            New-MinimalBridgeIni -Path (Join-Path $stagePkg $iniName)
        }
    }
    else {
        if (-not (Test-Path -LiteralPath $srcDll -PathType Leaf)) {
            Write-ErrExit -Code 2 -Message "Missing $dllName under BridgeDir=$BridgeDir (use -MockBridge for offline packaging)"
        }
        if (-not (Test-Path -LiteralPath $srcLoader -PathType Leaf)) {
            Write-ErrExit -Code 2 -Message "Missing $loaderName under BridgeDir=$BridgeDir (use -MockBridge for offline packaging)"
        }
        Copy-Item -LiteralPath $srcDll -Destination (Join-Path $stagePkg $dllName) -Force
        Copy-Item -LiteralPath $srcLoader -Destination (Join-Path $stagePkg $loaderName) -Force
        if (Test-Path -LiteralPath $srcIni -PathType Leaf) {
            Copy-Item -LiteralPath $srcIni -Destination (Join-Path $stagePkg $iniName) -Force
        }
        else {
            Write-Host "bridge.ini missing under BridgeDir; writing minimal defaults"
            New-MinimalBridgeIni -Path (Join-Path $stagePkg $iniName)
        }
    }

    $scriptsSrc = Join-Path $root "scripts"
    $toolsSrc = Join-Path $root "tools"
    Copy-TreeFiltered -Source $scriptsSrc -Destination (Join-Path $stagePkg "scripts")
    Copy-TreeFiltered -Source $toolsSrc -Destination (Join-Path $stagePkg "tools")

    $installPath = Join-Path $stagePkg "INSTALL.md"
    Set-Content -LiteralPath $installPath -Value (Get-InstallMarkdown -PackageVersion $ver) -Encoding utf8

    if (Test-Path -LiteralPath $zipPath) {
        Remove-Item -LiteralPath $zipPath -Force
    }
    if (Test-Path -LiteralPath $shaPath) {
        Remove-Item -LiteralPath $shaPath -Force
    }

    Compress-Archive -Path $stagePkg -DestinationPath $zipPath -CompressionLevel Optimal
    $hash = Get-FileSha256Hex -Path $zipPath
    $shaLine = "{0}  {1}" -f $hash, (Split-Path -Leaf $zipPath)
    Set-Content -LiteralPath $shaPath -Value $shaLine -Encoding utf8

    Write-Host ("ZIP     : {0}" -f $zipPath)
    Write-Host ("SHA256  : {0}" -f $hash)
    Write-Host ("SHA file: {0}" -f $shaPath)
    Write-Host ("Version : {0}" -f $ver)
}
finally {
    if (Test-Path -LiteralPath $stageRoot) {
        Remove-Item -LiteralPath $stageRoot -Recurse -Force -ErrorAction SilentlyContinue
    }
}

exit 0
