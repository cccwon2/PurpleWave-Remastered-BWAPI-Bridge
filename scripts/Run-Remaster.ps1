#Requires -Version 7.0
<#
.SYNOPSIS
  Launch PurpleWave against Pluto-Remastered-v2 JBWAPI server mode (exclusive AI control).

.DESCRIPTION
  Does NOT start StarCraft. Operator must already have SCR + bridge running with
  -JbwapiServer (Pluto AIModule not loaded). Working directory should be the SCR
  x86 folder so BWAPI data paths resolve.

  JVM bitness: PurpleWave upstream documents 32-bit JDK 8. Probe A/B used 64-bit
  JRE successfully for read-only connect — for full AI, prefer 32-bit JDK 8 first;
  if only 64-bit is available, try it and record the result (do not invent PASS).

  Runs Java synchronously: waits until the JVM exits and propagates its exit code.
  Fire-and-forget Start breaks the rematch loop in Start-PurpleWaveRemaster.ps1
  (many clients fight for bwapi_pipe → "all pipe instances busy"). Refuses to start
  if another java.exe is already running this jar.

.PARAMETER JavaPath
  Absolute path to java.exe (prefer 32-bit JDK/JRE 8).

.PARAMETER JarPath
  PurpleWave fat JAR (default: target/PurpleWave-1.0.jar under repo root).

.PARAMETER GameWorkingDirectory
  SCR x86 folder (StarCraft.exe directory).

.PARAMETER ServerProcessId
  Optional SCR PID to pin via -Dbwapi.serverProcessId (avoids wrong game table row).

.PARAMETER Xmx
  Max heap (default 1024m).
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)][string]$JavaPath,
  [string]$JarPath = '',
  [Parameter(Mandatory = $true)][string]$GameWorkingDirectory,
  [int]$ServerProcessId = 0,
  [string]$Xmx = '1024m',
  [string]$Xms = '1024m',
  [switch]$DebugPurple
)

$ErrorActionPreference = 'Stop'
$scriptParent = Split-Path -Parent $PSScriptRoot
if (-not $JarPath) {
  # Prefer a PurpleWave checkout jar; this helper may live under the bridge
  # repo scripts/ or under PurpleWaveDir\scripts after auto-sync.
  $candidates = @(
    (Join-Path $scriptParent 'target\PurpleWave-1.0.jar'),
    'C:\Games\PurpleWave\target\PurpleWave-1.0.jar'
  )
  if ($env:PURPLEWAVE_DIR) {
    $candidates = @(Join-Path $env:PURPLEWAVE_DIR 'target\PurpleWave-1.0.jar') + $candidates
  }
  foreach ($c in $candidates) {
    if ($c -and (Test-Path -LiteralPath $c -PathType Leaf)) {
      $JarPath = $c
      break
    }
  }
}
if (-not (Test-Path -LiteralPath $JavaPath)) { throw "Java not found: $JavaPath" }
if (-not $JarPath -or -not (Test-Path -LiteralPath $JarPath)) {
  throw "JAR not found: $JarPath (pass -JarPath or place PurpleWave-1.0.jar under target/)"
}
if (-not (Test-Path -LiteralPath $GameWorkingDirectory)) {
  throw "Game working directory missing: $GameWorkingDirectory"
}

$JarPath = (Resolve-Path -LiteralPath $JarPath).Path
$jarLeaf = [System.IO.Path]::GetFileName($JarPath)

function Get-JavaProcessesRunningJar {
  param([string]$JarFullPath, [string]$JarFileName)
  # Prefer CIM command line (Windows). Match full path or leaf so operator -JarPath variants still hit.
  $hits = [System.Collections.Generic.List[object]]::new()
  try {
    $procs = Get-CimInstance -ClassName Win32_Process -Filter "Name = 'java.exe'" -ErrorAction SilentlyContinue
  }
  catch {
    $procs = $null
  }
  if ($null -eq $procs) { return @() }
  foreach ($p in @($procs)) {
    $cmd = $p.CommandLine
    if (-not $cmd) { continue }
    $cmdNorm = $cmd.Replace('/', '\')
    $fullNorm = $JarFullPath.Replace('/', '\')
    if ($cmdNorm.IndexOf($fullNorm, [StringComparison]::OrdinalIgnoreCase) -ge 0 -or
        $cmdNorm.IndexOf($JarFileName, [StringComparison]::OrdinalIgnoreCase) -ge 0) {
      $hits.Add($p) | Out-Null
    }
  }
  return @($hits)
}

# Create standard BWAPI bot data dirs under the SCR workdir (non-destructive mkdir).
foreach ($rel in @('bwapi-data\AI', 'bwapi-data\read', 'bwapi-data\write')) {
  $dir = Join-Path $GameWorkingDirectory $rel
  if (-not (Test-Path -LiteralPath $dir)) {
    New-Item -ItemType Directory -Path $dir | Out-Null
  }
}

# Guard: one PurpleWave jar client at a time (named pipe bwapi_pipe_<pid> is single-client).
$already = @(Get-JavaProcessesRunningJar -JarFullPath $JarPath -JarFileName $jarLeaf)
if ($already.Count -gt 0) {
  $summary = ($already | ForEach-Object { "PID=$($_.ProcessId)" }) -join ', '
  [Console]::Error.WriteLine(
    "Refusing duplicate start: java.exe already running jar '$jarLeaf' ($summary). " +
    "Stop that process (or wait for match end) before starting another — otherwise clients fight for bwapi_pipe.")
  exit 10
}

$psi = [System.Diagnostics.ProcessStartInfo]::new()
$psi.FileName = $JavaPath
$psi.WorkingDirectory = $GameWorkingDirectory
$psi.UseShellExecute = $false
$null = $psi.ArgumentList.Add("-Xms$Xms")
$null = $psi.ArgumentList.Add("-Xmx$Xmx")
# Sync JBWAPI like ConnectionProbe — avoids async GameData tears (isReplay/self null).
$null = $psi.ArgumentList.Add('-Dpurplewave.jbwapi.sync=true')
if ($DebugPurple) { $null = $psi.ArgumentList.Add('-Dpurpledebug=true') }
if ($ServerProcessId -gt 0) {
  $null = $psi.ArgumentList.Add("-Dbwapi.serverProcessId=$ServerProcessId")
}
$null = $psi.ArgumentList.Add('-jar')
$null = $psi.ArgumentList.Add($JarPath)

$jarHash = (Get-FileHash -LiteralPath $JarPath -Algorithm SHA256).Hash.ToLowerInvariant()
Write-Host "Starting PurpleWave Remaster client"
Write-Host "  java: $JavaPath"
Write-Host "  jar:  $JarPath"
Write-Host "  jar_sha256: $jarHash"
Write-Host "  cwd:  $GameWorkingDirectory"
if ($ServerProcessId -gt 0) { Write-Host "  pin:  bwapi.serverProcessId=$ServerProcessId" }
Write-Host "  Keep this jar_sha256 for retests; do not swap the validated JAR mid-triage."

# Blocking wait: rematch loop in Start-PurpleWaveRemaster.ps1 must not continue until this JVM exits.
$proc = [System.Diagnostics.Process]::Start($psi)
if ($null -eq $proc) {
  throw "Failed to start java process for $JarPath"
}
Write-Host "PurpleWave PID $($proc.Id); waiting until java exits (blocking)..."

$script:userCancel = $false
$cancelHandler = $null
try {
  $cancelHandler = [ConsoleCancelEventHandler] {
    param($sender, $e)
    $e.Cancel = $true
    $script:userCancel = $true
    [Console]::Error.WriteLine("")
    [Console]::Error.WriteLine("Ctrl+C: stopping PurpleWave java PID=$($proc.Id)...")
    try {
      if (-not $proc.HasExited) { $proc.Kill() }
    }
    catch { }
  }
  [Console]::CancelKeyPress += $cancelHandler
}
catch {
  $cancelHandler = $null
}

try {
  $proc.WaitForExit()
}
finally {
  if ($null -ne $cancelHandler) {
    try { [Console]::CancelKeyPress -= $cancelHandler } catch { }
  }
  if (-not $proc.HasExited) {
    try {
      $proc.Kill()
      $null = $proc.WaitForExit(5000)
    }
    catch { }
  }
}

if ($script:userCancel) {
  Write-Host "PurpleWave stopped by Ctrl+C (PID=$($proc.Id))."
  exit 0
}

$exitCode = 0
if ($proc.HasExited) {
  $exitCode = $proc.ExitCode
}
else {
  $exitCode = 1
}
Write-Host "PurpleWave java exited code=$exitCode (PID=$($proc.Id))"
exit $exitCode
