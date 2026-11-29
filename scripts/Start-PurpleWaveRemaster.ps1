#Requires -Version 7.0
<#
.SYNOPSIS
  One-click PurpleWave Remaster launch: ensure SCR, attach native bridge, start PurpleWave.

.DESCRIPTION
  PowerShell 7+ helper that:
    1) Stops leftover java (prior Probe/PW) when -Force; otherwise warns and exits if java is found.
    2) Detects StarCraft. If none, Start-Process (Join-Path GameWorkingDirectory StarCraft.exe)
       -ArgumentList "-launch" (not Battle.net). Then (default) polls until StarCraft.exe exists
       AND MainWindowHandle -ne 0, waits -AutoAttachDelaySeconds (default 8), and continues.
       Pass -WaitForEnter for the old manual "press Enter at remaster menu" prompt after auto-start.
       -SkipMenuPrompt skips Enter when -WaitForEnter is set, and skips window-ready/delay waits
       (tests / non-interactive).
    3) Unless -SkipAttach, runs scripts/Run-NativeBridge.ps1 (attach-menu) against that PID.
    4) Runs PurpleWaveDir\scripts\Run-Remaster.ps1 pinned to the SCR PID.
       By default, while that StarCraft PID is still alive, if Run-Remaster exits (typical after
       MATCH_ENDED / broken pipe), waits RematchRestartDelayMs (~2s) and restarts it for rematch.
       Pass -SingleMatch to run once only. Ctrl+C exits the rematch loop cleanly (no restart).

  Does not use the Battle.net launcher. Auto-start binary is always StarCraft.exe under
  -GameWorkingDirectory (default: C:\Program Files (x86)\StarCraft\x86\StarCraft.exe).

.EXAMPLE
  pwsh -NoProfile -File scripts\Start-PurpleWaveRemaster.ps1 -Force

.EXAMPLE
  pwsh -NoProfile -File scripts\Start-PurpleWaveRemaster.ps1 `
    -BridgeDir 'native\build-win32\Release' `
    -JavaPath 'C:\Path\To\java.exe' `
    -Force

.EXAMPLE
  # One match only (disable rematch restart loop)
  pwsh -NoProfile -File scripts\Start-PurpleWaveRemaster.ps1 -Force -SingleMatch

.EXAMPLE
  # Old manual Enter-at-menu behavior
  pwsh -NoProfile -File scripts\Start-PurpleWaveRemaster.ps1 -Force -WaitForEnter

.EXAMPLE
  # Shorter post-window stabilization before attach
  pwsh -NoProfile -File scripts\Start-PurpleWaveRemaster.ps1 -Force -AutoAttachDelaySeconds 4

.NOTES
  Prep/attach helper only — cloud agents must not run live SCR. Offline MOCK coverage lives
  in src/test/powershell/StartPurpleWaveRemaster.Tests.ps1.
#>
[CmdletBinding()]
param(
    [string]$BridgeDir = "",

    [string]$PurpleWaveDir = "C:\Games\PurpleWave",

    [string]$GameWorkingDirectory = "C:\Program Files (x86)\StarCraft\x86",

    [string]$JavaPath = "",

    [string]$LogDirectory = "logs",

    # Kill leftover java without interactive confirm. Without -Force, leftover java → warn + exit.
    [switch]$Force,

    # Skip Run-NativeBridge; still launches PurpleWave against the SCR PID.
    [switch]$SkipAttach,

    # Optional: old manual "press Enter at remaster menu" after auto-start (default is auto-attach).
    [switch]$WaitForEnter,

    # With -WaitForEnter: skip the Enter prompt. Without it: skip window-ready poll + AutoAttachDelay
    # (tests / non-interactive).
    [switch]$SkipMenuPrompt,

    # Run Run-Remaster once and exit (disable default rematch restart loop).
    [switch]$SingleMatch,

    # Max ms to wait for StarCraft process / main window after auto-start (or already-running ready).
    [ValidateRange(1000, 600000)]
    [int]$StarCraftStartTimeoutMs = 180000,

    # Seconds to wait after MainWindowHandle is non-zero before attach (default 8). Ignored with -WaitForEnter
    # unless -SkipMenuPrompt also skips auto waits.
    [ValidateRange(0, 600)]
    [int]$AutoAttachDelaySeconds = 8,

    # Delay before restarting Run-Remaster when SCR is still alive (default ~2s).
    [ValidateRange(0, 600000)]
    [int]$RematchRestartDelayMs = 2000,

    # --- MOCK / test overrides (offline smoke; no live SCR) ---
    # Pretend this PID is already-running StarCraft (skip auto-start + window/Enter waits).
    [int]$TestStarCraftPid = 0,

    # UTC StartTime.Ticks for -TestStarCraftPid (default: UtcNow ticks).
    [long]$TestStarCraftStartTicks = 0,

    # Process name used with Get-Process (default StarCraft).
    [string]$TestStarCraftProcessName = "StarCraft",

    # Override path to StarCraft.exe for auto-start (default: GameWorkingDirectory\StarCraft.exe).
    [string]$TestStarCraftExe = "",

    # Override Run-NativeBridge.ps1 path.
    [string]$TestNativeBridgeScript = "",

    # Override Run-Remaster.ps1 path.
    [string]$TestRemasterScript = "",

    # MOCK rematch alive budget: after each Run-Remaster exit, report SCR alive this many
    # times then dead. -1 = real Get-Process -Id check (default). Tests use >= 0.
    [int]$TestAliveAfterExits = -1
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot

function Write-ErrExit {
    param([int]$Code, [string]$Message)
    [Console]::Error.WriteLine($Message)
    exit $Code
}

function Test-HostSupported {
    $psMajor = $PSVersionTable.PSVersion.Major
    if ($psMajor -lt 7) { return $false }
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    return ($null -ne $psi.ArgumentList)
}

function Resolve-JavaPath {
    param([string]$Configured)
    if ($Configured) {
        if (-not (Test-Path -LiteralPath $Configured -PathType Leaf)) {
            Write-ErrExit -Code 1 -Message "JavaPath not found: $Configured"
        }
        return (Resolve-Path -LiteralPath $Configured).Path
    }
    $cmd = Get-Command java -ErrorAction SilentlyContinue
    if ($null -eq $cmd -or -not $cmd.Source) {
        Write-ErrExit -Code 1 -Message "Java not found on PATH. Pass -JavaPath to java.exe (prefer 32-bit JDK/JRE 8)."
    }
    return $cmd.Source
}

function Find-NewestPlutoDllDir {
    param([string]$SearchRoot)
    $hits = @(Get-ChildItem -LiteralPath $SearchRoot -Filter "pluto-scr.dll" -File -Recurse -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTimeUtc -Descending)
    if (@($hits).Count -eq 0) { return $null }
    return $hits[0].Directory.FullName
}

function Resolve-BridgeDir {
    param([string]$Configured, [string]$RepoRoot)
    if ($Configured) {
        $candidate = $Configured
        if (-not [System.IO.Path]::IsPathRooted($candidate)) {
            $candidate = Join-Path $RepoRoot $Configured
        }
        if ((Test-Path -LiteralPath $candidate -PathType Container) -and
            (Test-Path -LiteralPath (Join-Path $candidate "pluto-scr.dll") -PathType Leaf)) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
        Write-Host "Configured BridgeDir missing or has no pluto-scr.dll: $candidate"
        Write-Host "Searching repo for newest pluto-scr.dll..."
    }
    else {
        $defaultRel = Join-Path "native" (Join-Path "build-win32" "Release")
        $defaultPath = Join-Path $RepoRoot $defaultRel
        if ((Test-Path -LiteralPath $defaultPath -PathType Container) -and
            (Test-Path -LiteralPath (Join-Path $defaultPath "pluto-scr.dll") -PathType Leaf)) {
            return (Resolve-Path -LiteralPath $defaultPath).Path
        }
        Write-Host "Default BridgeDir missing ($defaultRel); searching repo for newest pluto-scr.dll..."
    }

    $found = Find-NewestPlutoDllDir -SearchRoot $RepoRoot
    if (-not $found) {
        Write-ErrExit -Code 2 -Message "No pluto-scr.dll found under repo. Build with scripts/Build-NativeBridge.ps1 or pass -BridgeDir."
    }
    Write-Host "Using BridgeDir from newest pluto-scr.dll: $found"
    return $found
}

function Get-LeftoverJavaProcesses {
    # Prior Probe / PurpleWave leave java.exe running and conflict on JBWAPI attach.
    # -NoEnumerate keeps a single Process as a one-element array under StrictMode.
    $items = @(Get-Process -Name "java" -ErrorAction SilentlyContinue)
    Write-Output -NoEnumerate $items
}

function Stop-LeftoverJava {
    param([switch]$ForceKill)
    $procs = Get-LeftoverJavaProcesses
    if ($null -eq $procs) { $procs = @() }
    if ($procs -isnot [System.Array]) { $procs = @($procs) }
    if ($procs.Count -eq 0) { return }

    $summary = ($procs | ForEach-Object { "PID=$($_.Id)" }) -join ", "
    Write-Host "Found leftover java process(es): $summary" -ForegroundColor Yellow
    Write-Host "These often belong to a prior Probe or PurpleWave run and can block JBWAPI attach."

    if (-not $ForceKill) {
        Write-ErrExit -Code 9 -Message "Refusing to continue while java is running. Re-run with -Force to Stop-Process those PIDs, or close them manually."
    }

    foreach ($p in $procs) {
        Write-Host "Stopping java PID=$($p.Id) (-Force)..."
        try {
            Stop-Process -Id $p.Id -Force -ErrorAction Stop
        }
        catch {
            Write-ErrExit -Code 9 -Message ("Failed to stop java PID={0}: {1}" -f $p.Id, $_.Exception.Message)
        }
    }
    Start-Sleep -Milliseconds 500
    $left = Get-LeftoverJavaProcesses
    if ($null -eq $left) { $left = @() }
    if ($left -isnot [System.Array]) { $left = @($left) }
    if ($left.Count -gt 0) {
        Write-ErrExit -Code 9 -Message ("java still running after -Force stop: {0}" -f (($left | ForEach-Object { $_.Id }) -join ", "))
    }
    Write-Host "Leftover java stopped."
}

function Get-StarCraftProcesses {
    param([string]$ProcessName)
    $items = @(Get-Process -Name $ProcessName -ErrorAction SilentlyContinue)
    Write-Output -NoEnumerate $items
}

function Wait-ForStarCraftProcess {
    param(
        [string]$ProcessName,
        [int]$TimeoutMs
    )
    $deadline = [datetime]::UtcNow.AddMilliseconds($TimeoutMs)
    while ([datetime]::UtcNow -lt $deadline) {
        $procs = Get-StarCraftProcesses -ProcessName $ProcessName
        if ($null -eq $procs) { $procs = @() }
        if ($procs -isnot [System.Array]) { $procs = @($procs) }
        if ($procs.Count -gt 0) {
            Write-Output -NoEnumerate $procs
            return
        }
        Start-Sleep -Milliseconds 500
    }
    Write-Output -NoEnumerate @()
}

function Test-StarCraftMainWindowReady {
    param([System.Diagnostics.Process]$Process)
    if ($null -eq $Process) { return $false }
    try {
        $fresh = Get-Process -Id $Process.Id -ErrorAction Stop
    }
    catch {
        return $false
    }
    # MainWindowHandle is IntPtr; treat 0 / Zero as "not ready".
    return ($null -ne $fresh.MainWindowHandle -and [int64]$fresh.MainWindowHandle -ne 0)
}

function Wait-ForStarCraftWindowReady {
    param(
        [string]$ProcessName,
        [int]$TimeoutMs
    )
    $deadline = [datetime]::UtcNow.AddMilliseconds($TimeoutMs)
    while ([datetime]::UtcNow -lt $deadline) {
        $procs = Get-StarCraftProcesses -ProcessName $ProcessName
        if ($null -eq $procs) { $procs = @() }
        if ($procs -isnot [System.Array]) { $procs = @($procs) }
        foreach ($candidate in $procs) {
            if (Test-StarCraftMainWindowReady -Process $candidate) {
                try {
                    $fresh = Get-Process -Id $candidate.Id -ErrorAction Stop
                }
                catch {
                    continue
                }
                Write-Host ("StarCraft window ready PID={0} MainWindowHandle={1}" -f `
                    $fresh.Id, $fresh.MainWindowHandle)
                Write-Output -NoEnumerate @($fresh)
                return
            }
        }
        Start-Sleep -Milliseconds 500
    }
    Write-Output -NoEnumerate @()
}

function Wait-ForAutoAttachReady {
    param(
        [string]$ProcessName,
        [int]$TimeoutMs,
        [int]$DelaySeconds
    )
    Write-Host ("Waiting up to {0}ms for '{1}' process with MainWindowHandle -ne 0..." -f `
        $TimeoutMs, $ProcessName)
    $ready = Wait-ForStarCraftWindowReady -ProcessName $ProcessName -TimeoutMs $TimeoutMs
    if ($null -eq $ready) { $ready = @() }
    if ($ready -isnot [System.Array]) { $ready = @($ready) }
    if ($ready.Count -eq 0) {
        Write-Output -NoEnumerate @()
        return
    }
    if ($DelaySeconds -gt 0) {
        Write-Host ("Window ready; waiting AutoAttachDelaySeconds={0} before attach..." -f $DelaySeconds)
        Start-Sleep -Seconds $DelaySeconds
    }
    else {
        Write-Host "Window ready; AutoAttachDelaySeconds=0 — continuing immediately"
    }
    # Re-fetch after delay in case the process was replaced while stabilizing.
    $refresh = Get-StarCraftProcesses -ProcessName $ProcessName
    if ($null -eq $refresh) { $refresh = @() }
    if ($refresh -isnot [System.Array]) { $refresh = @($refresh) }
    Write-Output -NoEnumerate $refresh
}

function Start-StarCraftExe {
    param(
        [string]$ExePath,
        [string]$WorkingDirectory
    )
    if (-not (Test-Path -LiteralPath $ExePath -PathType Leaf)) {
        Write-ErrExit -Code 5 -Message "StarCraft.exe not found for auto-start: $ExePath (expected under GameWorkingDirectory; not Battle.net launcher)"
    }
    # Exact operator launch: Start-Process <GameWorkingDirectory>\StarCraft.exe -ArgumentList "-launch"
    Write-Host "Starting StarCraft: Start-Process `"$ExePath`" -ArgumentList `"-launch`""
    Write-Host "  working directory: $WorkingDirectory"
    try {
        $proc = Start-Process -FilePath $ExePath -ArgumentList "-launch" -WorkingDirectory $WorkingDirectory -PassThru
    }
    catch {
        Write-ErrExit -Code 1 -Message ("Failed to start StarCraft.exe: {0}" -f $_.Exception.Message)
    }
    if ($null -eq $proc) {
        Write-ErrExit -Code 1 -Message "Failed to start StarCraft.exe (null process): $ExePath"
    }
    Write-Host ("Started StarCraft.exe PID={0} (-launch); waiting for process name to appear if needed" -f $proc.Id)
    return $proc
}

function Test-StarCraftPidAlive {
    param([int]$ProcessId)
    # MOCK: consume TestAliveAfterExits budget (set in main). -1 → real PID check.
    if ($script:testAliveBudget -ge 0) {
        if ($script:testAliveBudget -gt 0) {
            $script:testAliveBudget--
            Write-Host ("MOCK/Test: StarCraft PID={0} still alive (budget left={1})" -f $ProcessId, $script:testAliveBudget)
            return $true
        }
        Write-Host ("MOCK/Test: StarCraft PID={0} reported dead (alive budget exhausted)" -f $ProcessId)
        return $false
    }
    try {
        $null = Get-Process -Id $ProcessId -ErrorAction Stop
        return $true
    }
    catch {
        return $false
    }
}

function Resolve-StarCraftTarget {
    param(
        [int]$TestPid,
        [long]$TestTicks,
        [string]$ProcessName,
        [string]$GameWorkDir,
        [string]$ExeOverride,
        [int]$StartTimeoutMs,
        [int]$AutoAttachDelaySec,
        [switch]$ManualEnter,
        [switch]$NoMenuPrompt
    )

    if ($TestPid -gt 0) {
        $ticks = $TestTicks
        if ($ticks -le 0) {
            $ticks = [datetime]::UtcNow.Ticks
        }
        Write-Host "MOCK/Test: using TestStarCraftPid=$TestPid (skip auto-start + window/Enter waits)"
        return [pscustomobject]@{
            Id                 = $TestPid
            StartTimeUtcTicks  = $ticks
            AutoStarted        = $false
        }
    }

    $autoStarted = $false
    $existing = Get-StarCraftProcesses -ProcessName $ProcessName
    if ($null -eq $existing) { $existing = @() }
    if ($existing -isnot [System.Array]) { $existing = @($existing) }
    if ($existing.Count -gt 0) {
        if ($existing.Count -gt 1) {
            Write-Host ("Warning: multiple '{0}' processes ({1}); using first PID={2}" -f `
                $ProcessName, (($existing | ForEach-Object { $_.Id }) -join ", "), $existing[0].Id) -ForegroundColor Yellow
        }
        $sc = $existing[0]
        Write-Host ("StarCraft already running PID={0}; skipping auto-start" -f $sc.Id)
    }
    else {
        if (-not (Test-Path -LiteralPath $GameWorkDir -PathType Container)) {
            Write-ErrExit -Code 5 -Message "GameWorkingDirectory does not exist: $GameWorkDir"
        }
        $workResolved = (Resolve-Path -LiteralPath $GameWorkDir).Path
        $exePath = if ($ExeOverride) { $ExeOverride } else { Join-Path $workResolved "StarCraft.exe" }

        $null = Start-StarCraftExe -ExePath $exePath -WorkingDirectory $workResolved
        Write-Host ("Waiting up to {0}ms for process name '{1}'..." -f $StartTimeoutMs, $ProcessName)
        $appeared = Wait-ForStarCraftProcess -ProcessName $ProcessName -TimeoutMs $StartTimeoutMs
        if ($null -eq $appeared) { $appeared = @() }
        if ($appeared -isnot [System.Array]) { $appeared = @($appeared) }
        if ($appeared.Count -eq 0) {
            Write-ErrExit -Code 6 -Message ("StarCraft process '{0}' did not appear within {1}ms after starting {2}" -f $ProcessName, $StartTimeoutMs, $exePath)
        }
        $sc = $appeared[0]
        $autoStarted = $true
        Write-Host ("StarCraft process appeared PID={0}" -f $sc.Id)
    }

    if ($ManualEnter) {
        # Old optional path: press Enter once remaster main menu is up (auto-start only).
        if ($autoStarted) {
            if (-not $NoMenuPrompt) {
                Write-Host ""
                Write-Host "리마스터 메인 메뉴가 뜨면 Enter를 누르세요" -ForegroundColor Cyan
                $null = Read-Host
            }
            else {
                Write-Host "SkipMenuPrompt: continuing without Enter wait (-WaitForEnter)"
            }
        }
        else {
            Write-Host "StarCraft already running; -WaitForEnter skipped (no Enter prompt)"
        }
    }
    elseif ($NoMenuPrompt) {
        Write-Host "SkipMenuPrompt: skipping window-ready poll and AutoAttachDelaySeconds"
    }
    else {
        # Default: poll until process + MainWindowHandle, then stabilize before attach.
        $ready = Wait-ForAutoAttachReady `
            -ProcessName $ProcessName `
            -TimeoutMs $StartTimeoutMs `
            -DelaySeconds $AutoAttachDelaySec
        if ($null -eq $ready) { $ready = @() }
        if ($ready -isnot [System.Array]) { $ready = @($ready) }
        if ($ready.Count -eq 0) {
            Write-ErrExit -Code 6 -Message ("StarCraft process '{0}' did not become window-ready (MainWindowHandle -ne 0) within {1}ms" -f $ProcessName, $StartTimeoutMs)
        }
        $sc = $ready[0]
    }

    # Re-fetch in case the process was replaced after menu / window wait.
    $refresh = Get-StarCraftProcesses -ProcessName $ProcessName
    if ($null -eq $refresh) { $refresh = @() }
    if ($refresh -isnot [System.Array]) { $refresh = @($refresh) }
    if ($refresh.Count -eq 0) {
        Write-ErrExit -Code 6 -Message "StarCraft process disappeared after menu/window wait"
    }
    $sc = $refresh[0]
    return [pscustomobject]@{
        Id                 = $sc.Id
        StartTimeUtcTicks  = $sc.StartTime.ToUniversalTime().Ticks
        AutoStarted        = $autoStarted
    }
}

# --- main ---

if (-not (Test-HostSupported)) {
    Write-ErrExit -Code 1 -Message "Start-PurpleWaveRemaster requires PowerShell 7+ with ProcessStartInfo.ArgumentList. Current: $($PSVersionTable.PSVersion)"
}

$resolvedJava = Resolve-JavaPath -Configured $JavaPath
Write-Host "JavaPath: $resolvedJava"

Stop-LeftoverJava -ForceKill:$Force

$scTarget = Resolve-StarCraftTarget `
    -TestPid $TestStarCraftPid `
    -TestTicks $TestStarCraftStartTicks `
    -ProcessName $TestStarCraftProcessName `
    -GameWorkDir $GameWorkingDirectory `
    -ExeOverride $TestStarCraftExe `
    -StartTimeoutMs $StarCraftStartTimeoutMs `
    -AutoAttachDelaySec $AutoAttachDelaySeconds `
    -ManualEnter:$WaitForEnter `
    -NoMenuPrompt:$SkipMenuPrompt

Write-Host ("Using StarCraft PID={0} StartTimeUtcTicks={1}" -f $scTarget.Id, $scTarget.StartTimeUtcTicks)

if (-not $SkipAttach) {
    $bridgeDirResolved = if ($BridgeDir) {
        Resolve-BridgeDir -Configured $BridgeDir -RepoRoot $repoRoot
    }
    else {
        Resolve-BridgeDir -Configured "" -RepoRoot $repoRoot
    }

    $nativeScript = if ($TestNativeBridgeScript) {
        $TestNativeBridgeScript
    }
    else {
        Join-Path $PSScriptRoot "Run-NativeBridge.ps1"
    }
    if (-not (Test-Path -LiteralPath $nativeScript -PathType Leaf)) {
        Write-ErrExit -Code 2 -Message "Run-NativeBridge script not found: $nativeScript"
    }

    Write-Host "Attaching native bridge (attach-menu)..."
    & pwsh -NoProfile -File $nativeScript `
        -BridgeDir $bridgeDirResolved `
        -StarCraftPid $scTarget.Id `
        -AttachMode "attach-menu" `
        -TargetStartTimeTicks $scTarget.StartTimeUtcTicks `
        -EnsureBridgeIni `
        -GameWorkingDirectory $GameWorkingDirectory `
        -LogDirectory $LogDirectory
    $attachCode = $LASTEXITCODE
    if ($attachCode -ne 0) {
        Write-ErrExit -Code $attachCode -Message "Run-NativeBridge failed with exit code $attachCode"
    }
    Write-Host "Native bridge attach succeeded."
}
else {
    Write-Host "SkipAttach: not calling Run-NativeBridge.ps1"
}

$remasterScript = if ($TestRemasterScript) {
    $TestRemasterScript
}
else {
    Join-Path $PurpleWaveDir (Join-Path "scripts" "Run-Remaster.ps1")
}
if (-not (Test-Path -LiteralPath $remasterScript -PathType Leaf)) {
    Write-ErrExit -Code 2 -Message "Run-Remaster.ps1 not found: $remasterScript (check -PurpleWaveDir)"
}

if (-not (Test-Path -LiteralPath $GameWorkingDirectory -PathType Container)) {
    # Allow MOCK SkipAttach paths that never need a real SCR folder when GameWorkingDirectory
    # was only needed for auto-start; Remaster still requires it — fail clearly.
    Write-ErrExit -Code 5 -Message "GameWorkingDirectory does not exist: $GameWorkingDirectory"
}

# Rematch loop: PurpleWave Java often exits on MATCH_ENDED (broken pipe / winerr 109)
# while SCR + bridge stay up waiting for game 2. Default: restart Run-Remaster while SCR alive.
# -SingleMatch: one shot. Ctrl+C: clean stop (no further restart).
#
# CRITICAL: Run-Remaster.ps1 must block until its java.exe exits (WaitForExit) and refuse a
# duplicate jar client. Fire-and-forget Start caused run 2..N every ~RematchRestartDelayMs
# with many JVMs fighting bwapi_pipe ("모든 파이프 인스턴스가 사용 중입니다").
$script:testAliveBudget = $TestAliveAfterExits
$script:userCancel = $false
$cancelHandler = $null
try {
    $cancelHandler = [ConsoleCancelEventHandler] {
        param($sender, $e)
        $e.Cancel = $true
        $script:userCancel = $true
        [Console]::Error.WriteLine("")
        [Console]::Error.WriteLine("Ctrl+C received; stopping rematch loop (no restart)...")
    }
    [Console]::CancelKeyPress += $cancelHandler
}
catch {
    # No console (non-interactive host) — rematch loop still works; Ctrl+C may kill process.
    $cancelHandler = $null
}

$runIndex = 0
$lastCode = 0
try {
    while ($true) {
        if ($script:userCancel) {
            Write-Host "Exiting rematch loop (Ctrl+C)."
            exit 0
        }

        $runIndex++
        if ($runIndex -eq 1) {
            Write-Host "Starting PurpleWave Remaster client..."
        }
        else {
            Write-Host ("Rematch: restarting Run-Remaster (run {0})..." -f $runIndex)
        }

        # Synchronous: & waits for Run-Remaster.ps1; that script waits for java (do not background).
        & pwsh -NoProfile -File $remasterScript `
            -JavaPath $resolvedJava `
            -GameWorkingDirectory $GameWorkingDirectory `
            -ServerProcessId $scTarget.Id
        $lastCode = $LASTEXITCODE
        if ($null -eq $lastCode) { $lastCode = 0 }

        if ($script:userCancel) {
            Write-Host "Ctrl+C during/after Run-Remaster; clean exit."
            exit 0
        }

        if ($SingleMatch) {
            if ($lastCode -ne 0) {
                Write-ErrExit -Code $lastCode -Message "Run-Remaster.ps1 failed with exit code $lastCode"
            }
            Write-Host ("PurpleWave Remaster start completed (SCR PID={0}, -SingleMatch)." -f $scTarget.Id)
            exit 0
        }

        $alive = Test-StarCraftPidAlive -ProcessId $scTarget.Id
        if (-not $alive) {
            if ($lastCode -ne 0) {
                Write-ErrExit -Code $lastCode -Message ("Run-Remaster.ps1 exited {0} and StarCraft is no longer running" -f $lastCode)
            }
            Write-Host ("PurpleWave Remaster completed; StarCraft exited (SCR PID={0}, runs={1})." -f $scTarget.Id, $runIndex)
            exit 0
        }

        Write-Host ("Run-Remaster exited (code={0}); StarCraft still alive — waiting {1}ms then restarting for rematch..." -f `
            $lastCode, $RematchRestartDelayMs)
        if ($RematchRestartDelayMs -gt 0) {
            Start-Sleep -Milliseconds $RematchRestartDelayMs
        }
        if ($script:userCancel) {
            Write-Host "Ctrl+C during rematch delay; clean exit."
            exit 0
        }
    }
}
finally {
    if ($null -ne $cancelHandler) {
        try { [Console]::CancelKeyPress -= $cancelHandler } catch { }
    }
}
