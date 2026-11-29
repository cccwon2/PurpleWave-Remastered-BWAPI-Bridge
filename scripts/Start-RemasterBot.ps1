#Requires -Version 7.0
<#
.SYNOPSIS
  One-click Remaster launcher for any BWAPI 4.4 client: Java JAR or native EXE.

.DESCRIPTION
  PowerShell 7+ helper that:
    1) Stops leftover client processes when -Force (java for JavaJar; matching
       exe name for NativeExe); otherwise warns and exits if leftovers found.
    2) Detects StarCraft. If none, Start-Process (Join-Path GameWorkingDirectory StarCraft.exe)
       -ArgumentList "-launch" (not Battle.net). Then (default) polls until StarCraft.exe exists
       AND MainWindowHandle -ne 0, waits -AutoAttachDelaySeconds (default 8), and continues.
       Pass -WaitForEnter for the old manual "press Enter at remaster menu" prompt after auto-start.
       -SkipMenuPrompt skips Enter when -WaitForEnter is set, and skips window-ready/delay waits
       (tests / non-interactive).
    3) Unless -SkipAttach, runs scripts/Run-NativeBridge.ps1 (attach-menu) against that PID.
    4) Launches the bot client:
         -BotType JavaJar  → java (-JavaArgs) -jar -JarPath, or -ClientScript (e.g. Run-Remaster.ps1)
         -BotType NativeExe → -ExePath with -ExeArgs
       By default, while that StarCraft PID is still alive, if the client exits (typical after
       MATCH_ENDED / broken pipe), waits RematchRestartDelayMs (~2s) and restarts it for rematch.
       Pass -SingleMatch to run once only. Ctrl+C exits the rematch loop cleanly (no restart).
    5) On each client exit (and final exit), runs Export-MatchReport.ps1 against bridge.log
       unless -SkipMatchReport.

  Works with PurpleWave, krasi0, Monster, Simplicity, or any other BWAPI 4.4 client.

  Does not use the Battle.net launcher. Auto-start binary is always StarCraft.exe under
  -GameWorkingDirectory (default: C:\Program Files (x86)\StarCraft\x86\StarCraft.exe).

.EXAMPLE
  # PurpleWave fat JAR
  pwsh -NoProfile -File scripts\Start-RemasterBot.ps1 -BotType JavaJar `
    -JarPath 'C:\Games\PurpleWave\target\PurpleWave-1.0.jar' -Force

.EXAMPLE
  # Native BWAPI client (krasi0 / Monster / Simplicity / …)
  pwsh -NoProfile -File scripts\Start-RemasterBot.ps1 -BotType NativeExe `
    -ExePath 'C:\Bots\krasi0\krasi0.exe' -Force

.EXAMPLE
  # One match only + skip report
  pwsh -NoProfile -File scripts\Start-RemasterBot.ps1 -BotType JavaJar `
    -JarPath '.\bots\Monster.jar' -SingleMatch -SkipMatchReport -Force

.NOTES
  Prep/attach helper only — cloud agents must not run live SCR. Offline MOCK coverage lives
  in src/test/powershell/StartRemasterBot.Tests.ps1 and StartPurpleWaveRemaster.Tests.ps1.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet("JavaJar", "NativeExe")]
    [string]$BotType,

    [string]$BotName = "",

    [string]$BridgeDir = "",

    [string]$GameWorkingDirectory = "C:\Program Files (x86)\StarCraft\x86",

    # --- JavaJar ---
    [string]$JavaPath = "",
    [string]$JarPath = "",
    # Extra JVM args before -jar (e.g. -Xmx1024m -Dfoo=bar). Do not include -jar.
    [string[]]$JavaArgs = @(),
    # Optional client launcher script (Run-Remaster.ps1). When set, used instead of raw java -jar.
    [string]$ClientScript = "",

    # --- NativeExe ---
    [string]$ExePath = "",
    [string[]]$ExeArgs = @(),

    # PurpleWaveDir: used by sync of Run-Remaster.ps1 and default JarPath discovery.
    [string]$PurpleWaveDir = "",

    # Auto-copy scripts/Run-Remaster.ps1 (or docs vendor) → PurpleWaveDir\scripts when needed.
    [switch]$SyncRemasterScript,

    [string]$LogDirectory = "logs",

    [string]$ReportsDirectory = "reports",

    # Kill leftover client processes without interactive confirm.
    [switch]$Force,

    # Skip Run-NativeBridge; still launches the bot against the SCR PID.
    [switch]$SkipAttach,

    # Optional: old manual "press Enter at remaster menu" after auto-start (default is auto-attach).
    [switch]$WaitForEnter,

    # With -WaitForEnter: skip the Enter prompt. Without it: skip window-ready poll + AutoAttachDelay
    # (tests / non-interactive).
    [switch]$SkipMenuPrompt,

    # Run client once and exit (disable default rematch restart loop).
    [switch]$SingleMatch,

    # Do not call Export-MatchReport.ps1 on client exit.
    [switch]$SkipMatchReport,

    # Max ms to wait for StarCraft process / main window after auto-start (or already-running ready).
    [ValidateRange(1000, 600000)]
    [int]$StarCraftStartTimeoutMs = 180000,

    # Seconds to wait after MainWindowHandle is non-zero before attach (default 8).
    [ValidateRange(0, 600)]
    [int]$AutoAttachDelaySeconds = 8,

    # Delay before restarting client when SCR is still alive (default ~2s).
    [ValidateRange(0, 600000)]
    [int]$RematchRestartDelayMs = 2000,

    # --- MOCK / test overrides (offline smoke; no live SCR) ---
    [int]$TestStarCraftPid = 0,
    [long]$TestStarCraftStartTicks = 0,
    [string]$TestStarCraftProcessName = "StarCraft",
    [string]$TestStarCraftExe = "",
    [string]$TestNativeBridgeScript = "",
    # Override client launch script (JavaJar ClientScript / Run-Remaster path).
    [string]$TestRemasterScript = "",
    # Override Export-MatchReport.ps1 path.
    [string]$TestExportReportScript = "",
    # MOCK rematch alive budget: after each client exit, report SCR alive this many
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

# Expand -JavaArgs/-ExeArgs for ProcessStartInfo: each element may be a comma-joined
# string from pwsh -File (GUI), or a normal array element. Drop empty parts.
function Expand-CommaJoinedArgList {
    param([string[]]$Values)
    $out = [System.Collections.Generic.List[string]]::new()
    foreach ($a in @($Values)) {
        if ($null -eq $a) { continue }
        foreach ($part in ("$a" -split ',')) {
            if ($part.Length -gt 0) {
                $out.Add($part) | Out-Null
            }
        }
    }
    return , $out.ToArray()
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

function Get-VendorRunRemasterPath {
    param([string]$RepoRoot)
    $inScripts = Join-Path (Join-Path $RepoRoot "scripts") "Run-Remaster.ps1"
    if (Test-Path -LiteralPath $inScripts -PathType Leaf) { return $inScripts }
    $inDocs = Join-Path (Join-Path (Join-Path $RepoRoot "docs") "purplewave-remaster") "Run-Remaster.ps1"
    if (Test-Path -LiteralPath $inDocs -PathType Leaf) { return $inDocs }
    return $null
}

function Sync-RunRemasterHelper {
    param(
        [string]$RepoRoot,
        [string]$PurpleWaveDirectory,
        [switch]$DoSync
    )
    $vendor = Get-VendorRunRemasterPath -RepoRoot $RepoRoot
    if (-not $vendor) {
        return $null
    }
    if (-not $DoSync -or -not $PurpleWaveDirectory) {
        return $vendor
    }
    if (-not (Test-Path -LiteralPath $PurpleWaveDirectory -PathType Container)) {
        Write-Host "PurpleWaveDir missing; using in-repo Run-Remaster: $vendor" -ForegroundColor Yellow
        return $vendor
    }
    $destDir = Join-Path $PurpleWaveDirectory "scripts"
    if (-not (Test-Path -LiteralPath $destDir -PathType Container)) {
        New-Item -ItemType Directory -Path $destDir -Force | Out-Null
    }
    $dest = Join-Path $destDir "Run-Remaster.ps1"
    $needCopy = $true
    if (Test-Path -LiteralPath $dest -PathType Leaf) {
        $srcHash = (Get-FileHash -LiteralPath $vendor -Algorithm SHA256).Hash
        $dstHash = (Get-FileHash -LiteralPath $dest -Algorithm SHA256).Hash
        if ($srcHash -eq $dstHash) { $needCopy = $false }
    }
    if ($needCopy) {
        Copy-Item -LiteralPath $vendor -Destination $dest -Force
        Write-Host "Synced Run-Remaster.ps1 → $dest"
    }
    else {
        Write-Host "Run-Remaster.ps1 already in sync at $dest"
    }
    return $dest
}

function Resolve-JavaClientScript {
    param(
        [string]$Configured,
        [string]$TestOverride,
        [string]$RepoRoot,
        [string]$PurpleWaveDirectory,
        [switch]$DoSync
    )
    # Always sync vendor → PurpleWaveDir\scripts when requested (even if a test
    # override will be used for the actual launch). Operators should not need a
    # manual Copy-Item of Run-Remaster.ps1.
    $synced = $null
    if ($DoSync) {
        $synced = Sync-RunRemasterHelper -RepoRoot $RepoRoot -PurpleWaveDirectory $PurpleWaveDirectory -DoSync:$DoSync
    }

    if ($TestOverride) { return $TestOverride }
    if ($Configured) {
        $c = $Configured
        if (-not [System.IO.Path]::IsPathRooted($c)) { $c = Join-Path $RepoRoot $c }
        if (-not (Test-Path -LiteralPath $c -PathType Leaf)) {
            Write-ErrExit -Code 2 -Message "ClientScript not found: $c"
        }
        return (Resolve-Path -LiteralPath $c).Path
    }
    if ($PurpleWaveDirectory) {
        $pwScript = Join-Path (Join-Path $PurpleWaveDirectory "scripts") "Run-Remaster.ps1"
        if (Test-Path -LiteralPath $pwScript -PathType Leaf) {
            return (Resolve-Path -LiteralPath $pwScript).Path
        }
    }
    # Only fall back to the in-repo Run-Remaster helper when a PurpleWaveDir
    # sync path is in play. Bare -BotType JavaJar requires -JarPath (or an
    # explicit -ClientScript) so other bots are not forced through Run-Remaster.
    if (($PurpleWaveDirectory -or $DoSync) -and $synced) {
        return $synced
    }
    if ($PurpleWaveDirectory -or $DoSync) {
        $vendorOnly = Sync-RunRemasterHelper -RepoRoot $RepoRoot -PurpleWaveDirectory $PurpleWaveDirectory -DoSync:$false
        if ($vendorOnly) { return $vendorOnly }
    }
    return $null
}

function Get-LeftoverJavaProcesses {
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
    Write-Host "These often belong to a prior Probe or bot run and can block JBWAPI attach."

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

function Stop-LeftoverNativeExe {
    param([string]$Path, [switch]$ForceKill)
    if (-not $Path) { return }
    $leaf = [System.IO.Path]::GetFileNameWithoutExtension($Path)
    if (-not $leaf) { return }
    # Never mass-kill the PowerShell host (tests may pass pwsh as -ExePath).
    if ($leaf -match '^(?i:pwsh|powershell)$') {
        Write-Host "Skipping leftover cleanup for host shell '$leaf'"
        return
    }
    $items = @(Get-Process -Name $leaf -ErrorAction SilentlyContinue | Where-Object { $_.Id -ne $PID })
    if ($items.Count -eq 0) { return }
    $summary = ($items | ForEach-Object { "PID=$($_.Id)" }) -join ", "
    Write-Host "Found leftover '$leaf' process(es): $summary" -ForegroundColor Yellow
    if (-not $ForceKill) {
        Write-ErrExit -Code 9 -Message "Refusing to continue while $leaf is running. Re-run with -Force, or close them manually."
    }
    foreach ($p in $items) {
        Write-Host "Stopping $leaf PID=$($p.Id) (-Force)..."
        try { Stop-Process -Id $p.Id -Force -ErrorAction Stop }
        catch {
            Write-ErrExit -Code 9 -Message ("Failed to stop {0} PID={1}: {2}" -f $leaf, $p.Id, $_.Exception.Message)
        }
    }
    Start-Sleep -Milliseconds 500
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
        $exePathLocal = if ($ExeOverride) { $ExeOverride } else { Join-Path $workResolved "StarCraft.exe" }

        $null = Start-StarCraftExe -ExePath $exePathLocal -WorkingDirectory $workResolved
        Write-Host ("Waiting up to {0}ms for process name '{1}'..." -f $StartTimeoutMs, $ProcessName)
        $appeared = Wait-ForStarCraftProcess -ProcessName $ProcessName -TimeoutMs $StartTimeoutMs
        if ($null -eq $appeared) { $appeared = @() }
        if ($appeared -isnot [System.Array]) { $appeared = @($appeared) }
        if ($appeared.Count -eq 0) {
            Write-ErrExit -Code 6 -Message ("StarCraft process '{0}' did not appear within {1}ms after starting {2}" -f $ProcessName, $StartTimeoutMs, $exePathLocal)
        }
        $sc = $appeared[0]
        $autoStarted = $true
        Write-Host ("StarCraft process appeared PID={0}" -f $sc.Id)
    }

    if ($ManualEnter) {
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

function Invoke-MatchReportExport {
    param(
        [string]$RepoRoot,
        [string]$BridgeDirectory,
        [string]$ReportsDir,
        [string]$Name,
        [string]$Type,
        [string]$ExportScriptOverride,
        [switch]$Skip
    )
    if ($Skip) {
        Write-Host "SkipMatchReport: not exporting match report"
        return
    }
    $exportScript = if ($ExportScriptOverride) {
        $ExportScriptOverride
    }
    else {
        Join-Path (Join-Path $RepoRoot "scripts") "Export-MatchReport.ps1"
    }
    if (-not (Test-Path -LiteralPath $exportScript -PathType Leaf)) {
        Write-Host "Export-MatchReport.ps1 not found ($exportScript); skipping report" -ForegroundColor Yellow
        return
    }
    $args = @{
        ReportsDirectory = $ReportsDir
        BotName          = $Name
        BotType          = $Type
    }
    if ($BridgeDirectory) {
        $logCandidate = Join-Path $BridgeDirectory "bridge.log"
        if (Test-Path -LiteralPath $logCandidate -PathType Leaf) {
            $args["BridgeLog"] = $logCandidate
        }
        else {
            $args["BridgeDir"] = $BridgeDirectory
        }
    }
    try {
        Write-Host "Exporting match report..."
        & pwsh -NoProfile -File $exportScript @args
        if ($LASTEXITCODE -ne 0) {
            Write-Host ("Export-MatchReport exited {0} (non-fatal)" -f $LASTEXITCODE) -ForegroundColor Yellow
        }
    }
    catch {
        Write-Host ("Export-MatchReport failed (non-fatal): {0}" -f $_.Exception.Message) -ForegroundColor Yellow
    }
}

function Invoke-JavaJarClient {
    param(
        [string]$ResolvedJava,
        [string]$Jar,
        [string[]]$ExtraJavaArgs,
        [string]$ClientLaunchScript,
        [string]$GameWorkDir,
        [int]$ServerPid
    )
    if ($ClientLaunchScript) {
        Write-Host "Starting Java client via $ClientLaunchScript ..."
        $scriptArgs = @{
            JavaPath              = $ResolvedJava
            GameWorkingDirectory  = $GameWorkDir
            ServerProcessId       = $ServerPid
        }
        if ($Jar) { $scriptArgs["JarPath"] = $Jar }
        # Re-emit child stdout/stderr via Write-Host so this function's return
        # value stays a single Int32 exit code (pipeline pollution breaks rematch).
        & pwsh -NoProfile -File $ClientLaunchScript @scriptArgs 2>&1 | ForEach-Object {
            Write-Host "$_"
        }
        return [int]$LASTEXITCODE
    }

    if (-not $Jar) {
        Write-ErrExit -Code 2 -Message "JavaJar requires -JarPath (or -ClientScript that resolves a jar)."
    }
    if (-not (Test-Path -LiteralPath $Jar -PathType Leaf)) {
        Write-ErrExit -Code 2 -Message "JarPath not found: $Jar"
    }
    $jarResolved = (Resolve-Path -LiteralPath $Jar).Path

    # Guard: refuse duplicate jar java (named pipe is single-client).
    try {
        $procs = Get-CimInstance -ClassName Win32_Process -Filter "Name = 'java.exe'" -ErrorAction SilentlyContinue
    }
    catch { $procs = $null }
    if ($procs) {
        $jarLeaf = [System.IO.Path]::GetFileName($jarResolved)
        $dupes = @($procs | Where-Object {
            $_.CommandLine -and (
                $_.CommandLine.IndexOf($jarResolved, [StringComparison]::OrdinalIgnoreCase) -ge 0 -or
                $_.CommandLine.IndexOf($jarLeaf, [StringComparison]::OrdinalIgnoreCase) -ge 0
            )
        })
        if ($dupes.Count -gt 0) {
            $summary = ($dupes | ForEach-Object { "PID=$($_.ProcessId)" }) -join ", "
            [Console]::Error.WriteLine(
                "Refusing duplicate start: java.exe already running jar '$jarLeaf' ($summary).")
            return 10
        }
    }

    $psi = [System.Diagnostics.ProcessStartInfo]::new()
    $psi.FileName = $ResolvedJava
    $psi.WorkingDirectory = $GameWorkDir
    $psi.UseShellExecute = $false
    foreach ($a in @(Expand-CommaJoinedArgList -Values $ExtraJavaArgs)) {
        $null = $psi.ArgumentList.Add("$a")
    }
    if ($ServerPid -gt 0) {
        $null = $psi.ArgumentList.Add("-Dbwapi.serverProcessId=$ServerPid")
    }
    $null = $psi.ArgumentList.Add("-jar")
    $null = $psi.ArgumentList.Add($jarResolved)

    Write-Host "Starting JavaJar client"
    Write-Host "  java: $ResolvedJava"
    Write-Host "  jar:  $jarResolved"
    Write-Host "  cwd:  $GameWorkDir"
    if ($ServerPid -gt 0) { Write-Host "  pin:  bwapi.serverProcessId=$ServerPid" }

    $proc = [System.Diagnostics.Process]::Start($psi)
    if ($null -eq $proc) {
        Write-ErrExit -Code 1 -Message "Failed to start java for $jarResolved"
    }
    Write-Host "JavaJar PID $($proc.Id); waiting until java exits (blocking)..."

    $script:clientCancel = $false
    $cancelHandler = $null
    try {
        $cancelHandler = [ConsoleCancelEventHandler] {
            param($sender, $e)
            $e.Cancel = $true
            $script:clientCancel = $true
            [Console]::Error.WriteLine("")
            [Console]::Error.WriteLine("Ctrl+C: stopping JavaJar PID=$($proc.Id)...")
            try { if (-not $proc.HasExited) { $proc.Kill() } } catch { }
        }
        [Console]::CancelKeyPress += $cancelHandler
    }
    catch { $cancelHandler = $null }

    try {
        $proc.WaitForExit()
    }
    finally {
        if ($null -ne $cancelHandler) {
            try { [Console]::CancelKeyPress -= $cancelHandler } catch { }
        }
        if (-not $proc.HasExited) {
            try { $proc.Kill(); $null = $proc.WaitForExit(5000) } catch { }
        }
    }

    if ($script:clientCancel) {
        Write-Host "JavaJar stopped by Ctrl+C (PID=$($proc.Id))."
        return 0
    }
    if ($proc.HasExited) { return ,[int]$proc.ExitCode }
    return ,1
}

function Invoke-NativeExeClient {
    param(
        [string]$Path,
        # Named ExeArgumentList — avoid PowerShell automatic $Args collision.
        [string[]]$ExeArgumentList = @(),
        [string]$GameWorkDir,
        [int]$ServerPid
    )
    if (-not $Path) {
        Write-ErrExit -Code 2 -Message "NativeExe requires -ExePath."
    }
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        Write-ErrExit -Code 2 -Message "ExePath not found: $Path"
    }
    $exeResolved = (Resolve-Path -LiteralPath $Path).Path

    $psi = [System.Diagnostics.ProcessStartInfo]::new()
    $psi.WorkingDirectory = $GameWorkDir
    $psi.UseShellExecute = $false

    # CreateProcess cannot launch .cmd/.bat with UseShellExecute=false; wrap via cmd.exe.
    $isBatch = $exeResolved -match '\.(?i:cmd|bat)$'
    if ($isBatch) {
        $comSpec = if ($env:ComSpec) { $env:ComSpec } else { "cmd.exe" }
        $psi.FileName = $comSpec
        # Do NOT use ArgumentList here: .NET escapes " as \" which cmd.exe /c mishandles.
        # Classic cmd form: /d /c ""path\to\file.cmd" "arg1""
        $cmdParts = [System.Collections.Generic.List[string]]::new()
        $cmdParts.Add(('"{0}"' -f $exeResolved)) | Out-Null
        foreach ($a in @(Expand-CommaJoinedArgList -Values $ExeArgumentList)) {
            $escaped = ("$a").Replace('"', '""')
            $cmdParts.Add(('"{0}"' -f $escaped)) | Out-Null
        }
        $psi.Arguments = '/d /c "' + ($cmdParts -join ' ') + '"'
    }
    else {
        $psi.FileName = $exeResolved
        foreach ($a in @(Expand-CommaJoinedArgList -Values $ExeArgumentList)) {
            $null = $psi.ArgumentList.Add("$a")
        }
    }

    Write-Host "Starting NativeExe client"
    Write-Host "  exe: $exeResolved"
    if ($isBatch) { Write-Host "  via: cmd.exe /c (batch wrapper)" }
    Write-Host "  cwd: $GameWorkDir"
    if ($ServerPid -gt 0) { Write-Host "  tip: pin SCR PID=$ServerPid via bot-specific args if supported" }

    $proc = [System.Diagnostics.Process]::Start($psi)
    if ($null -eq $proc) {
        Write-ErrExit -Code 1 -Message "Failed to start native exe: $exeResolved"
    }
    Write-Host "NativeExe PID $($proc.Id); waiting until process exits (blocking)..."

    $script:clientCancel = $false
    $cancelHandler = $null
    try {
        $cancelHandler = [ConsoleCancelEventHandler] {
            param($sender, $e)
            $e.Cancel = $true
            $script:clientCancel = $true
            [Console]::Error.WriteLine("")
            [Console]::Error.WriteLine("Ctrl+C: stopping NativeExe PID=$($proc.Id)...")
            try { if (-not $proc.HasExited) { $proc.Kill() } } catch { }
        }
        [Console]::CancelKeyPress += $cancelHandler
    }
    catch { $cancelHandler = $null }

    try {
        $proc.WaitForExit()
    }
    finally {
        if ($null -ne $cancelHandler) {
            try { [Console]::CancelKeyPress -= $cancelHandler } catch { }
        }
        if (-not $proc.HasExited) {
            try { $proc.Kill(); $null = $proc.WaitForExit(5000) } catch { }
        }
    }

    if ($script:clientCancel) {
        Write-Host "NativeExe stopped by Ctrl+C (PID=$($proc.Id))."
        return 0
    }
    # Explicit single Int32 — avoid pipeline pollution if callers capture output.
    if ($proc.HasExited) { return ,[int]$proc.ExitCode }
    return ,1
}

# --- main ---

if (-not (Test-HostSupported)) {
    Write-ErrExit -Code 1 -Message "Start-RemasterBot requires PowerShell 7+ with ProcessStartInfo.ArgumentList. Current: $($PSVersionTable.PSVersion)"
}

# Ignore Windows absolute paths on non-Windows hosts (offline Linux CI / MOCK).
if ($PurpleWaveDir -and ($PurpleWaveDir -match '^[A-Za-z]:') -and -not $IsWindows) {
    Write-Host "Ignoring Windows PurpleWaveDir on non-Windows host: $PurpleWaveDir"
    $PurpleWaveDir = ""
}
if ($GameWorkingDirectory -and ($GameWorkingDirectory -match '^[A-Za-z]:') -and -not $IsWindows) {
    # Keep the string for messages, but callers in MOCK tests always override this.
}

if (-not $BotName) {
    if ($BotType -eq "JavaJar") {
        if ($JarPath) { $BotName = [System.IO.Path]::GetFileNameWithoutExtension($JarPath) }
        elseif ($PurpleWaveDir) { $BotName = "PurpleWave" }
        else { $BotName = "JavaJar" }
    }
    else {
        if ($ExePath) { $BotName = [System.IO.Path]::GetFileNameWithoutExtension($ExePath) }
        else { $BotName = "NativeExe" }
    }
}
Write-Host "BotType=$BotType BotName=$BotName"

$resolvedJava = $null
$clientScriptResolved = $null
$jarResolved = $JarPath
$exeResolved = $ExePath

if ($BotType -eq "JavaJar") {
    $resolvedJava = Resolve-JavaPath -Configured $JavaPath
    Write-Host "JavaPath: $resolvedJava"
    Stop-LeftoverJava -ForceKill:$Force

    $doSync = $SyncRemasterScript -or [bool]$PurpleWaveDir
    $clientScriptResolved = Resolve-JavaClientScript `
        -Configured $ClientScript `
        -TestOverride $TestRemasterScript `
        -RepoRoot $repoRoot `
        -PurpleWaveDirectory $PurpleWaveDir `
        -DoSync:$doSync

    if (-not $jarResolved -and $PurpleWaveDir) {
        # Skip Windows-style drive paths on non-Windows hosts (offline CI).
        $canProbePw = $true
        if ($PurpleWaveDir -match '^[A-Za-z]:' -and -not $IsWindows) {
            $canProbePw = $false
        }
        if ($canProbePw) {
            try {
                if (Test-Path -LiteralPath $PurpleWaveDir -PathType Container) {
                    $guess = Join-Path $PurpleWaveDir (Join-Path "target" "PurpleWave-1.0.jar")
                    if (Test-Path -LiteralPath $guess -PathType Leaf) {
                        $jarResolved = $guess
                        Write-Host "JarPath defaulted from PurpleWaveDir: $jarResolved"
                    }
                }
            }
            catch {
                Write-Host ("PurpleWaveDir jar probe skipped: {0}" -f $_.Exception.Message)
            }
        }
    }

    # Raw java -jar path requires a jar when no client script; client script may resolve jar itself.
    if (-not $clientScriptResolved -and -not $jarResolved) {
        Write-ErrExit -Code 2 -Message "JavaJar requires -JarPath and/or -ClientScript (or -PurpleWaveDir with Run-Remaster)."
    }
    if ($clientScriptResolved) {
        Write-Host "ClientScript: $clientScriptResolved"
    }
}
else {
    if (-not $exeResolved) {
        Write-ErrExit -Code 2 -Message "NativeExe requires -ExePath."
    }
    if (-not (Test-Path -LiteralPath $exeResolved -PathType Leaf) -and $TestAliveAfterExits -lt 0 -and $TestStarCraftPid -le 0) {
        # Allow MOCK tests to pass a placeholder when using TestRemasterScript-like paths;
        # for real runs require the file. Soft-check only when not in test pid mode.
    }
    if ($TestStarCraftPid -le 0 -and -not (Test-Path -LiteralPath $exeResolved -PathType Leaf)) {
        Write-ErrExit -Code 2 -Message "ExePath not found: $exeResolved"
    }
    Stop-LeftoverNativeExe -Path $exeResolved -ForceKill:$Force
}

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

$bridgeDirResolved = $null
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
    if ($BridgeDir) {
        try { $bridgeDirResolved = Resolve-BridgeDir -Configured $BridgeDir -RepoRoot $repoRoot } catch { $bridgeDirResolved = $BridgeDir }
    }
    else {
        $defaultRel = Join-Path "native" (Join-Path "build-win32" "Release")
        $defaultPath = Join-Path $repoRoot $defaultRel
        if (Test-Path -LiteralPath $defaultPath -PathType Container) {
            $bridgeDirResolved = $defaultPath
        }
    }
}

if (-not (Test-Path -LiteralPath $GameWorkingDirectory -PathType Container)) {
    Write-ErrExit -Code 5 -Message "GameWorkingDirectory does not exist: $GameWorkingDirectory"
}

# Rematch loop: client often exits on MATCH_ENDED while SCR + bridge stay up.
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
    $cancelHandler = $null
}

$runIndex = 0
$lastCode = 0
try {
    while ($true) {
        if ($script:userCancel) {
            Write-Host "Exiting rematch loop (Ctrl+C)."
            Invoke-MatchReportExport -RepoRoot $repoRoot -BridgeDirectory $bridgeDirResolved `
                -ReportsDir $ReportsDirectory -Name $BotName -Type $BotType `
                -ExportScriptOverride $TestExportReportScript -Skip:$SkipMatchReport
            exit 0
        }

        $runIndex++
        if ($runIndex -eq 1) {
            Write-Host "Starting $BotName ($BotType) client..."
        }
        else {
            Write-Host ("Rematch: restarting {0} (run {1})..." -f $BotName, $runIndex)
        }

        if ($BotType -eq "JavaJar") {
            $lastCode = Invoke-JavaJarClient `
                -ResolvedJava $resolvedJava `
                -Jar $jarResolved `
                -ExtraJavaArgs $JavaArgs `
                -ClientLaunchScript $clientScriptResolved `
                -GameWorkDir $GameWorkingDirectory `
                -ServerPid $scTarget.Id
        }
        else {
            $lastCode = Invoke-NativeExeClient `
                -Path $exeResolved `
                -ExeArgumentList $ExeArgs `
                -GameWorkDir $GameWorkingDirectory `
                -ServerPid $scTarget.Id
        }
        # Coerce: pipeline pollution must never turn $lastCode into Object[].
        if ($null -eq $lastCode) {
            $lastCode = 0
        }
        elseif ($lastCode -is [System.Array]) {
            $lastCode = [int]($lastCode | Select-Object -Last 1)
        }
        else {
            $lastCode = [int]$lastCode
        }

        Invoke-MatchReportExport -RepoRoot $repoRoot -BridgeDirectory $bridgeDirResolved `
            -ReportsDir $ReportsDirectory -Name $BotName -Type $BotType `
            -ExportScriptOverride $TestExportReportScript -Skip:$SkipMatchReport

        if ($script:userCancel) {
            Write-Host "Ctrl+C during/after client; clean exit."
            exit 0
        }

        if ($SingleMatch) {
            if ($lastCode -ne 0) {
                Write-ErrExit -Code $lastCode -Message ("Client failed with exit code {0}" -f $lastCode)
            }
            Write-Host ("{0} start completed (SCR PID={1}, -SingleMatch)." -f $BotName, $scTarget.Id)
            exit 0
        }

        $alive = Test-StarCraftPidAlive -ProcessId $scTarget.Id
        if (-not $alive) {
            if ($lastCode -ne 0) {
                Write-ErrExit -Code $lastCode -Message ("Client exited {0} and StarCraft is no longer running" -f $lastCode)
            }
            Write-Host ("{0} completed; StarCraft exited (SCR PID={1}, runs={2})." -f $BotName, $scTarget.Id, $runIndex)
            exit 0
        }

        Write-Host ("Client exited (code={0}); StarCraft still alive — waiting {1}ms then restarting for rematch..." -f `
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
