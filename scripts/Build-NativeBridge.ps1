<#
.SYNOPSIS
  Builds the native JBWAPI bridge as an MSVC Win32 (x86) DLL and runs contract tests.

.DESCRIPTION
  Configures cmake -S native -B native/build-win32 -A Win32, builds Release,
  runs ctest -C Release, then prints pluto-scr.dll path / size / SHA-256.
  Requires Visual Studio C++ x86 tools and PowerShell 7+. No live SCR injection.
#>
[CmdletBinding()]
param(
    [string]$BuildDirectory = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

if ($PSVersionTable.PSVersion.Major -lt 7) {
    [Console]::Error.WriteLine("PowerShell 7+ required (got $($PSVersionTable.PSVersion))")
    exit 2
}

$repoRoot = Split-Path -Parent $PSScriptRoot
if (-not $BuildDirectory) {
    $BuildDirectory = Join-Path $repoRoot "native/build-win32"
}

function Write-ErrExit {
    param([int]$Code, [string]$Message)
    [Console]::Error.WriteLine($Message)
    exit $Code
}

function Get-FileSha256 {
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

function Assert-PeWin32 {
    param([string]$Path)
    $bytes = [System.IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -lt 0x40) { throw "PE too small: $Path" }
    if ($bytes[0] -ne 0x4D -or $bytes[1] -ne 0x5A) { throw "Not an MZ image: $Path" }
    $peOffset = [BitConverter]::ToInt32($bytes, 0x3C)
    if ($peOffset -lt 0 -or ($peOffset + 6) -gt $bytes.Length) { throw "Invalid PE offset in $Path" }
    if ($bytes[$peOffset] -ne 0x50 -or $bytes[$peOffset + 1] -ne 0x45) {
        throw "Missing PE signature: $Path"
    }
    $machine = [BitConverter]::ToUInt16($bytes, $peOffset + 4)
    # IMAGE_FILE_MACHINE_I386 = 0x14C
    if ($machine -ne 0x14C) {
        throw "Expected Win32 (i386) PE machine 0x14C, got 0x$($machine.ToString('X')) for $Path"
    }
}

Push-Location $repoRoot
try {
    if (-not (Test-Path -LiteralPath "native/CMakeLists.txt")) {
        Write-ErrExit -Code 3 -Message "native/CMakeLists.txt missing; run from Bridge repo root"
    }

    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path -LiteralPath $vswhere)) {
        Write-ErrExit -Code 4 -Message "vswhere.exe not found; install Visual Studio C++ tools (x86)"
    }
    $vsPath = & $vswhere -latest -products '*' `
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        -property installationPath
    if (-not $vsPath) {
        Write-ErrExit -Code 4 -Message "Visual Studio C++ x86/x64 tools are required (MSVC Win32)"
    }

    $cmake = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
    if (-not (Test-Path -LiteralPath $cmake)) {
        $cmd = Get-Command cmake -ErrorAction SilentlyContinue
        if ($null -eq $cmd) {
            Write-ErrExit -Code 5 -Message "cmake not found (VS CMake component or PATH)"
        }
        $cmake = $cmd.Source
    }

    Write-Host "VS=$vsPath"
    Write-Host "cmake=$cmake"
    Write-Host "Configuring native Win32 → $BuildDirectory"

    & $cmake -S native -B $BuildDirectory -A Win32 `
        -DBUILD_TESTING=ON `
        "-DCMAKE_GENERATOR_INSTANCE=$vsPath"
    if ($LASTEXITCODE -ne 0) {
        Write-ErrExit -Code 6 -Message "CMake configure failed ($LASTEXITCODE)"
    }

    & $cmake --build $BuildDirectory --config Release --parallel
    if ($LASTEXITCODE -ne 0) {
        Write-ErrExit -Code 7 -Message "CMake build failed ($LASTEXITCODE)"
    }

    & ctest --test-dir $BuildDirectory -C Release --output-on-failure
    if ($LASTEXITCODE -ne 0) {
        Write-ErrExit -Code 8 -Message "ctest failed ($LASTEXITCODE)"
    }

    $dll = Join-Path $BuildDirectory "Release/pluto-scr.dll"
    if (-not (Test-Path -LiteralPath $dll)) {
        # Single-config generators may place the DLL at the build root.
        $alt = Join-Path $BuildDirectory "pluto-scr.dll"
        if (Test-Path -LiteralPath $alt) { $dll = $alt }
        else { Write-ErrExit -Code 9 -Message "Built DLL missing: expected Release/pluto-scr.dll" }
    }

    Assert-PeWin32 -Path $dll
    $item = Get-Item -LiteralPath $dll
    $sha = Get-FileSha256 -Path $dll
    Write-Host "DLL path : $($item.FullName)"
    Write-Host "DLL size : $($item.Length) bytes"
    Write-Host "DLL SHA256: $sha"
    Write-Host "DLL arch : Win32 (PE machine 0x14C)"
    exit 0
}
finally {
    Pop-Location
}
