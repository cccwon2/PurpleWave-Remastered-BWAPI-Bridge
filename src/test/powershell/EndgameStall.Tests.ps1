# Offline/MOCK smoke tests for Analyze-EndgameStall.ps1.
# No StarCraft / no real inject. Run: pwsh -File src/test/powershell/EndgameStall.Tests.ps1

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Resolve-Path (Join-Path $PSScriptRoot "../../..")
$failed = 0
$analyze = Join-Path $repoRoot "scripts/Analyze-EndgameStall.ps1"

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

Write-Host "RepoRoot=$repoRoot"

# --- Missing log ---
& pwsh -NoProfile -File $analyze -BridgeLog "/definitely/missing/bridge.log" 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 1) "missing bridge.log exit 1 (code=$LASTEXITCODE)"

# --- Empty / non-JSON ---
$emptyDir = Join-Path ([IO.Path]::GetTempPath()) ("endgame-empty-" + [guid]::NewGuid())
New-Item -ItemType Directory -Force -Path $emptyDir | Out-Null
$emptyLog = Join-Path $emptyDir "bridge.log"
Set-Content -LiteralPath $emptyLog -Value "not-json`n" -Encoding utf8
& pwsh -NoProfile -File $analyze -BridgeLog $emptyLog 2>&1 | Out-Null
Assert-True ($LASTEXITCODE -eq 2) "non-JSON log exit 2 (code=$LASTEXITCODE)"

# --- Stall fixture: enemy building remains, Attack spam, no match_end ---
$stallDir = Join-Path ([IO.Path]::GetTempPath()) ("endgame-stall-" + [guid]::NewGuid())
New-Item -ItemType Directory -Force -Path $stallDir | Out-Null
$stallLog = Join-Path $stallDir "bridge.log"
$outJson = Join-Path $stallDir "summary.json"
@(
    '{"stage":"jbwapi_client_connected","revision":"jbwapi_server_v2_rc3_regions1","pid":1,"game_table_index":0}'
    '{"frame":100,"delta":1,"map_width":128,"map_height":128,"self":0,"race":2,"minerals":50,"initial_units":10,"events":1,"packets_submitted":0,"jbwapi_server":true}'
    '{"stage":"jbwapi_client_cmd_detail","revision":"jbwapi_server_v2_rc3_regions1","frame":9000,"uct":10,"unit":3,"target":-1,"x":3800,"y":3700,"extra":0,"unit_type":64,"target_type":-1,"kind":"move"}'
    '{"stage":"jbwapi_client_cmd_detail","revision":"jbwapi_server_v2_rc3_regions1","frame":9001,"uct":10,"unit":3,"target":-1,"x":3800,"y":3700,"extra":0,"unit_type":64,"target_type":-1,"kind":"move"}'
    '{"stage":"jbwapi_endgame_diag","revision":"jbwapi_server_v2_rc3_regions1","frame":9600,"attack_move":2,"attack_unit":1,"move":3,"right_click_pos":0,"right_click_unit":0,"sentinel_xy":1,"enemy_buildings":1,"enemy_building_samples":[{"id":42,"type":156,"x":3900,"y":3800,"hp":200,"exists":true,"isVisible":true}],"repeated_target_coords":[{"x":3800,"y":3700,"n":3}],"match_end_events":0,"unit_commands":6}'
    '{"stage":"jbwapi_unit_commands_result","revision":"jbwapi_server_v2_rc3_regions1","frame":9600,"ingress":6,"encoded":6,"rejected":0,"unsupported":0,"packets_submitted":6,"translate_rejects":0,"coords_patched":0}'
    '{"command_frame":9601,"queued_frame":9601,"source":"jbwapi_client","packet_hex":"61000100020000000e00","submitted":true}'
) | Set-Content -LiteralPath $stallLog -Encoding utf8

$stallOut = & pwsh -NoProfile -File $analyze -BridgeLog $stallLog -LastFrames 2000 -OutputJson $outJson 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) "stall fixture exit 0 (code=$LASTEXITCODE)"
Assert-True ($stallOut -match "AttackMove=2") "stall reports AttackMove from endgame_diag"
Assert-True ($stallOut -match "AttackUnit=1") "stall reports AttackUnit"
Assert-True ($stallOut -match "enemy_buildings\(last diag\)=1") "stall reports remaining enemy building"
Assert-True ($stallOut -match "reached=False") "stall MATCH_ENDED not reached"
Assert-True ($stallOut -match "enemy_buildings_remain_without_match_end") "stall hint for remaining building"
Assert-True (Test-Path -LiteralPath $outJson) "stall wrote OutputJson"
$summary = Get-Content -LiteralPath $outJson -Raw | ConvertFrom-Json
Assert-True ($summary.rates.attack_move -eq 2) "OutputJson attack_move=2"
Assert-True ($summary.matchEnd.reached -eq $false) "OutputJson matchEnd.reached false"
Assert-True ($summary.enemyBuildingsLast.Count -eq 1) "OutputJson enemy building count"

# --- Match-end fixture ---
$endDir = Join-Path ([IO.Path]::GetTempPath()) ("endgame-ended-" + [guid]::NewGuid())
New-Item -ItemType Directory -Force -Path $endDir | Out-Null
$endLog = Join-Path $endDir "bridge.log"
@(
    '{"stage":"jbwapi_endgame_diag","revision":"jbwapi_server_v2_rc3_regions1","frame":12000,"attack_move":0,"attack_unit":0,"move":0,"right_click_pos":0,"right_click_unit":0,"sentinel_xy":0,"enemy_buildings":0,"enemy_building_samples":[],"repeated_target_coords":[],"match_end_events":0,"unit_commands":0}'
    '{"stage":"jbwapi_match_end_published","revision":"jbwapi_server_v2_rc3_regions1","reason":"unspecified","winner":true}'
    '{"stage":"match_end","frame":12000,"winner":true,"packets_submitted":99}'
) | Set-Content -LiteralPath $endLog -Encoding utf8

$endOut = & pwsh -NoProfile -File $analyze -BridgeLog $endLog -LastMinutes 5 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) "match-end fixture exit 0 (code=$LASTEXITCODE)"
Assert-True ($endOut -match "reached=True") "match-end reached=True"
Assert-True ($endOut -match "enemy_buildings\(last diag\)=0") "match-end zero enemy buildings"

# --- Window excludes early spam ---
$winDir = Join-Path ([IO.Path]::GetTempPath()) ("endgame-window-" + [guid]::NewGuid())
New-Item -ItemType Directory -Force -Path $winDir | Out-Null
$winLog = Join-Path $winDir "bridge.log"
@(
    '{"stage":"jbwapi_endgame_diag","revision":"jbwapi_server_v2_rc3_regions1","frame":100,"attack_move":50,"attack_unit":0,"move":0,"right_click_pos":0,"right_click_unit":0,"sentinel_xy":0,"enemy_buildings":3,"enemy_building_samples":[],"repeated_target_coords":[],"match_end_events":0,"unit_commands":50}'
    '{"stage":"jbwapi_endgame_diag","revision":"jbwapi_server_v2_rc3_regions1","frame":5000,"attack_move":1,"attack_unit":0,"move":0,"right_click_pos":0,"right_click_unit":0,"sentinel_xy":0,"enemy_buildings":1,"enemy_building_samples":[{"id":7,"type":111,"x":10,"y":20,"hp":50,"exists":true,"isVisible":false}],"repeated_target_coords":[{"x":10,"y":20,"n":2}],"match_end_events":0,"unit_commands":1}'
) | Set-Content -LiteralPath $winLog -Encoding utf8
$winOut = & pwsh -NoProfile -File $analyze -BridgeLog $winLog -LastFrames 100 2>&1 | Out-String
Assert-True ($LASTEXITCODE -eq 0) "window fixture exit 0"
Assert-True ($winOut -match "AttackMove=1") "window excludes early AttackMove=50"
Assert-True ($winOut -match "visible=False") "window sample shows isVisible=false"

Remove-Item -LiteralPath $emptyDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $stallDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $endDir -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $winDir -Recurse -Force -ErrorAction SilentlyContinue

if ($failed -gt 0) {
    Write-Host "FAILED $failed EndgameStall smoke test(s)" -ForegroundColor Red
    exit 1
}
Write-Host "All EndgameStall smoke tests passed" -ForegroundColor Green
exit 0
