#Requires -Version 7.0
<#
.SYNOPSIS
  Launch a named BWAPI Remaster bot preset via scripts/Start-RemasterBot.ps1.

.DESCRIPTION
  Reads tools/bot-presets/presets.json, prepares bwapi-data dirs under the SCR
  working directory, then calls the generic Remaster launcher.

  Modes:
    -List       Print preset id / name / race / botType / defaultPath
    -Validate   Resolve preset + BotPath, ensure requiredDirs exist (mkdir),
                check Start-RemasterBot.ps1 presence; do not launch
    -DryRun / -WhatIf
                Print the Start-RemasterBot invocation only (no launch, no mkdir
                unless combined with -Validate)

  Depends on scripts/Start-RemasterBot.ps1 from PR #24 (generic Remaster bot
  launcher). That script may not be on main yet — DryRun / Validate / offline
  tests still work; live launch needs the launcher present (or -TestStartBotScript).

.EXAMPLE
  pwsh -NoProfile -File tools\bot-presets\Run-Preset.ps1 -List

.EXAMPLE
  pwsh -NoProfile -File tools\bot-presets\Run-Preset.ps1 -Bot purplewave -DryRun

.EXAMPLE
  pwsh -NoProfile -File tools\bot-presets\Run-Preset.ps1 -Bot krasi0 `
    -BotPath 'D:\Bots\krasi0\krasi0.exe' -SingleMatch -Force

.NOTES
  Scope: tools/bot-presets only. Prep helper — cloud agents must not run live SCR.
#>
[CmdletBinding()]
param(
    [switch]$List,

    [string]$Bot = "",

    [string]$BotPath = "",

    [string]$GameWorkingDirectory = "C:\Program Files (x86)\StarCraft\x86",

    [switch]$SingleMatch,

    # Print planned Start-RemasterBot invocation only (no mkdir / no launch).
    # -WhatIf is an alias for operators familiar with PowerShell common parameters.
    [Alias("WhatIf")]
    [switch]$DryRun,

    [switch]$Validate,

    # Forwarded to Start-RemasterBot when launching.
    [string]$BridgeDir = "",
    [string]$JavaPath = "",
    [string]$PurpleWaveDir = "",
    [string]$LogDirectory = "logs",
    [string]$ReportsDirectory = "reports",
    [switch]$Force,
    [switch]$SkipAttach,
    [switch]$SkipMatchReport,
    [switch]$SyncRemasterScript,
    [switch]$SkipMenuPrompt,

    # Override presets.json path (tests).
    [string]$PresetsPath = "",

    # Override Start-RemasterBot.ps1 (tests / stub when PR #24 not merged).
    [string]$TestStartBotScript = "",

    # Repo root override (tests). Default: parent of tools/.
    [string]$RepoRoot = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function Write-ErrExit {
    param([int]$Code, [string]$Message)
    [Console]::Error.WriteLine($Message)
    exit $Code
}

function Resolve-RepoRoot {
    param([string]$Configured, [string]$ScriptRoot)
    if ($Configured) {
        if (-not (Test-Path -LiteralPath $Configured -PathType Container)) {
            Write-ErrExit -Code 1 -Message "RepoRoot not found: $Configured"
        }
        return (Resolve-Path -LiteralPath $Configured).Path
    }
    # tools/bot-presets → repo root is two levels up
    $candidate = Split-Path -Parent (Split-Path -Parent $ScriptRoot)
    if (-not (Test-Path -LiteralPath $candidate -PathType Container)) {
        Write-ErrExit -Code 1 -Message "Could not resolve repo root from $ScriptRoot"
    }
    return (Resolve-Path -LiteralPath $candidate).Path
}

function Resolve-PresetsFile {
    param([string]$Configured, [string]$ScriptRoot)
    if ($Configured) {
        if (-not (Test-Path -LiteralPath $Configured -PathType Leaf)) {
            Write-ErrExit -Code 1 -Message "PresetsPath not found: $Configured"
        }
        return (Resolve-Path -LiteralPath $Configured).Path
    }
    $default = Join-Path $ScriptRoot "presets.json"
    if (-not (Test-Path -LiteralPath $default -PathType Leaf)) {
        Write-ErrExit -Code 1 -Message "presets.json not found at $default"
    }
    return (Resolve-Path -LiteralPath $default).Path
}

function Get-PresetTable {
    param([string]$JsonPath)
    $raw = Get-Content -LiteralPath $JsonPath -Raw -Encoding utf8
    $doc = $raw | ConvertFrom-Json
    if ($null -eq $doc.presets) {
        Write-ErrExit -Code 1 -Message "presets.json missing top-level 'presets' object: $JsonPath"
    }
    # ConvertFrom-Json → PSCustomObject; enumerate NoteProperty for stable keys.
    $map = [ordered]@{}
    foreach ($prop in $doc.presets.PSObject.Properties) {
        $map[$prop.Name] = $prop.Value
    }
    if ($map.Count -eq 0) {
        Write-ErrExit -Code 1 -Message "presets.json has no presets: $JsonPath"
    }
    return $map
}

function Get-StringList {
    param($Value)
    if ($null -eq $Value) { return @() }
    if ($Value -is [string]) {
        if ([string]::IsNullOrWhiteSpace($Value)) { return @() }
        return @($Value)
    }
    $out = [System.Collections.Generic.List[string]]::new()
    foreach ($item in @($Value)) {
        if ($null -eq $item) { continue }
        $s = [string]$item
        if (-not [string]::IsNullOrWhiteSpace($s)) { $out.Add($s) | Out-Null }
    }
    return @($out)
}

function Show-PresetList {
    param($PresetMap)
    $rows = foreach ($key in $PresetMap.Keys) {
        $p = $PresetMap[$key]
        [pscustomobject]@{
            Id          = $key
            Name        = [string]$p.name
            Race        = [string]$p.race
            BotType     = [string]$p.botType
            DefaultPath = [string]$p.defaultPath
        }
    }
    $rows | Format-Table -AutoSize | Out-String | Write-Host
    Write-Host ("{0} preset(s). Use -Bot <Id> to launch / -Validate / -DryRun." -f $PresetMap.Count)
}

function Resolve-StartBotScript {
    param([string]$Override, [string]$RepoRootPath)
    if ($Override) {
        if (-not (Test-Path -LiteralPath $Override -PathType Leaf)) {
            Write-ErrExit -Code 1 -Message "TestStartBotScript not found: $Override"
        }
        return (Resolve-Path -LiteralPath $Override).Path
    }
    $path = Join-Path $RepoRootPath "scripts/Start-RemasterBot.ps1"
    return $path
}

function Ensure-RequiredDirs {
    param(
        [string]$GameDir,
        [string[]]$RelDirs,
        [switch]$Create
    )
    $created = [System.Collections.Generic.List[string]]::new()
    $missing = [System.Collections.Generic.List[string]]::new()
    foreach ($rel in $RelDirs) {
        $full = Join-Path $GameDir $rel
        if (Test-Path -LiteralPath $full -PathType Container) {
            continue
        }
        if ($Create) {
            New-Item -ItemType Directory -Path $full -Force | Out-Null
            $created.Add($full) | Out-Null
        }
        else {
            $missing.Add($full) | Out-Null
        }
    }
    return [pscustomobject]@{
        Created = @($created)
        Missing = @($missing)
    }
}

function Build-StartBotArgs {
    param(
        [string]$BotType,
        [string]$BotName,
        [string]$ResolvedBotPath,
        [string[]]$JavaArgs,
        [string[]]$ExeArgs,
        [string]$GameDir,
        [string]$BridgeDirPath,
        [string]$JavaExe,
        [string]$PurpleDir,
        [string]$LogDir,
        [string]$ReportsDir,
        [bool]$DoSingleMatch,
        [bool]$DoForce,
        [bool]$DoSkipAttach,
        [bool]$DoSkipMatchReport,
        [bool]$DoSyncRemaster,
        [bool]$DoSkipMenuPrompt
    )

    $argv = [System.Collections.Generic.List[string]]::new()
    $argv.Add("-BotType") | Out-Null
    $argv.Add($BotType) | Out-Null
    $argv.Add("-BotName") | Out-Null
    $argv.Add($BotName) | Out-Null
    $argv.Add("-GameWorkingDirectory") | Out-Null
    $argv.Add($GameDir) | Out-Null

    if ($BotType -eq "JavaJar") {
        $argv.Add("-JarPath") | Out-Null
        $argv.Add($ResolvedBotPath) | Out-Null
        foreach ($a in $JavaArgs) {
            $argv.Add("-JavaArgs") | Out-Null
            $argv.Add($a) | Out-Null
        }
        if ($JavaExe) {
            $argv.Add("-JavaPath") | Out-Null
            $argv.Add($JavaExe) | Out-Null
        }
        if ($PurpleDir) {
            $argv.Add("-PurpleWaveDir") | Out-Null
            $argv.Add($PurpleDir) | Out-Null
        }
        if ($DoSyncRemaster) {
            $argv.Add("-SyncRemasterScript") | Out-Null
        }
    }
    elseif ($BotType -eq "NativeExe") {
        $argv.Add("-ExePath") | Out-Null
        $argv.Add($ResolvedBotPath) | Out-Null
        foreach ($a in $ExeArgs) {
            $argv.Add("-ExeArgs") | Out-Null
            $argv.Add($a) | Out-Null
        }
    }
    else {
        Write-ErrExit -Code 1 -Message "Unsupported botType '$BotType' (expected JavaJar or NativeExe)."
    }

    if ($BridgeDirPath) {
        $argv.Add("-BridgeDir") | Out-Null
        $argv.Add($BridgeDirPath) | Out-Null
    }
    if ($LogDir) {
        $argv.Add("-LogDirectory") | Out-Null
        $argv.Add($LogDir) | Out-Null
    }
    if ($ReportsDir) {
        $argv.Add("-ReportsDirectory") | Out-Null
        $argv.Add($ReportsDir) | Out-Null
    }
    if ($DoSingleMatch) { $argv.Add("-SingleMatch") | Out-Null }
    if ($DoForce) { $argv.Add("-Force") | Out-Null }
    if ($DoSkipAttach) { $argv.Add("-SkipAttach") | Out-Null }
    if ($DoSkipMatchReport) { $argv.Add("-SkipMatchReport") | Out-Null }
    if ($DoSkipMenuPrompt) { $argv.Add("-SkipMenuPrompt") | Out-Null }

    return @($argv)
}

function Format-ArgForDisplay {
    param([string]$Arg)
    if ($Arg -match '[\s"]') {
        return ('"{0}"' -f ($Arg -replace '"', '\"'))
    }
    return $Arg
}

# --- main ---

$scriptRoot = $PSScriptRoot
$resolvedRepo = Resolve-RepoRoot -Configured $RepoRoot -ScriptRoot $scriptRoot
$presetsFile = Resolve-PresetsFile -Configured $PresetsPath -ScriptRoot $scriptRoot
$presetMap = Get-PresetTable -JsonPath $presetsFile

if ($List) {
    Show-PresetList -PresetMap $presetMap
    exit 0
}

if (-not $Bot) {
    Write-ErrExit -Code 1 -Message "Specify -Bot <presetId> (or -List). Known: $($presetMap.Keys -join ', ')"
}

$botKey = $Bot.Trim().ToLowerInvariant()
# Allow case-insensitive lookup against original keys.
$matchedKey = $null
foreach ($k in $presetMap.Keys) {
    if ($k.ToLowerInvariant() -eq $botKey) {
        $matchedKey = $k
        break
    }
}
if (-not $matchedKey) {
    Write-ErrExit -Code 1 -Message "Unknown preset '$Bot'. Known: $($presetMap.Keys -join ', ')"
}

$preset = $presetMap[$matchedKey]
$botType = [string]$preset.botType
$botName = [string]$preset.name
$race = [string]$preset.race
$defaultPath = [string]$preset.defaultPath
$javaArgs = Get-StringList $preset.javaArgs
$exeArgs = Get-StringList $preset.exeArgs
$requiredDirs = Get-StringList $preset.requiredDirs
$notes = [string]$preset.notes
$downloadHint = [string]$preset.downloadHint

if ($botType -notin @("JavaJar", "NativeExe")) {
    Write-ErrExit -Code 1 -Message "Preset '$matchedKey' has invalid botType '$botType' (JavaJar|NativeExe)."
}

$resolvedBotPath = if ($BotPath) { $BotPath } else { $defaultPath }
$startBotScript = Resolve-StartBotScript -Override $TestStartBotScript -RepoRootPath $resolvedRepo
$isDry = [bool]$DryRun

Write-Host "Preset: $matchedKey ($botName / $race / $botType)"
Write-Host "  BotPath: $resolvedBotPath"
Write-Host "  GameWorkingDirectory: $GameWorkingDirectory"
if ($notes) { Write-Host "  Notes: $notes" }
if ($downloadHint) { Write-Host "  Download: $downloadHint" }

$startExists = Test-Path -LiteralPath $startBotScript -PathType Leaf
if (-not $startExists) {
    Write-Host "  Start-RemasterBot: MISSING at $startBotScript" -ForegroundColor Yellow
    Write-Host "  (Expected from PR #24 — use -DryRun / -Validate offline, or -TestStartBotScript.)" -ForegroundColor Yellow
}
else {
    Write-Host "  Start-RemasterBot: $startBotScript"
}

$pathExists = Test-Path -LiteralPath $resolvedBotPath -PathType Leaf

# DryRun / WhatIf: print only — no mkdir, no launch.
if ($isDry -and -not $Validate) {
    $argvPreview = Build-StartBotArgs `
        -BotType $botType -BotName $botName -ResolvedBotPath $resolvedBotPath `
        -JavaArgs $javaArgs -ExeArgs $exeArgs -GameDir $GameWorkingDirectory `
        -BridgeDirPath $BridgeDir -JavaExe $JavaPath -PurpleDir $PurpleWaveDir `
        -LogDir $LogDirectory -ReportsDir $ReportsDirectory `
        -DoSingleMatch:([bool]$SingleMatch) -DoForce:([bool]$Force) `
        -DoSkipAttach:([bool]$SkipAttach) -DoSkipMatchReport:([bool]$SkipMatchReport) `
        -DoSyncRemaster:([bool]$SyncRemasterScript) -DoSkipMenuPrompt:([bool]$SkipMenuPrompt)
    $display = ($argvPreview | ForEach-Object { Format-ArgForDisplay $_ }) -join " "
    Write-Host ("DryRun: would prepare dirs under {0}: {1}" -f $GameWorkingDirectory, ($requiredDirs -join ", "))
    Write-Host ("DryRun: pwsh -NoProfile -File {0} {1}" -f (Format-ArgForDisplay $startBotScript), $display)
    exit 0
}

# Validate: mkdir requiredDirs, check BotPath / launcher presence, exit (optionally print DryRun).
if ($Validate) {
    $dirResult = Ensure-RequiredDirs -GameDir $GameWorkingDirectory -RelDirs $requiredDirs -Create
    foreach ($c in $dirResult.Created) {
        Write-Host "  Created: $c"
    }
    foreach ($rel in $requiredDirs) {
        $full = Join-Path $GameWorkingDirectory $rel
        if (Test-Path -LiteralPath $full -PathType Container) {
            Write-Host "  OK dir: $full"
        }
        else {
            Write-ErrExit -Code 2 -Message "requiredDirs failed for $full"
        }
    }
    if (-not $pathExists) {
        Write-Host "  WARN BotPath not found (install bot first): $resolvedBotPath" -ForegroundColor Yellow
        if ($downloadHint) { Write-Host "  Hint: $downloadHint" -ForegroundColor Yellow }
    }
    else {
        Write-Host "  OK BotPath: $resolvedBotPath"
    }
    if (-not $startExists -and -not $TestStartBotScript) {
        Write-Host "  WARN Start-RemasterBot.ps1 not on this checkout (PR #24 dependency)." -ForegroundColor Yellow
    }
    if ($isDry) {
        $argvPreview = Build-StartBotArgs `
            -BotType $botType -BotName $botName -ResolvedBotPath $resolvedBotPath `
            -JavaArgs $javaArgs -ExeArgs $exeArgs -GameDir $GameWorkingDirectory `
            -BridgeDirPath $BridgeDir -JavaExe $JavaPath -PurpleDir $PurpleWaveDir `
            -LogDir $LogDirectory -ReportsDir $ReportsDirectory `
            -DoSingleMatch:([bool]$SingleMatch) -DoForce:([bool]$Force) `
            -DoSkipAttach:([bool]$SkipAttach) -DoSkipMatchReport:([bool]$SkipMatchReport) `
            -DoSyncRemaster:([bool]$SyncRemasterScript) -DoSkipMenuPrompt:([bool]$SkipMenuPrompt)
        $display = ($argvPreview | ForEach-Object { Format-ArgForDisplay $_ }) -join " "
        Write-Host ("DryRun: pwsh -NoProfile -File {0} {1}" -f (Format-ArgForDisplay $startBotScript), $display)
    }
    Write-Host "Validate OK for preset '$matchedKey'."
    exit 0
}

# Live / stub launch: create required dirs, then call Start-RemasterBot.
$dirResult = Ensure-RequiredDirs -GameDir $GameWorkingDirectory -RelDirs $requiredDirs -Create
foreach ($c in $dirResult.Created) {
    Write-Host "  Created: $c"
}

if (-not $startExists) {
    Write-ErrExit -Code 3 -Message (
        "Cannot launch: scripts/Start-RemasterBot.ps1 not found at '$startBotScript'. " +
        "Merge or checkout PR #24, or pass -TestStartBotScript / use -DryRun."
    )
}

$argv = Build-StartBotArgs `
    -BotType $botType -BotName $botName -ResolvedBotPath $resolvedBotPath `
    -JavaArgs $javaArgs -ExeArgs $exeArgs -GameDir $GameWorkingDirectory `
    -BridgeDirPath $BridgeDir -JavaExe $JavaPath -PurpleDir $PurpleWaveDir `
    -LogDir $LogDirectory -ReportsDir $ReportsDirectory `
    -DoSingleMatch:([bool]$SingleMatch) -DoForce:([bool]$Force) `
    -DoSkipAttach:([bool]$SkipAttach) -DoSkipMatchReport:([bool]$SkipMatchReport) `
    -DoSyncRemaster:([bool]$SyncRemasterScript) -DoSkipMenuPrompt:([bool]$SkipMenuPrompt)

$display = ($argv | ForEach-Object { Format-ArgForDisplay $_ }) -join " "
Write-Host ("Launching: pwsh -NoProfile -File {0} {1}" -f (Format-ArgForDisplay $startBotScript), $display)

& $startBotScript @argv
exit $LASTEXITCODE
