<#
.SYNOPSIS
  Preflight standalone native bridge binaries and launch scr-loader.exe safely.

.DESCRIPTION
  Validates pluto-scr.dll + scr-loader.exe under -BridgeDir (exist, Win32 PE machine
  0x14C, SHA-256 printed). Starts scr-loader via ProcessStartInfo.ArgumentList.Add
  (PowerShell 7+) with argv matching native/src/loader.cpp:

    scr-loader <StarCraft PID> <absolute pluto-scr.dll path>
               [--attach-menu|--check-attach-menu <UTC start ticks>]

  Does not hardcode personal paths. Stops only processes this script started.
  Prep/attach helper only — this agent must not run SCR or inject; local Win32 use
  is for Won.

.NOTES
  Bridge DLL config/log (from native/src/bridge.cpp): bridge.ini + bridge.log live
  next to pluto-scr.dll (same directory as the loaded module). No getenv() used.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$BridgeDir,

    [string]$GameWorkingDirectory = "",

    [string]$LogDirectory = "logs",

    # Required unless -PreflightOnly or -TestExecutable.
    [int]$StarCraftPid = 0,

    [ValidateSet("", "attach-menu", "check-attach-menu")]
    [string]$AttachMode = "",

    # UTC DateTime.Ticks of StarCraft process StartTime (required for attach modes).
    [long]$TargetStartTimeTicks = 0,

    # Only validate binaries; do not start scr-loader.
    [switch]$PreflightOnly,

    # Write a minimal [pluto] bridge.ini next to the DLL if missing.
    [switch]$EnsureBridgeIni,

    # Test overrides: launch this executable instead of scr-loader (MOCK).
    [string]$TestExecutable = "",

    # One UTF-8 argument per line (avoids array-expansion eating named params).
    [string]$TestArgumentFile = "",

    # Max ms to wait for loader exit before killing the started PID (default 60s).
    [ValidateRange(1000, 3600000)]
    [int]$LoaderWaitMs = 60000
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$script:startedHandles = @()

function Write-ErrExit {
    param([int]$Code, [string]$Message)
    [Console]::Error.WriteLine($Message)
    exit $Code
}

function Test-NativeHostSupported {
    $psMajor = $PSVersionTable.PSVersion.Major
    if ($psMajor -lt 7) { return $false }
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    return ($null -ne $psi.ArgumentList)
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
    return $machine
}

function Start-NativeSafeProcessRedirected {
    param(
        [Parameter(Mandatory = $true)][string]$FilePath,
        [Parameter(Mandatory = $true)][AllowEmptyCollection()][string[]]$ArgumentList,
        [string]$WorkingDirectory = "",
        [Parameter(Mandatory = $true)][string]$StdoutPath,
        [Parameter(Mandatory = $true)][string]$StderrPath
    )

    if (-not (Test-NativeHostSupported)) {
        throw "Safe argv launch requires PowerShell 7+ with ProcessStartInfo.ArgumentList. Current PS=$($PSVersionTable.PSVersion)"
    }
    if (-not (Test-Path -LiteralPath $FilePath)) {
        throw "Executable not found: $FilePath"
    }

    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $FilePath
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    if ($WorkingDirectory) {
        $psi.WorkingDirectory = $WorkingDirectory
    }
    foreach ($arg in $ArgumentList) {
        [void]$psi.ArgumentList.Add([string]$arg)
    }

    $proc = New-Object System.Diagnostics.Process
    $proc.StartInfo = $psi
    $proc.EnableRaisingEvents = $true

    $outWriter = New-Object System.IO.StreamWriter($StdoutPath, $false, [System.Text.UTF8Encoding]::new($false))
    $outWriter.AutoFlush = $true
    $errWriter = New-Object System.IO.StreamWriter($StderrPath, $false, [System.Text.UTF8Encoding]::new($false))
    $errWriter.AutoFlush = $true
    $outLock = New-Object object
    $errLock = New-Object object

    $outHandler = {
        if ($null -ne $EventArgs.Data) {
            $w = $Event.MessageData.Writer
            $l = $Event.MessageData.Lock
            [System.Threading.Monitor]::Enter($l)
            try { $w.WriteLine($EventArgs.Data) }
            finally { [System.Threading.Monitor]::Exit($l) }
        }
    }
    $errHandler = {
        if ($null -ne $EventArgs.Data) {
            $w = $Event.MessageData.Writer
            $l = $Event.MessageData.Lock
            [System.Threading.Monitor]::Enter($l)
            try { $w.WriteLine($EventArgs.Data) }
            finally { [System.Threading.Monitor]::Exit($l) }
        }
    }

    $outSub = Register-ObjectEvent -InputObject $proc -EventName OutputDataReceived -Action $outHandler `
        -MessageData ([pscustomobject]@{ Writer = $outWriter; Lock = $outLock })
    $errSub = Register-ObjectEvent -InputObject $proc -EventName ErrorDataReceived -Action $errHandler `
        -MessageData ([pscustomobject]@{ Writer = $errWriter; Lock = $errLock })

    if (-not $proc.Start()) {
        Unregister-Event -SourceIdentifier $outSub.Name -ErrorAction SilentlyContinue
        Unregister-Event -SourceIdentifier $errSub.Name -ErrorAction SilentlyContinue
        $outWriter.Dispose()
        $errWriter.Dispose()
        throw "Failed to start process: $FilePath"
    }
    $proc.BeginOutputReadLine()
    $proc.BeginErrorReadLine()

    return [pscustomobject]@{
        Process   = $proc
        Pid       = $proc.Id
        OutWriter = $outWriter
        ErrWriter = $errWriter
        OutSub    = $outSub
        ErrSub    = $errSub
    }
}

function Complete-NativeProcessIO {
    param($Handle)
    if ($null -eq $Handle) { return }
    try {
        if ($null -ne $Handle.OutSub) {
            Unregister-Event -SourceIdentifier $Handle.OutSub.Name -ErrorAction SilentlyContinue
            Remove-Job -Id $Handle.OutSub.Id -Force -ErrorAction SilentlyContinue
        }
        if ($null -ne $Handle.ErrSub) {
            Unregister-Event -SourceIdentifier $Handle.ErrSub.Name -ErrorAction SilentlyContinue
            Remove-Job -Id $Handle.ErrSub.Id -Force -ErrorAction SilentlyContinue
        }
    }
    catch { }
    try { if ($null -ne $Handle.OutWriter) { $Handle.OutWriter.Flush(); $Handle.OutWriter.Dispose() } } catch { }
    try { if ($null -ne $Handle.ErrWriter) { $Handle.ErrWriter.Flush(); $Handle.ErrWriter.Dispose() } } catch { }
}

function Stop-StartedNativeProcesses {
    foreach ($h in @($script:startedHandles)) {
        try {
            if ($null -ne $h.Process -and -not $h.Process.HasExited) {
                Write-Host ("Stopping started process PID={0}" -f $h.Pid)
                $h.Process.Kill($true)
                $null = $h.Process.WaitForExit(5000)
            }
        }
        catch {
            [Console]::Error.WriteLine(("Cleanup warning for PID {0}: {1}" -f $h.Pid, $_.Exception.Message))
        }
        finally {
            Complete-NativeProcessIO -Handle $h
        }
    }
    $script:startedHandles = @()
}

if (-not (Test-NativeHostSupported)) {
    Write-ErrExit -Code 1 -Message "Run-NativeBridge requires PowerShell 7+ with ProcessStartInfo.ArgumentList. Current: $($PSVersionTable.PSVersion)"
}

if (-not (Test-Path -LiteralPath $BridgeDir -PathType Container)) {
    Write-ErrExit -Code 5 -Message "BridgeDir does not exist or is not a directory: $BridgeDir"
}
$bridgeDirResolved = (Resolve-Path -LiteralPath $BridgeDir).Path

if ($GameWorkingDirectory) {
    if (-not (Test-Path -LiteralPath $GameWorkingDirectory)) {
        Write-ErrExit -Code 5 -Message "GameWorkingDirectory does not exist: $GameWorkingDirectory"
    }
}

if ((Test-Path -LiteralPath $LogDirectory) -and -not (Test-Path -LiteralPath $LogDirectory -PathType Container)) {
    Write-ErrExit -Code 4 -Message "LogDirectory exists but is not a directory: $LogDirectory"
}
try {
    New-Item -ItemType Directory -Force -Path $LogDirectory | Out-Null
    if (-not (Test-Path -LiteralPath $LogDirectory -PathType Container)) {
        Write-ErrExit -Code 4 -Message "Failed to create LogDirectory (path is not a directory): $LogDirectory"
    }
}
catch {
    Write-ErrExit -Code 4 -Message ("Failed to create LogDirectory: {0}" -f $_.Exception.Message)
}
$logDirResolved = (Resolve-Path -LiteralPath $LogDirectory).Path

$dllPath = Join-Path $bridgeDirResolved "pluto-scr.dll"
$loaderPath = Join-Path $bridgeDirResolved "scr-loader.exe"

if (-not (Test-Path -LiteralPath $dllPath -PathType Leaf)) {
    Write-ErrExit -Code 2 -Message "Missing pluto-scr.dll in BridgeDir: $dllPath"
}
if (-not (Test-Path -LiteralPath $loaderPath -PathType Leaf)) {
    Write-ErrExit -Code 2 -Message "Missing scr-loader.exe in BridgeDir: $loaderPath"
}

# Preflight: PE + SHA-256 (always; MOCK fixtures must be valid Win32 stubs).
try {
    $null = Assert-PeWin32 -Path $dllPath
    $null = Assert-PeWin32 -Path $loaderPath
}
catch {
    Write-ErrExit -Code 3 -Message $_.Exception.Message
}

$dllSha = Get-FileSha256Hex -Path $dllPath
$loaderSha = Get-FileSha256Hex -Path $loaderPath
$dllItem = Get-Item -LiteralPath $dllPath
$loaderItem = Get-Item -LiteralPath $loaderPath

Write-Host "BridgeDir : $bridgeDirResolved"
Write-Host ("DLL path  : {0}" -f $dllItem.FullName)
Write-Host ("DLL size  : {0} bytes" -f $dllItem.Length)
Write-Host ("DLL SHA256: {0}" -f $dllSha)
Write-Host ("DLL arch  : Win32 (PE machine 0x14C)")
Write-Host ("Loader    : {0}" -f $loaderItem.FullName)
Write-Host ("Loader size: {0} bytes" -f $loaderItem.Length)
Write-Host ("Loader SHA256: {0}" -f $loaderSha)
Write-Host ("Loader arch: Win32 (PE machine 0x14C)")

if ($EnsureBridgeIni) {
    $iniPath = Join-Path $bridgeDirResolved "bridge.ini"
    if (-not (Test-Path -LiteralPath $iniPath -PathType Leaf)) {
        @(
            "[pluto]"
            "jbwapi_server=1"
            "jbwapi_client_wait_ms=3000"
            "speed_ms=0"
            "multiplayer=0"
        ) | Set-Content -LiteralPath $iniPath -Encoding utf8
        Write-Host "Wrote minimal bridge.ini (jbwapi_server=1) at $iniPath"
    }
    else {
        Write-Host "bridge.ini already present: $iniPath"
    }
}

if ($PreflightOnly) {
    Write-Host "PreflightOnly: binaries OK; not starting scr-loader."
    exit 0
}

$filePath = $null
$argList = @()

if ($TestExecutable) {
    if (-not (Test-Path -LiteralPath $TestExecutable)) {
        Write-ErrExit -Code 2 -Message "TestExecutable not found: $TestExecutable"
    }
    $filePath = (Resolve-Path -LiteralPath $TestExecutable).Path
    if (-not $TestArgumentFile) {
        Write-ErrExit -Code 3 -Message "TestExecutable requires -TestArgumentFile (one argv per line)"
    }
    if (-not (Test-Path -LiteralPath $TestArgumentFile)) {
        Write-ErrExit -Code 2 -Message "TestArgumentFile not found: $TestArgumentFile"
    }
    $argList = @(Get-Content -LiteralPath $TestArgumentFile -Encoding utf8)
}
else {
    if ($StarCraftPid -le 0) {
        Write-ErrExit -Code 3 -Message "StarCraftPid must be > 0 (or pass -PreflightOnly / -TestExecutable)"
    }
    if ($AttachMode -and $TargetStartTimeTicks -le 0) {
        Write-ErrExit -Code 3 -Message "AttachMode requires -TargetStartTimeTicks (UTC StartTime.Ticks of SCR process)"
    }
    if (-not $AttachMode -and $TargetStartTimeTicks -ne 0) {
        Write-ErrExit -Code 3 -Message "TargetStartTimeTicks requires -AttachMode attach-menu|check-attach-menu"
    }

    $filePath = $loaderItem.FullName
    $dllAbs = $dllItem.FullName
    $argList = @("$StarCraftPid", $dllAbs)
    if ($AttachMode) {
        $argList += @("--$AttachMode", "$TargetStartTimeTicks")
    }
}

$workDir = $bridgeDirResolved
if ($GameWorkingDirectory) {
    $workDir = (Resolve-Path -LiteralPath $GameWorkingDirectory).Path
}

$stamp = Get-Date -Format "yyyyMMdd-HHmmss-fff"
$stdoutLog = Join-Path $logDirResolved ("native-loader-{0}-stdout.log" -f $stamp)
$stderrLog = Join-Path $logDirResolved ("native-loader-{0}-stderr.log" -f $stamp)

Write-Host ("Starting loader exe={0} workdir={1}" -f $filePath, $workDir)
Write-Host ("argv: {0}" -f ($argList -join " | "))
Write-Host ("stdout={0}" -f $stdoutLog)
Write-Host ("stderr={0}" -f $stderrLog)
Write-Host "Note: after inject, bridge writes bridge.log next to pluto-scr.dll (not under LogDirectory)."

try {
    try {
        $handle = Start-NativeSafeProcessRedirected -FilePath $filePath -ArgumentList $argList `
            -WorkingDirectory $workDir `
            -StdoutPath $stdoutLog `
            -StderrPath $stderrLog
    }
    catch {
        Write-ErrExit -Code 1 -Message ("Process start failure: {0}" -f $_.Exception.Message)
    }

    $script:startedHandles += $handle
    Write-Host ("Loader PID={0} (cleanup stops only this PID)" -f $handle.Pid)

    $exited = $handle.Process.WaitForExit($LoaderWaitMs)
    if (-not $exited) {
        [Console]::Error.WriteLine("Loader did not exit within ${LoaderWaitMs}ms; stopping PID $($handle.Pid)")
        Stop-StartedNativeProcesses
        exit 6
    }

    Complete-NativeProcessIO -Handle $handle
    $script:startedHandles = @($script:startedHandles | Where-Object { $_.Pid -ne $handle.Pid })

    $code = $handle.Process.ExitCode
    if (Test-Path -LiteralPath $stdoutLog) {
        Get-Content -LiteralPath $stdoutLog -ErrorAction SilentlyContinue | ForEach-Object { Write-Host $_ }
    }
    if (Test-Path -LiteralPath $stderrLog) {
        Get-Content -LiteralPath $stderrLog -ErrorAction SilentlyContinue | ForEach-Object { [Console]::Error.WriteLine($_) }
    }

    if ($null -eq $code) {
        Write-ErrExit -Code 1 -Message "Loader process ended without an exit code"
    }
    exit [int]$code
}
finally {
    Stop-StartedNativeProcesses
}
