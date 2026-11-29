# Offline smoke tests for tools/bot-presets (no live SCR).
# Run: pwsh -NoProfile -File tools/bot-presets/BotPresets.Tests.ps1

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$here = $PSScriptRoot
$repoRoot = Resolve-Path (Join-Path $here "../..")
$failed = 0
$pwsh = (Get-Command pwsh).Source
$runPreset = Join-Path $here "Run-Preset.ps1"
$presetsJson = Join-Path $here "presets.json"

function Assert-True {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) {
        Write-Host "FAIL: $Message" -ForegroundColor Red
        $script:failed++
    }
    else {
        Write-Host "PASS: $Message" -ForegroundColor Green
    }
}

function New-TempDir {
    $d = Join-Path ([IO.Path]::GetTempPath()) ("bot-presets-" + [guid]::NewGuid().ToString("n"))
    New-Item -ItemType Directory -Force -Path $d | Out-Null
    return $d
}

Write-Host "RepoRoot=$repoRoot"
Write-Host "RunPreset=$runPreset"

# --- Files exist ---
Assert-True (Test-Path -LiteralPath $runPreset -PathType Leaf) "Run-Preset.ps1 exists"
Assert-True (Test-Path -LiteralPath $presetsJson -PathType Leaf) "presets.json exists"
Assert-True (Test-Path -LiteralPath (Join-Path $here "README.md") -PathType Leaf) "README.md exists"

# --- Syntax parse ---
$tokens = $null
$errors = $null
$null = [System.Management.Automation.Language.Parser]::ParseFile($runPreset, [ref]$tokens, [ref]$errors)
Assert-True (@($errors).Count -eq 0) ("Run-Preset.ps1 parses cleanly (errors={0})" -f @($errors).Count)
if (@($errors).Count -gt 0) {
    foreach ($e in $errors) { Write-Host ("  parse: {0}" -f $e) -ForegroundColor Yellow }
}

# --- presets.json required fields ---
$doc = Get-Content -LiteralPath $presetsJson -Raw -Encoding utf8 | ConvertFrom-Json
$expectedIds = @("purplewave", "stardust", "bananabrain", "krasi0", "monster", "simplicity")
$requiredFields = @("name", "race", "botType", "defaultPath", "requiredDirs", "notes", "downloadHint")
Assert-True ($null -ne $doc.presets) "presets.json has top-level presets"
foreach ($id in $expectedIds) {
    $p = $doc.presets.$id
    Assert-True ($null -ne $p) "preset '$id' present"
    if ($null -eq $p) { continue }
    foreach ($f in $requiredFields) {
        $val = $p.$f
        Assert-True ($null -ne $val -and "$val" -ne "") "preset '$id' has $f"
    }
    # javaArgs / exeArgs keys should exist (may be empty arrays)
    Assert-True ($null -ne $p.PSObject.Properties["javaArgs"]) "preset '$id' has javaArgs key"
    Assert-True ($null -ne $p.PSObject.Properties["exeArgs"]) "preset '$id' has exeArgs key"
    Assert-True ($p.botType -in @("JavaJar", "NativeExe")) "preset '$id' botType is JavaJar|NativeExe"
}
Assert-True ([string]$doc.presets.purplewave.botType -eq "JavaJar") "purplewave is JavaJar"
Assert-True ([string]$doc.presets.krasi0.botType -eq "NativeExe") "krasi0 is NativeExe"
Assert-True ([string]$doc.presets.stardust.botType -eq "NativeExe") "stardust is NativeExe"
Assert-True ([string]$doc.presets.bananabrain.botType -eq "NativeExe") "bananabrain is NativeExe"
Assert-True (([string]$doc.presets.stardust.defaultPath) -match "bwapi-dll-host\.exe") "stardust uses bwapi-dll-host.exe"
Assert-True (([string]$doc.presets.bananabrain.defaultPath) -match "bwapi-dll-host\.exe") "bananabrain uses bwapi-dll-host.exe"
$stardustArgs = @($doc.presets.stardust.exeArgs)
Assert-True ($stardustArgs -contains "--dll") "stardust exeArgs include --dll"
Assert-True ($stardustArgs -contains "C:\Bots\Stardust\Stardust.dll") "stardust exeArgs include Stardust.dll"
Assert-True ($stardustArgs -contains "--cwd") "stardust exeArgs include --cwd"
$bananaArgs = @($doc.presets.bananabrain.exeArgs)
Assert-True ($bananaArgs -contains "C:\Bots\BananaBrain\BananaBrain.dll") "bananabrain exeArgs include BananaBrain.dll"

# --- -List ---
$listOut = & $pwsh -NoProfile -File $runPreset -List 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) ("-List exits 0 (code={0})" -f $LASTEXITCODE)
foreach ($id in $expectedIds) {
    Assert-True ($listOut -match [regex]::Escape($id)) "-List mentions $id"
}

# --- Unknown bot ---
& $pwsh -NoProfile -File $runPreset -Bot definitely-missing-bot -DryRun 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 1) ("unknown -Bot exits 1 (code={0})" -f $LASTEXITCODE)

# --- -DryRun without Start-RemasterBot on main ---
$dryOut = & $pwsh -NoProfile -File $runPreset -Bot purplewave -DryRun -SingleMatch 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) ("-DryRun purplewave exits 0 (code={0})" -f $LASTEXITCODE)
Assert-True ($dryOut -match "DryRun:") "-DryRun output contains DryRun:"
Assert-True ($dryOut -match "Start-RemasterBot") "-DryRun mentions Start-RemasterBot"
Assert-True ($dryOut -match "JavaJar" -or $dryOut -match "-BotType") "-DryRun mentions BotType/JavaJar"
Assert-True ($dryOut -match "SingleMatch") "-DryRun forwards -SingleMatch"
# DryRun must not create game dirs under the default Windows path on Linux — just ensure no throw.
Assert-True ($dryOut -match "would prepare dirs") "-DryRun mentions would prepare dirs"

# --- -WhatIf alias ---
$whatOut = & $pwsh -NoProfile -File $runPreset -Bot krasi0 -WhatIf 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) ("-WhatIf krasi0 exits 0 (code={0})" -f $LASTEXITCODE)
Assert-True ($whatOut -match "DryRun:") "-WhatIf produces DryRun output"
Assert-True ($whatOut -match "NativeExe" -or $whatOut -match "krasi0") "-WhatIf mentions NativeExe/krasi0"

# --- -Validate creates requiredDirs ---
$gameDir = New-TempDir
$valOut = & $pwsh -NoProfile -File $runPreset -Bot monster `
    -GameWorkingDirectory $gameDir `
    -BotPath (Join-Path $gameDir "Monster.exe") `
    -Validate 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) ("-Validate exits 0 (code={0})" -f $LASTEXITCODE)
Assert-True ($valOut -match "Validate OK") "-Validate prints Validate OK"
foreach ($rel in @("bwapi-data/AI", "bwapi-data/read", "bwapi-data/write")) {
    # Join-Path uses OS separator; also accept backslash variants from script output.
    $full = Join-Path $gameDir ($rel -replace "/", [IO.Path]::DirectorySeparatorChar.ToString())
    Assert-True (Test-Path -LiteralPath $full -PathType Container) "-Validate created $rel"
}
Remove-Item -LiteralPath $gameDir -Recurse -Force -ErrorAction SilentlyContinue

# --- Stubbed launch via -TestStartBotScript ---
$work = New-TempDir
$stub = Join-Path $work "stub-start-remaster-bot.ps1"
$dump = Join-Path $work "stub-dump.txt"
$fakeHost = Join-Path $work "bwapi-dll-host.exe"
Set-Content -LiteralPath $fakeHost -Value "fake-host" -Encoding utf8
# Named-param stub: Build-StartBotArgs returns a hashtable splat (not repeated -JavaArgs/-ExeArgs).
@"
param(
    [string]`$BotType = '',
    [string]`$BotName = '',
    [string]`$GameWorkingDirectory = '',
    [string]`$JarPath = '',
    [string]`$ExePath = '',
    [string[]]`$JavaArgs = @(),
    [string[]]`$ExeArgs = @(),
    [string]`$BridgeDir = '',
    [string]`$JavaPath = '',
    [string]`$PurpleWaveDir = '',
    [string]`$LogDirectory = '',
    [string]`$ReportsDirectory = '',
    [switch]`$SingleMatch,
    [switch]`$Force,
    [switch]`$SkipAttach,
    [switch]`$SkipMatchReport,
    [switch]`$SyncRemasterScript,
    [switch]`$SkipMenuPrompt
)
`$ErrorActionPreference = 'Stop'
`$dumpPath = `$env:BOT_PRESET_STUB_DUMP
if (-not `$dumpPath) { throw 'BOT_PRESET_STUB_DUMP not set' }
`$lines = [System.Collections.Generic.List[string]]::new()
`$lines.Add('called=1') | Out-Null
`$lines.Add('BotType=' + `$BotType) | Out-Null
`$lines.Add('JarPath=' + `$JarPath) | Out-Null
`$lines.Add('ExePath=' + `$ExePath) | Out-Null
`$lines.Add('JavaArgsCount=' + @(`$JavaArgs).Count) | Out-Null
foreach (`$a in @(`$JavaArgs)) { `$lines.Add('JavaArg=' + `$a) | Out-Null }
`$lines.Add('ExeArgsCount=' + @(`$ExeArgs).Count) | Out-Null
foreach (`$a in @(`$ExeArgs)) { `$lines.Add('ExeArg=' + `$a) | Out-Null }
if (`$SingleMatch) { `$lines.Add('SingleMatch=1') | Out-Null }
if (`$Force) { `$lines.Add('Force=1') | Out-Null }
`$lines | Set-Content -LiteralPath `$dumpPath -Encoding utf8
exit 0
"@ | Set-Content -LiteralPath $stub -Encoding utf8

$env:BOT_PRESET_STUB_DUMP = $dump
$launchOut = & $pwsh -NoProfile -File $runPreset -Bot bananabrain `
    -BotPath $fakeHost `
    -GameWorkingDirectory $work `
    -TestStartBotScript $stub `
    -SingleMatch `
    -Force `
    -SkipAttach `
    -SkipMatchReport 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) ("stubbed launch exits 0 (code={0})" -f $LASTEXITCODE)
Assert-True (Test-Path -LiteralPath $dump) "stub dump written"
if (Test-Path -LiteralPath $dump) {
    $dumpText = Get-Content -LiteralPath $dump -Raw
    Assert-True ($dumpText -match "called=1") "stub was invoked"
    Assert-True ($dumpText -match "BotType=NativeExe") "stub got BotType=NativeExe"
    Assert-True ($dumpText -match [regex]::Escape($fakeHost)) "stub got BotPath/ExePath"
    Assert-True ($dumpText -match "ExeArg=--dll") "stub got --dll"
    Assert-True ($dumpText -match [regex]::Escape("ExeArg=C:\Bots\BananaBrain\BananaBrain.dll")) "stub got BananaBrain.dll"
    Assert-True ($dumpText -match "SingleMatch=1") "stub got -SingleMatch"
    Assert-True ($dumpText -match "Force=1") "stub got -Force"
}
foreach ($rel in @("bwapi-data/AI", "bwapi-data/read", "bwapi-data/write")) {
    $full = Join-Path $work ($rel -replace "/", [IO.Path]::DirectorySeparatorChar.ToString())
    Assert-True (Test-Path -LiteralPath $full -PathType Container) "launch prepared $rel"
}
Remove-Item Env:BOT_PRESET_STUB_DUMP -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue

# --- Regression: 2+ javaArgs / exeArgs bind once via hashtable splat (no "parameter specified more than once") ---
$multiWork = New-TempDir
$multiStub = Join-Path $multiWork "stub-start-remaster-bot.ps1"
$multiDump = Join-Path $multiWork "stub-dump.txt"
$multiJar = Join-Path $multiWork "multi.jar"
$multiExe = Join-Path $multiWork "multi.exe"
$multiPresets = Join-Path $multiWork "presets.json"
Set-Content -LiteralPath $multiJar -Value "jar" -Encoding utf8
Set-Content -LiteralPath $multiExe -Value "exe" -Encoding utf8
@"
param(
    [string]`$BotType = '',
    [string]`$BotName = '',
    [string]`$GameWorkingDirectory = '',
    [string]`$JarPath = '',
    [string]`$ExePath = '',
    [string[]]`$JavaArgs = @(),
    [string[]]`$ExeArgs = @(),
    [string]`$BridgeDir = '',
    [string]`$JavaPath = '',
    [string]`$PurpleWaveDir = '',
    [string]`$LogDirectory = '',
    [string]`$ReportsDirectory = '',
    [switch]`$SingleMatch,
    [switch]`$Force,
    [switch]`$SkipAttach,
    [switch]`$SkipMatchReport,
    [switch]`$SyncRemasterScript,
    [switch]`$SkipMenuPrompt
)
`$ErrorActionPreference = 'Stop'
`$dumpPath = `$env:BOT_PRESET_STUB_DUMP
if (-not `$dumpPath) { throw 'BOT_PRESET_STUB_DUMP not set' }
`$lines = [System.Collections.Generic.List[string]]::new()
`$lines.Add('called=1') | Out-Null
`$lines.Add('BotType=' + `$BotType) | Out-Null
`$lines.Add('JarPath=' + `$JarPath) | Out-Null
`$lines.Add('ExePath=' + `$ExePath) | Out-Null
`$lines.Add('JavaArgsCount=' + @(`$JavaArgs).Count) | Out-Null
foreach (`$a in @(`$JavaArgs)) { `$lines.Add('JavaArg=' + `$a) | Out-Null }
`$lines.Add('ExeArgsCount=' + @(`$ExeArgs).Count) | Out-Null
foreach (`$a in @(`$ExeArgs)) { `$lines.Add('ExeArg=' + `$a) | Out-Null }
`$lines | Set-Content -LiteralPath `$dumpPath -Encoding utf8
exit 0
"@ | Set-Content -LiteralPath $multiStub -Encoding utf8

# purplewave ships with 2 javaArgs — exercise the splat path against the real presets.json
$env:BOT_PRESET_STUB_DUMP = $multiDump
$javaMultiOut = & $pwsh -NoProfile -File $runPreset -Bot purplewave `
    -BotPath $multiJar `
    -GameWorkingDirectory $multiWork `
    -TestStartBotScript $multiStub `
    -SingleMatch -Force -SkipAttach -SkipMatchReport 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) ("2+ javaArgs stub launch exits 0 (code={0})" -f $LASTEXITCODE)
Assert-True ($javaMultiOut -notmatch "parameter specified more than once") "2+ javaArgs did not hit parameter-specified-more-than-once"
if (Test-Path -LiteralPath $multiDump) {
    $javaDump = Get-Content -LiteralPath $multiDump -Raw
    Assert-True ($javaDump -match "JavaArgsCount=2") "purplewave stub received JavaArgsCount=2"
    Assert-True ($javaDump -match [regex]::Escape("JavaArg=-Xmx1024m")) "purplewave stub received -Xmx1024m"
    Assert-True ($javaDump -match [regex]::Escape("JavaArg=-Dpurplewave.jbwapi.sync=true")) "purplewave stub received -Dpurplewave.jbwapi.sync=true"
}

# Custom NativeExe preset with 2+ exeArgs
@'
{
  "schemaVersion": 1,
  "presets": {
    "multi-exe": {
      "name": "MultiExe",
      "race": "Terran",
      "botType": "NativeExe",
      "defaultPath": "C:\\Bots\\multi.exe",
      "javaArgs": [],
      "exeArgs": ["--flag-a", "--flag-b", "value"],
      "requiredDirs": ["bwapi-data\\AI"],
      "notes": "test",
      "downloadHint": "test"
    }
  }
}
'@ | Set-Content -LiteralPath $multiPresets -Encoding utf8

Remove-Item -LiteralPath $multiDump -Force -ErrorAction SilentlyContinue
$exeMultiOut = & $pwsh -NoProfile -File $runPreset -Bot multi-exe `
    -PresetsPath $multiPresets `
    -BotPath $multiExe `
    -GameWorkingDirectory $multiWork `
    -TestStartBotScript $multiStub `
    -SingleMatch -Force -SkipAttach -SkipMatchReport 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) ("2+ exeArgs stub launch exits 0 (code={0})" -f $LASTEXITCODE)
Assert-True ($exeMultiOut -notmatch "parameter specified more than once") "2+ exeArgs did not hit parameter-specified-more-than-once"
if (Test-Path -LiteralPath $multiDump) {
    $exeDump = Get-Content -LiteralPath $multiDump -Raw
    Assert-True ($exeDump -match "ExeArgsCount=3") "multi-exe stub received ExeArgsCount=3"
    Assert-True ($exeDump -match [regex]::Escape("ExeArg=--flag-a")) "multi-exe stub received --flag-a"
    Assert-True ($exeDump -match [regex]::Escape("ExeArg=--flag-b")) "multi-exe stub received --flag-b"
    Assert-True ($exeDump -match [regex]::Escape("ExeArg=value")) "multi-exe stub received value"
}
Remove-Item Env:BOT_PRESET_STUB_DUMP -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $multiWork -Recurse -Force -ErrorAction SilentlyContinue

# --- Live launch without launcher on main → exit 3 ---
$missingWork = New-TempDir
$missingJar = Join-Path $missingWork "x.jar"
Set-Content -LiteralPath $missingJar -Value "x" -Encoding utf8
& $pwsh -NoProfile -File $runPreset -Bot purplewave `
    -BotPath $missingJar `
    -GameWorkingDirectory $missingWork `
    -RepoRoot $missingWork 2>&1 | Out-Null
# RepoRoot override makes scripts/Start-RemasterBot.ps1 resolve under temp → missing → exit 3
Assert-True ($LASTEXITCODE -eq 3) ("missing Start-RemasterBot exits 3 (code={0})" -f $LASTEXITCODE)
Remove-Item -LiteralPath $missingWork -Recurse -Force -ErrorAction SilentlyContinue

Write-Host ""
if ($failed -gt 0) {
    Write-Host ("FAILED: {0} assertion(s)" -f $failed) -ForegroundColor Red
    exit 1
}
Write-Host "All BotPresets tests passed." -ForegroundColor Green
exit 0
