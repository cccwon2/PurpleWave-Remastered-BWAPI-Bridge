# Offline/MOCK smoke tests for Run-NativeBridge.ps1 + Verify-ProbeLog.ps1.
# No StarCraft / no real inject. Run: pwsh -File src/test/powershell/NativeBridge.Tests.ps1

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Resolve-Path (Join-Path $PSScriptRoot "../../..")
$failed = 0
$pwsh = (Get-Command pwsh).Source
$runNative = Join-Path $repoRoot "scripts/Run-NativeBridge.ps1"
$verifyLog = Join-Path $repoRoot "scripts/Verify-ProbeLog.ps1"
$mockLoader = Join-Path $PSScriptRoot "mock-native-loader.ps1"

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

function New-MinimalWin32Pe {
    <#
    .SYNOPSIS
      Writes a tiny MZ/PE stub with IMAGE_FILE_MACHINE_I386 (0x14C).
      Not a runnable image — enough for Assert-PeWin32 preflight.
    #>
    param([Parameter(Mandatory = $true)][string]$Path)

    $peOffset = 0x80
    $size = $peOffset + 24
    $bytes = New-Object byte[] $size
    # MZ
    $bytes[0] = 0x4D
    $bytes[1] = 0x5A
    [BitConverter]::GetBytes([int]$peOffset).CopyTo($bytes, 0x3C)
    # PE\0\0
    $bytes[$peOffset] = 0x50
    $bytes[$peOffset + 1] = 0x45
    $bytes[$peOffset + 2] = 0x00
    $bytes[$peOffset + 3] = 0x00
    # Machine = 0x14C (i386)
    [BitConverter]::GetBytes([uint16]0x14C).CopyTo($bytes, $peOffset + 4)
    [System.IO.File]::WriteAllBytes($Path, $bytes)
}

function New-MinimalWrongArchPe {
    param([Parameter(Mandatory = $true)][string]$Path)
    $peOffset = 0x80
    $size = $peOffset + 24
    $bytes = New-Object byte[] $size
    $bytes[0] = 0x4D
    $bytes[1] = 0x5A
    [BitConverter]::GetBytes([int]$peOffset).CopyTo($bytes, 0x3C)
    $bytes[$peOffset] = 0x50
    $bytes[$peOffset + 1] = 0x45
    # Machine = 0x8664 (AMD64) — must fail preflight
    [BitConverter]::GetBytes([uint16]0x8664).CopyTo($bytes, $peOffset + 4)
    [System.IO.File]::WriteAllBytes($Path, $bytes)
}

Write-Host "RepoRoot=$repoRoot"

# --- Bad BridgeDir ---
& pwsh -NoProfile -File $runNative -BridgeDir "/definitely/missing/bridge-dir" -PreflightOnly 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 5) "Run-NativeBridge missing BridgeDir exit 5 (code=$LASTEXITCODE)"

# --- LogDirectory is a file ---
$blocker = Join-Path ([IO.Path]::GetTempPath()) ("native-log-blocker-" + [guid]::NewGuid().ToString() + ".tmp")
New-Item -ItemType File -Path $blocker -Force | Out-Null
$tmpBridgeBadLog = Join-Path ([IO.Path]::GetTempPath()) ("native-bridge-badlog-" + [guid]::NewGuid())
New-Item -ItemType Directory -Force -Path $tmpBridgeBadLog | Out-Null
New-MinimalWin32Pe -Path (Join-Path $tmpBridgeBadLog "pluto-scr.dll")
New-MinimalWin32Pe -Path (Join-Path $tmpBridgeBadLog "scr-loader.exe")
& pwsh -NoProfile -File $runNative -BridgeDir $tmpBridgeBadLog -LogDirectory $blocker -PreflightOnly 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 4) "Run-NativeBridge log dir failure exit 4 (code=$LASTEXITCODE)"
Remove-Item -LiteralPath $blocker -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $tmpBridgeBadLog -Recurse -Force -ErrorAction SilentlyContinue

# --- Wrong PE machine ---
$wrongDir = Join-Path ([IO.Path]::GetTempPath()) ("native-wrong-pe-" + [guid]::NewGuid())
New-Item -ItemType Directory -Force -Path $wrongDir | Out-Null
New-MinimalWrongArchPe -Path (Join-Path $wrongDir "pluto-scr.dll")
New-MinimalWin32Pe -Path (Join-Path $wrongDir "scr-loader.exe")
$wrongLog = Join-Path $wrongDir "logs"
& pwsh -NoProfile -File $runNative -BridgeDir $wrongDir -LogDirectory $wrongLog -PreflightOnly 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 3) "Run-NativeBridge wrong PE arch exit 3 (code=$LASTEXITCODE)"
Remove-Item -LiteralPath $wrongDir -Recurse -Force -ErrorAction SilentlyContinue

# --- PreflightOnly with valid Win32 stubs ---
$okDir = Join-Path ([IO.Path]::GetTempPath()) ("native-ok-pe-" + [guid]::NewGuid())
New-Item -ItemType Directory -Force -Path $okDir | Out-Null
New-MinimalWin32Pe -Path (Join-Path $okDir "pluto-scr.dll")
New-MinimalWin32Pe -Path (Join-Path $okDir "scr-loader.exe")
$okLog = Join-Path $okDir "logs"
$preOut = & pwsh -NoProfile -File $runNative -BridgeDir $okDir -LogDirectory $okLog -PreflightOnly -EnsureBridgeIni 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) "Run-NativeBridge PreflightOnly exit 0 (code=$LASTEXITCODE)"
Assert-True ($preOut -match "SHA256") "Preflight prints SHA256"
Assert-True (Test-Path -LiteralPath (Join-Path $okDir "bridge.ini")) "EnsureBridgeIni wrote bridge.ini"

# --- Missing StarCraftPid without PreflightOnly ---
& pwsh -NoProfile -File $runNative -BridgeDir $okDir -LogDirectory $okLog 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 3) "Run-NativeBridge missing StarCraftPid exit 3 (code=$LASTEXITCODE)"

# --- MOCK TestExecutable argv + ArgumentList.Add (spaces / Korean) ---
$argvDir = Join-Path ([IO.Path]::GetTempPath()) ("native-argv 한글 " + [guid]::NewGuid())
New-Item -ItemType Directory -Force -Path $argvDir | Out-Null
$bridgeSpace = Join-Path $argvDir "bridge dir"
New-Item -ItemType Directory -Force -Path $bridgeSpace | Out-Null
New-MinimalWin32Pe -Path (Join-Path $bridgeSpace "pluto-scr.dll")
New-MinimalWin32Pe -Path (Join-Path $bridgeSpace "scr-loader.exe")
$dump = Join-Path $argvDir "argv-out.txt"
$argFile = Join-Path $argvDir "args.txt"
$spaceDll = Join-Path $bridgeSpace "pluto-scr.dll"
@(
    "-NoProfile", "-File", $mockLoader,
    "-DumpPath", $dump,
    "4242",
    $spaceDll,
    "--check-attach-menu",
    "1234567890"
) | Set-Content -LiteralPath $argFile -Encoding utf8
$mockLog = Join-Path $argvDir "logs"
& pwsh -NoProfile -File $runNative `
    -BridgeDir $bridgeSpace `
    -LogDirectory $mockLog `
    -GameWorkingDirectory $bridgeSpace `
    -TestExecutable $pwsh `
    -TestArgumentFile $argFile 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 0) "MOCK loader via TestExecutable exit 0 (code=$LASTEXITCODE)"
Assert-True (Test-Path -LiteralPath $dump) "MOCK argv dump exists"
$dumpLines = @(Get-Content -LiteralPath $dump -Encoding utf8)
Assert-True ($dumpLines.Count -eq 4) "MOCK argv has 4 entries (count=$($dumpLines.Count))"
Assert-True ($dumpLines[0] -eq "4242") "MOCK argv PID preserved"
Assert-True ($dumpLines[1] -eq $spaceDll) "MOCK argv DLL path with spaces preserved"
Assert-True ($dumpLines[2] -eq "--check-attach-menu") "MOCK argv attach flag preserved"
Assert-True ($dumpLines[3] -eq "1234567890") "MOCK argv ticks preserved"

# --- Cleanup: hung MOCK process is stopped (exit 6) ---
$hangDir = Join-Path ([IO.Path]::GetTempPath()) ("native-hang-" + [guid]::NewGuid())
New-Item -ItemType Directory -Force -Path $hangDir | Out-Null
New-MinimalWin32Pe -Path (Join-Path $hangDir "pluto-scr.dll")
New-MinimalWin32Pe -Path (Join-Path $hangDir "scr-loader.exe")
$hangArgs = Join-Path $hangDir "args.txt"
@(
    "-NoProfile", "-File", $mockLoader,
    "-HoldMs", "30000",
    "-ExitCode", "0",
    "1", "dummy.dll"
) | Set-Content -LiteralPath $hangArgs -Encoding utf8
$hangLog = Join-Path $hangDir "logs"
& pwsh -NoProfile -File $runNative `
    -BridgeDir $hangDir `
    -LogDirectory $hangLog `
    -TestExecutable $pwsh `
    -TestArgumentFile $hangArgs `
    -LoaderWaitMs 1000 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 6) "Hung MOCK loader cleanup exit 6 (code=$LASTEXITCODE)"

Remove-Item -LiteralPath $okDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $argvDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $hangDir -Recurse -Force -ErrorAction SilentlyContinue

# --- Verify-ProbeLog PASS ---
$vDir = Join-Path ([IO.Path]::GetTempPath()) ("verify-probe-" + [guid]::NewGuid())
New-Item -ItemType Directory -Force -Path $vDir | Out-Null
$passJsonl = Join-Path $vDir "connection-probe-run-pass.jsonl"
@(
    '{"event":"PROCESS_STARTED","runId":"run-pass","message":"boot"}'
    '{"event":"MATCH_STARTED","runId":"run-pass","playerId":0,"race":"Protoss","minerals":50,"supplyUsed":8,"selfUnitCount":5,"message":"ok"}'
) | Set-Content -LiteralPath $passJsonl -Encoding utf8
& pwsh -NoProfile -File $verifyLog -JsonlPath $passJsonl -RunId "run-pass" 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 0) "Verify-ProbeLog PASS exit 0 (code=$LASTEXITCODE)"

# --- Verify-ProbeLog FAIL: no MATCH_STARTED ---
$failNone = Join-Path $vDir "connection-probe-none.jsonl"
'{"event":"WAITING_FOR_BRIDGE","runId":"r1","message":"wait"}' | Set-Content -LiteralPath $failNone -Encoding utf8
& pwsh -NoProfile -File $verifyLog -JsonlPath $failNone 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 1) "Verify-ProbeLog no MATCH_STARTED exit 1 (code=$LASTEXITCODE)"

# --- Verify-ProbeLog FAIL: null fields ---
$failNull = Join-Path $vDir "connection-probe-null.jsonl"
'{"event":"MATCH_STARTED","runId":"r2","playerId":null,"race":null,"minerals":null,"supplyUsed":null,"selfUnitCount":null}' |
    Set-Content -LiteralPath $failNull -Encoding utf8
& pwsh -NoProfile -File $verifyLog -JsonlPath $failNull 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 1) "Verify-ProbeLog null fields exit 1 (code=$LASTEXITCODE)"

# --- Verify-ProbeLog FAIL: missing file ---
& pwsh -NoProfile -File $verifyLog -JsonlPath (Join-Path $vDir "missing.jsonl") 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 1) "Verify-ProbeLog missing file exit 1 (code=$LASTEXITCODE)"

# --- Verify-ProbeLog ignores other runId when -RunId set ---
$stale = Join-Path $vDir "connection-probe-stale.jsonl"
'{"event":"MATCH_STARTED","runId":"old","playerId":0,"race":"Zerg","minerals":50,"supplyUsed":8,"selfUnitCount":5}' |
    Set-Content -LiteralPath $stale -Encoding utf8
& pwsh -NoProfile -File $verifyLog -JsonlPath $stale -RunId "new" 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 1) "Verify-ProbeLog stale runId exit 1 (code=$LASTEXITCODE)"

Remove-Item -LiteralPath $vDir -Recurse -Force -ErrorAction SilentlyContinue

# --- Existing Run-Probe smoke still importable (do not break) ---
Assert-True (Test-Path -LiteralPath (Join-Path $repoRoot "scripts/Run-Probe.ps1")) "Run-Probe.ps1 still present"

if ($failed -gt 0) {
    Write-Host "$failed native-bridge smoke test(s) failed" -ForegroundColor Red
    exit 1
}
Write-Host "All NativeBridge smoke tests passed" -ForegroundColor Green
exit 0
