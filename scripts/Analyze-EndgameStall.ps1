<#
.SYNOPSIS
  Offline diagnosis of last-enemy-building / MATCH_ENDED stall from bridge.log.

.DESCRIPTION
  Parses JSON lines in a native bridge.log. Uses a frame window derived from
  -LastMinutes at 24 fps (bridge.log has no wall-clock timestamps). Reports
  Attack/Move/RightClick rates, repeated target coords, enemy building samples
  from jbwapi_endgame_diag (or heuristic from other stages), and whether
  match-end stages appear.

  Does not launch StarCraft, the native bridge, or PurpleWave.

.NOTES
  Exit 0 = analysis completed (even when stall indicators are present).
  Exit 1 = log missing / unreadable. Exit 2 = no usable JSON lines.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true, Position = 0)]
    [string]$BridgeLog,

    # Approximate wall-clock window; converted to frames at 24 fps.
    [ValidateRange(1, 180)]
    [int]$LastMinutes = 5,

    # Override frame window (takes precedence over -LastMinutes).
    [ValidateRange(1, 1000000)]
    [int]$LastFrames = 0,

    # Optional machine-readable summary path.
    [string]$OutputJson = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function Write-ErrExit {
    param([int]$Code, [string]$Message)
    [Console]::Error.WriteLine($Message)
    exit $Code
}

if (-not (Test-Path -LiteralPath $BridgeLog -PathType Leaf)) {
    Write-ErrExit -Code 1 -Message "bridge.log not found: $BridgeLog"
}

$fps = 24
$windowFrames = if ($LastFrames -gt 0) { $LastFrames } else { $LastMinutes * 60 * $fps }

$lines = Get-Content -LiteralPath $BridgeLog -Encoding utf8
if ($null -eq $lines) { $lines = @() }
if ($lines -isnot [System.Array]) { $lines = @($lines) }

$objects = [System.Collections.Generic.List[object]]::new()
$maxFrame = -1
$parseErrors = 0
$lineNumber = 0
foreach ($raw in $lines) {
    $lineNumber++
    if ([string]::IsNullOrWhiteSpace($raw)) { continue }
    try {
        $obj = $raw | ConvertFrom-Json -ErrorAction Stop
    }
    catch {
        $parseErrors++
        continue
    }
    $frame = -1
    if ($null -ne $obj.PSObject.Properties["frame"]) {
        try { $frame = [int]$obj.frame } catch { $frame = -1 }
    }
    elseif ($null -ne $obj.PSObject.Properties["command_frame"]) {
        try { $frame = [int]$obj.command_frame } catch { $frame = -1 }
    }
    if ($frame -gt $maxFrame) { $maxFrame = $frame }
    $objects.Add([pscustomobject]@{ Frame = $frame; Obj = $obj; Line = $lineNumber })
}

if ($objects.Count -eq 0) {
    Write-ErrExit -Code 2 -Message "No usable JSON lines in $BridgeLog (parseErrors=$parseErrors)"
}

$minFrame = if ($maxFrame -ge 0) { [Math]::Max(0, $maxFrame - $windowFrames) } else { 0 }

function Test-InWindow {
    param([int]$Frame)
    if ($maxFrame -lt 0) { return $true }
    if ($Frame -lt 0) { return $true }  # undated stages (match_end) always included
    return ($Frame -ge $minFrame -and $Frame -le $maxFrame)
}

$attackMove = 0
$attackUnit = 0
$moveN = 0
$rcPos = 0
$rcUnit = 0
$sentinelXy = 0
$packetRc = 0
$packetTargeted = 0
$enemyBuildingLast = $null
$enemySamples = [System.Collections.Generic.List[object]]::new()
$coordCounts = @{}
$matchEndStages = [System.Collections.Generic.List[string]]::new()
$matchEndPublished = $false
$matchEndRaw = $false
$endgameDiagCount = 0
$cmdDetailMove = 0
$packetsSubmitted = 0
$unitCmdResultFrames = 0
$dedupedSum = 0
$ingressSum = 0
$encodedSum = 0
$selectGroupsSum = 0
$revisionSeen = $null

foreach ($row in $objects) {
    if (-not (Test-InWindow -Frame $row.Frame)) { continue }
    $o = $row.Obj
    $stage = $null
    if ($null -ne $o.PSObject.Properties["stage"]) { $stage = [string]$o.stage }
    if ($null -eq $revisionSeen -and $null -ne $o.PSObject.Properties["revision"]) {
        $revisionSeen = [string]$o.revision
    }

    if ($stage -eq "jbwapi_endgame_diag") {
        $endgameDiagCount++
        if ($null -ne $o.PSObject.Properties["attack_move"]) { $attackMove += [int]$o.attack_move }
        if ($null -ne $o.PSObject.Properties["attack_unit"]) { $attackUnit += [int]$o.attack_unit }
        if ($null -ne $o.PSObject.Properties["move"]) { $moveN += [int]$o.move }
        if ($null -ne $o.PSObject.Properties["right_click_pos"]) { $rcPos += [int]$o.right_click_pos }
        if ($null -ne $o.PSObject.Properties["right_click_unit"]) { $rcUnit += [int]$o.right_click_unit }
        if ($null -ne $o.PSObject.Properties["sentinel_xy"]) { $sentinelXy += [int]$o.sentinel_xy }
        if ($null -ne $o.PSObject.Properties["enemy_buildings"]) {
            $enemyBuildingLast = [pscustomobject]@{
                Frame = $row.Frame
                Count = [int]$o.enemy_buildings
            }
        }
        if ($null -ne $o.PSObject.Properties["enemy_building_samples"] -and $o.enemy_building_samples) {
            foreach ($sample in @($o.enemy_building_samples)) {
                $enemySamples.Add($sample)
            }
        }
        if ($null -ne $o.PSObject.Properties["repeated_target_coords"] -and $o.repeated_target_coords) {
            foreach ($rep in @($o.repeated_target_coords)) {
                $k = "{0},{1}" -f $rep.x, $rep.y
                if (-not $coordCounts.ContainsKey($k)) { $coordCounts[$k] = 0 }
                $coordCounts[$k] += [int]$rep.n
            }
        }
        if ($null -ne $o.PSObject.Properties["match_end_events"] -and [int]$o.match_end_events -gt 0) {
            $matchEndStages.Add("jbwapi_endgame_diag.match_end_events@$($row.Frame)")
        }
    }
    elseif ($stage -eq "jbwapi_client_cmd_detail") {
        $kind = $null
        if ($null -ne $o.PSObject.Properties["kind"]) { $kind = [string]$o.kind }
        $uct = -1
        if ($null -ne $o.PSObject.Properties["uct"]) { $uct = [int]$o.uct }
        # UCT: Attack_Move=0 Attack_Unit=1 Move=10 Right_Click_Position=30 Right_Click_Unit=31
        if ($uct -eq 0) { $attackMove++ }
        elseif ($uct -eq 1) { $attackUnit++ }
        elseif ($uct -eq 10 -or $kind -eq "move") { $moveN++; $cmdDetailMove++ }
        elseif ($uct -eq 30) { $rcPos++ }
        elseif ($uct -eq 31) { $rcUnit++ }
        if ($null -ne $o.PSObject.Properties["x"] -and $null -ne $o.PSObject.Properties["y"]) {
            $x = [int]$o.x; $y = [int]$o.y
            if ($x -ge 32000 -or $y -ge 32000 -or $x -lt 0 -or $y -lt 0) { $sentinelXy++ }
            $k = "$x,$y"
            if (-not $coordCounts.ContainsKey($k)) { $coordCounts[$k] = 0 }
            $coordCounts[$k]++
        }
    }
    elseif ($stage -eq "jbwapi_unit_commands_result") {
        $unitCmdResultFrames++
        if ($null -ne $o.PSObject.Properties["packets_submitted"]) {
            $packetsSubmitted += [int]$o.packets_submitted
        }
        if ($null -ne $o.PSObject.Properties["deduped"]) {
            $dedupedSum += [int]$o.deduped
        }
        if ($null -ne $o.PSObject.Properties["ingress"]) {
            $ingressSum += [int]$o.ingress
        }
        if ($null -ne $o.PSObject.Properties["encoded"]) {
            $encodedSum += [int]$o.encoded
        }
        if ($null -ne $o.PSObject.Properties["select_groups"]) {
            $selectGroupsSum += [int]$o.select_groups
        }
    }
    elseif ($stage -eq "jbwapi_match_end_published") {
        $matchEndPublished = $true
        $matchEndStages.Add("jbwapi_match_end_published")
    }
    elseif ($stage -eq "match_end") {
        $matchEndRaw = $true
        $matchEndStages.Add("match_end")
    }

    # Packet hex heuristic (SCR remap): 0x60 ← legacy 0x14 RC, 0x61 ← legacy 0x15 order.
    if ($null -ne $o.PSObject.Properties["packet_hex"] -and $null -ne $o.PSObject.Properties["submitted"]) {
        $hex = [string]$o.packet_hex
        if ($hex.StartsWith("60")) { $packetRc++ }
        elseif ($hex.StartsWith("61")) { $packetTargeted++ }
    }
}

$repeatedTop = @(
    $coordCounts.GetEnumerator() |
        Sort-Object -Property Value -Descending |
        Select-Object -First 8 |
        ForEach-Object {
            $parts = $_.Key.Split(',')
            [pscustomobject]@{ x = [int]$parts[0]; y = [int]$parts[1]; n = [int]$_.Value }
        }
)

$windowMinutesApprox = [Math]::Round($windowFrames / ($fps * 60.0), 2)
$summary = [ordered]@{
    bridgeLog              = (Resolve-Path -LiteralPath $BridgeLog).Path
    maxFrame               = $maxFrame
    minFrame               = $minFrame
    windowFrames           = $windowFrames
    windowMinutesApprox    = $windowMinutesApprox
    fpsAssumed             = $fps
    parseErrors            = $parseErrors
    endgameDiagLines       = $endgameDiagCount
    rates                  = [ordered]@{
        attack_move        = $attackMove
        attack_unit        = $attackUnit
        move               = $moveN
        right_click_pos    = $rcPos
        right_click_unit   = $rcUnit
        sentinel_xy        = $sentinelXy
        packet_rc_0x60     = $packetRc
        packet_targeted_0x61 = $packetTargeted
        cmd_detail_move    = $cmdDetailMove
        packets_submitted  = $packetsSubmitted
        unit_cmd_result_n  = $unitCmdResultFrames
        ingress_sum        = $ingressSum
        encoded_sum        = $encodedSum
        deduped_sum        = $dedupedSum
        select_groups_sum  = $selectGroupsSum
    }
    revision               = $revisionSeen
    repeatedTargetCoords   = $repeatedTop
    enemyBuildingsLast     = $enemyBuildingLast
    enemyBuildingSamples   = @($enemySamples | Select-Object -Last 8)
    matchEnd               = [ordered]@{
        jbwapi_match_end_published = $matchEndPublished
        match_end_stage            = $matchEndRaw
        stages                     = @($matchEndStages)
        reached                    = ($matchEndPublished -or $matchEndRaw)
    }
    stallHints             = [System.Collections.Generic.List[string]]::new()
}

if ($null -ne $enemyBuildingLast -and $enemyBuildingLast.Count -gt 0 -and -not $summary.matchEnd.reached) {
    [void]$summary.stallHints.Add("enemy_buildings_remain_without_match_end")
}
if ($sentinelXy -gt 0) {
    [void]$summary.stallHints.Add("sentinel_xy_present")
}
if (($attackMove + $attackUnit) -eq 0 -and $null -ne $enemyBuildingLast -and $enemyBuildingLast.Count -gt 0) {
    [void]$summary.stallHints.Add("enemy_buildings_but_no_attack_cmds_in_window")
}
if ($endgameDiagCount -eq 0) {
    [void]$summary.stallHints.Add("no_jbwapi_endgame_diag_in_window_use_older_log_stages")
}
if ($ingressSum -ge 100 -and $dedupedSum -eq 0 -and $unitCmdResultFrames -gt 0) {
    [void]$summary.stallHints.Add("high_ingress_but_deduped_sum_zero_check_revision_or_volatile_fp")
}
if ($revisionSeen -and ($revisionSeen -notmatch "dedup")) {
    [void]$summary.stallHints.Add("revision_lacks_dedup_token_stale_dll?")
}

Write-Host "Analyze-EndgameStall"
Write-Host ("  log: {0}" -f $summary.bridgeLog)
Write-Host ("  revision: {0}" -f $(if ($revisionSeen) { $revisionSeen } else { "<none>" }))
Write-Host ("  frame window: [{0} .. {1}] (~{2} min at {3} fps)" -f $minFrame, $maxFrame, $windowMinutesApprox, $fps)
Write-Host ("  rates: AttackMove={0} AttackUnit={1} Move={2} RC_Pos={3} RC_Unit={4} sentinel_xy={5}" -f `
        $attackMove, $attackUnit, $moveN, $rcPos, $rcUnit, $sentinelXy)
Write-Host ("  packets: RC(0x60)={0} targeted(0x61)={1} submitted_sum={2} endgame_diag_lines={3}" -f `
        $packetRc, $packetTargeted, $packetsSubmitted, $endgameDiagCount)
Write-Host ("  unit_cmd_result: frames={0} ingress_sum={1} encoded_sum={2} deduped_sum={3} select_groups_sum={4}" -f `
        $unitCmdResultFrames, $ingressSum, $encodedSum, $dedupedSum, $selectGroupsSum)
if ($ingressSum -gt 0) {
    $dedupPct = [Math]::Round(100.0 * $dedupedSum / $ingressSum, 1)
    $submitPerIngress = [Math]::Round(($packetsSubmitted * 1.0) / $ingressSum, 3)
    Write-Host ("  dedup_ratio: deduped/ingress={0}%  packets_submitted/ingress={1}" -f $dedupPct, $submitPerIngress)
}
if ($null -ne $enemyBuildingLast) {
    Write-Host ("  enemy_buildings(last diag)={0} @ frame {1}" -f $enemyBuildingLast.Count, $enemyBuildingLast.Frame)
}
else {
    Write-Host "  enemy_buildings(last diag)=<none>"
}
if ($enemySamples.Count -gt 0) {
    $lastSamples = @($enemySamples | Select-Object -Last 4)
    foreach ($s in $lastSamples) {
        $vis = $null
        if ($null -ne $s.PSObject.Properties["isVisible"]) { $vis = $s.isVisible }
        Write-Host ("    building id={0} type={1} xy=({2},{3}) hp={4} visible={5}" -f `
                $s.id, $s.type, $s.x, $s.y, $s.hp, $vis)
    }
}
if ($repeatedTop.Count -gt 0) {
    Write-Host "  repeated target coords:"
    foreach ($r in $repeatedTop) {
        Write-Host ("    ({0},{1}) n={2}" -f $r.x, $r.y, $r.n)
    }
}
Write-Host ("  MATCH_ENDED path: published={0} match_end={1} reached={2}" -f `
        $matchEndPublished, $matchEndRaw, $summary.matchEnd.reached)
if ($summary.stallHints.Count -gt 0) {
    Write-Host ("  stall hints: {0}" -f ($summary.stallHints -join "; "))
}
else {
    Write-Host "  stall hints: (none)"
}

if ($OutputJson) {
    $dir = Split-Path -Parent $OutputJson
    if ($dir -and -not (Test-Path -LiteralPath $dir)) {
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
    }
    ($summary | ConvertTo-Json -Depth 8) | Set-Content -LiteralPath $OutputJson -Encoding utf8
    Write-Host ("  wrote {0}" -f $OutputJson)
}

exit 0
