<#
.SYNOPSIS
  Collect a support zip: environment JSON, bridge.ini, last 500 bridge.log lines, latest match_*.md.

.DESCRIPTION
  Runs Check-Environment.ps1 -Json, then packs artifacts next to the bridge DLL /
  reports dir. -Sanitize redacts usernames and absolute home paths from text files.

  Does not start StarCraft or mutate installs. Use -MockRoot for offline fixtures.

.EXAMPLE
  pwsh -NoProfile -File tools/diagnostics/Collect-Bundle.ps1 -OutPath .\diag-bundle.zip -Sanitize

.EXAMPLE
  pwsh -NoProfile -File tools/diagnostics/Collect-Bundle.ps1 -MockRoot .\tools\diagnostics\fixtures\mock-root -Offline -Sanitize
#>
[CmdletBinding()]
param(
    [string]$OutPath = "",
    [string]$JavaPath = "",
    [string]$GameWorkingDirectory = "",
    [string]$BridgeDir = "",
    [string]$ReportsDir = "",
    [string]$MockRoot = "",
    [ValidateRange(1, 100000)]
    [int]$BridgeLogTailLines = 500,
    [switch]$Offline,
    [switch]$Sanitize
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function Write-ErrExit {
    param([int]$Code, [string]$Message)
    [Console]::Error.WriteLine($Message)
    exit $Code
}

function Resolve-OptionalPath {
    param([string]$Path)
    if ([string]::IsNullOrWhiteSpace($Path)) { return $null }
    if (-not (Test-Path -LiteralPath $Path)) { return $Path }
    return (Resolve-Path -LiteralPath $Path).Path
}

function Get-DefaultBridgeDir {
    param([string]$RepoRoot)
    $candidates = @(
        (Join-Path $RepoRoot "native/build-win32/Release"),
        (Join-Path $RepoRoot "native/build/Release"),
        (Join-Path $RepoRoot "bin")
    )
    foreach ($c in $candidates) {
        if (Test-Path -LiteralPath (Join-Path $c "pluto-scr.dll")) {
            return $c
        }
    }
    return $candidates[0]
}

function Sanitize-Text {
    param([string]$Text)
    if ($null -eq $Text) { return $Text }
    $out = $Text

    # Home directories
    if ($env:HOME) {
        $out = $out.Replace($env:HOME, "<HOME>")
    }
    if ($env:USERPROFILE) {
        $out = $out.Replace($env:USERPROFILE, "<USERPROFILE>")
    }

    # Windows user path patterns
    $out = [regex]::Replace($out, '(?i)([A-Z]:\\Users\\)([^\\/\s"]+)', '${1}<USER>')
    $out = [regex]::Replace($out, '(?i)(/Users/)([^/\s"]+)', '${1}<USER>')
    $out = [regex]::Replace($out, '(?i)(/home/)([^/\s"]+)', '${1}<USER>')

    # Username env
    if ($env:USERNAME) {
        $out = $out.Replace($env:USERNAME, "<USERNAME>")
    }
    if ($env:USER) {
        $out = $out.Replace($env:USER, "<USER>")
    }

    return $out
}

function Write-SanitizedOrCopy {
    param(
        [string]$SourcePath,
        [string]$DestPath,
        [switch]$DoSanitize
    )
    if (-not (Test-Path -LiteralPath $SourcePath -PathType Leaf)) {
        return $false
    }
    if ($DoSanitize) {
        $raw = Get-Content -LiteralPath $SourcePath -Raw -Encoding utf8
        $clean = Sanitize-Text -Text $raw
        Set-Content -LiteralPath $DestPath -Value $clean -Encoding utf8 -NoNewline
    }
    else {
        Copy-Item -LiteralPath $SourcePath -Destination $DestPath -Force
    }
    return $true
}

$here = $PSScriptRoot
$repoRoot = Split-Path -Parent (Split-Path -Parent $here)
$checkScript = Join-Path $here "Check-Environment.ps1"
if (-not (Test-Path -LiteralPath $checkScript)) {
    Write-ErrExit -Code 2 -Message "Check-Environment.ps1 not found: $checkScript"
}

$mockRootResolved = $null
if ($MockRoot) {
    if (-not (Test-Path -LiteralPath $MockRoot -PathType Container)) {
        Write-ErrExit -Code 2 -Message "MockRoot not found: $MockRoot"
    }
    $mockRootResolved = (Resolve-Path -LiteralPath $MockRoot).Path
    if (-not $GameWorkingDirectory) { $GameWorkingDirectory = Join-Path $mockRootResolved "scr" }
    if (-not $BridgeDir) { $BridgeDir = Join-Path $mockRootResolved "bridge" }
    if (-not $ReportsDir) { $ReportsDir = Join-Path $mockRootResolved "reports" }
    if (-not $JavaPath) {
        $candidateCmd = Join-Path $mockRootResolved "java/bin/java.cmd"
        $candidateJava = Join-Path $mockRootResolved "java/bin/java"
        if ($IsWindows -and (Test-Path -LiteralPath $candidateCmd)) {
            $JavaPath = $candidateCmd
        }
        elseif (Test-Path -LiteralPath $candidateJava) {
            $JavaPath = $candidateJava
        }
    }
}
else {
    if (-not $BridgeDir) { $BridgeDir = Get-DefaultBridgeDir -RepoRoot $repoRoot }
    if (-not $ReportsDir) { $ReportsDir = Join-Path $repoRoot "reports" }
}

$bridgeResolved = Resolve-OptionalPath -Path $BridgeDir
$reportsResolved = Resolve-OptionalPath -Path $ReportsDir

$stamp = [DateTime]::UtcNow.ToString("yyyyMMddTHHmmss")
if (-not $OutPath) {
    $outDir = if ($reportsResolved -and (Test-Path -LiteralPath $reportsResolved -PathType Container)) {
        $reportsResolved
    }
    else {
        Join-Path $repoRoot "reports"
    }
    if (-not (Test-Path -LiteralPath $outDir -PathType Container)) {
        New-Item -ItemType Directory -Force -Path $outDir | Out-Null
    }
    $OutPath = Join-Path $outDir ("diagnostics-bundle_{0}.zip" -f $stamp)
}

$OutPathParent = Split-Path -Parent $OutPath
if ($OutPathParent -and -not (Test-Path -LiteralPath $OutPathParent -PathType Container)) {
    New-Item -ItemType Directory -Force -Path $OutPathParent | Out-Null
}

$staging = Join-Path ([IO.Path]::GetTempPath()) ("pw-diag-bundle-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $staging | Out-Null

try {
    # 1) environment JSON
    $checkArgs = @("-NoProfile", "-File", $checkScript, "-Json")
    if ($JavaPath) { $checkArgs += @("-JavaPath", $JavaPath) }
    if ($GameWorkingDirectory) { $checkArgs += @("-GameWorkingDirectory", $GameWorkingDirectory) }
    if ($BridgeDir) { $checkArgs += @("-BridgeDir", $BridgeDir) }
    if ($ReportsDir) { $checkArgs += @("-ReportsDir", $ReportsDir) }
    if ($MockRoot) { $checkArgs += @("-MockRoot", $MockRoot) }
    if ($Offline) { $checkArgs += "-Offline" }

    $pwsh = (Get-Command pwsh -ErrorAction Stop).Source
    $envJsonRaw = & $pwsh @checkArgs 2>&1 | Out-String
    $checkExit = $LASTEXITCODE
    if ($Sanitize) {
        $envJsonRaw = Sanitize-Text -Text $envJsonRaw
    }
    $envJsonPath = Join-Path $staging "environment.json"
    Set-Content -LiteralPath $envJsonPath -Value $envJsonRaw.Trim() -Encoding utf8

    # Parse for path hints (best-effort)
    $envObj = $null
    try {
        $envObj = $envJsonRaw | ConvertFrom-Json -ErrorAction Stop
    }
    catch { }

    if ($envObj -and $envObj.Paths) {
        if (-not $bridgeResolved -and $envObj.Paths.BridgeDir) {
            $bridgeResolved = [string]$envObj.Paths.BridgeDir
        }
        if (-not $reportsResolved -and $envObj.Paths.ReportsDir) {
            $reportsResolved = [string]$envObj.Paths.ReportsDir
        }
    }

    $manifest = [System.Collections.Generic.List[object]]::new()
    $manifest.Add([pscustomobject]@{ Name = "environment.json"; Included = $true; Note = ("checkExit={0}" -f $checkExit) })

    # 2) bridge.ini
    $iniIncluded = $false
    if ($bridgeResolved) {
        $iniSrc = Join-Path $bridgeResolved "bridge.ini"
        $iniDest = Join-Path $staging "bridge.ini"
        $iniIncluded = Write-SanitizedOrCopy -SourcePath $iniSrc -DestPath $iniDest -DoSanitize:$Sanitize
    }
    $manifest.Add([pscustomobject]@{ Name = "bridge.ini"; Included = $iniIncluded; Note = $(if ($iniIncluded) { "" } else { "missing" }) })

    # 3) last N bridge.log lines
    $logIncluded = $false
    if ($bridgeResolved) {
        $logSrc = Join-Path $bridgeResolved "bridge.log"
        if (Test-Path -LiteralPath $logSrc -PathType Leaf) {
            $allLines = @(Get-Content -LiteralPath $logSrc -Encoding utf8)
            $start = [Math]::Max(0, $allLines.Count - $BridgeLogTailLines)
            $tail = if ($allLines.Count -eq 0) { @() } else { @($allLines[$start..($allLines.Count - 1)]) }
            $tailText = ($tail -join "`n")
            if ($Sanitize) { $tailText = Sanitize-Text -Text $tailText }
            $logDest = Join-Path $staging "bridge.log.tail.txt"
            Set-Content -LiteralPath $logDest -Value $tailText -Encoding utf8
            $logIncluded = $true
            $manifest.Add([pscustomobject]@{
                    Name     = "bridge.log.tail.txt"
                    Included = $true
                    Note     = ("lines={0}/{1}" -f $tail.Count, $allLines.Count)
                })
        }
        else {
            $manifest.Add([pscustomobject]@{ Name = "bridge.log.tail.txt"; Included = $false; Note = "bridge.log missing" })
        }
    }
    else {
        $manifest.Add([pscustomobject]@{ Name = "bridge.log.tail.txt"; Included = $false; Note = "BridgeDir missing" })
    }

    # 4) latest match_*.md
    $matchIncluded = $false
    $matchName = $null
    if ($reportsResolved -and (Test-Path -LiteralPath $reportsResolved -PathType Container)) {
        $matches = @(Get-ChildItem -LiteralPath $reportsResolved -Filter "match_*.md" -File -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTimeUtc -Descending)
        if ($matches.Count -gt 0) {
            $matchSrc = $matches[0]
            $matchName = $matchSrc.Name
            $matchDest = Join-Path $staging $matchName
            $matchIncluded = Write-SanitizedOrCopy -SourcePath $matchSrc.FullName -DestPath $matchDest -DoSanitize:$Sanitize
            $manifest.Add([pscustomobject]@{ Name = $matchName; Included = $matchIncluded; Note = "latest by mtime" })
        }
        else {
            $manifest.Add([pscustomobject]@{ Name = "match_*.md"; Included = $false; Note = "none found" })
        }
    }
    else {
        $manifest.Add([pscustomobject]@{ Name = "match_*.md"; Included = $false; Note = "ReportsDir missing" })
    }

    $manifestPath = Join-Path $staging "manifest.json"
    $manifestObj = [pscustomobject]@{
        GeneratedAtUtc = [DateTime]::UtcNow.ToString("o")
        Sanitize       = [bool]$Sanitize
        CheckExitCode  = $checkExit
        Files          = @($manifest)
    }
    ($manifestObj | ConvertTo-Json -Depth 6) | Set-Content -LiteralPath $manifestPath -Encoding utf8

    if (Test-Path -LiteralPath $OutPath) {
        Remove-Item -LiteralPath $OutPath -Force
    }

    Compress-Archive -Path (Join-Path $staging "*") -DestinationPath $OutPath -Force

    $outResolved = (Resolve-Path -LiteralPath $OutPath).Path
    Write-Host ("Diagnostics bundle written: {0}" -f $outResolved)
    Write-Host ("Sanitize={0}  checkExit={1}  ini={2}  logTail={3}  match={4}" -f `
            [bool]$Sanitize, $checkExit, $iniIncluded, $logIncluded, $(if ($matchIncluded) { $matchName } else { "none" }))

    # Bundle collection succeeds even when environment has FAILs (artifact still useful).
    exit 0
}
finally {
    if (Test-Path -LiteralPath $staging) {
        Remove-Item -LiteralPath $staging -Recurse -Force -ErrorAction SilentlyContinue
    }
}
