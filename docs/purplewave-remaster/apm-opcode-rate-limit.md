# APM opcode rate-limit (rc6)

Revision: `jbwapi_server_v2_rc6_apm_rate_limit`

After #16 stable-fp dedup, live stream still ~9k packets/min. Top submitted kinds: Select 50%, Move/RC_Position 32%, mineral RC 9%, Rally 5%, Attack_Unit 3%.

## Changes

- Dedup window default **48** frames (was 12) for non-combat hot / macro
- Per-unit hot rate-limit **24** frames for Gather/Follow/Rally/Repair (macro hot)
- **Combat micro** (`Attack_Unit` / `Attack_Move` / `Move` / `Right_Click_*` / `Stop` / `Hold_Position` / `Patrol`): `combat_dedup_window_frames=6`, `combat_hot_rate_limit_frames=2`; type change or unit-target change bypasses combat hot rate
- Train/Build/Upgrade/Research/Morph/Cancel not rate-limited
- `bridge.log` initializing line logs both macro and combat windows; `log_verbosity` 0/1/2; rotate at `log_max_kb` (default 8192)
- Tunables in `bridge.ini` `[pluto]`: `dedup_window_frames`, `hot_rate_limit_frames`, `combat_dedup_window_frames`, `combat_hot_rate_limit_frames`, `log_verbosity`, `log_max_kb`

Offline: `jbwapi-unit-commands-test`, `command-dedup-rate-stress`, `combat-micro-rate-window` cover rate-limit + combat kite + production exemption.
