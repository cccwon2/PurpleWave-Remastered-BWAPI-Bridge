#pragma once
// jbwapi_unit_commands: encode BWAPIC::UnitCommand (JBWAPI client ingress) into
// classic 1.16.1 legacy packets. Bridge feeds those to translate_commands() then
// scr::send_command() — same path as scripted_opening.
//
// Pure C++ (no Windows). Unit refs use BWAPI id + 1 (0 = null), matching
// opening/encode.h. Type-dependent special cases (Carrier/Reaver/Train morph)
// use optional unitType / targetType from GameData.units[].type.
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace jbwapi_cmds {

// Mirror of BWAPI::UnitCommandTypes::Enum (vendor UnitCommandType.h).
namespace UCT {
enum : int {
  Attack_Move = 0,
  Attack_Unit,
  Build,
  Build_Addon,
  Train,
  Morph,
  Research,
  Upgrade,
  Set_Rally_Position,
  Set_Rally_Unit,
  Move,
  Patrol,
  Hold_Position,
  Stop,
  Follow,
  Gather,
  Return_Cargo,
  Repair,
  Burrow,
  Unburrow,
  Cloak,
  Decloak,
  Siege,
  Unsiege,
  Lift,
  Land,
  Load,
  Unload,
  Unload_All,
  Unload_All_Position,
  Right_Click_Position,
  Right_Click_Unit,
  Halt_Construction,
  Cancel_Construction,
  Cancel_Addon,
  Cancel_Train,
  Cancel_Train_Slot,
  Cancel_Morph,
  Cancel_Research,
  Cancel_Upgrade,
  Use_Tech,
  Use_Tech_Position,
  Use_Tech_Unit,
  Place_COP,
  None,
  Unknown
};
}

// BWAPI Orders::Enum ids used as 0x15 order bytes / 0x0c raceDependant.
// Values verified against vendor BWAPI 4.4 Order.h (contiguous Enum).
namespace Ord {
enum : int {
  // Idle / standby (BWAPI Orders::Enum contiguous from Die=0).
  Stop = 1,
  Guard = 2,
  PlayerGuard = 3,
  Move = 6,
  Attack1 = 8,
  AttackUnit = 10,
  AttackMove = 14,
  TowerAttack = 19,
  DroneStartBuild = 25,
  CastInfestation = 27,
  PlaceBuilding = 30,
  PlaceProtossBuilding = 31,
  Repair = 34,
  PlaceAddon = 36,
  RallyPointUnit = 39,
  RallyPointTile = 40,
  BuildNydusExit = 46,
  Follow = 49,
  CarrierAttack = 53,
  ReaverAttack = 59,
  BuildingLand = 71,
  Harvest1 = 79,
  PickupTransport = 94,
  PickupBunker = 95,
  ArchonWarp = 105,
  MoveUnload = 112,
  FireYamatoGun = 113,
  CastLockdown = 115,
  CastDarkSwarm = 119,
  CastParasite = 120,
  CastSpawnBroodlings = 121,
  CastEMPShockwave = 122,
  NukePaint = 126,
  PlaceMine = 132,
  CastRecall = 137,
  CastScannerSweep = 139,
  CastDefensiveMatrix = 141,
  CastPsionicStorm = 142,
  CastIrradiate = 143,
  CastPlague = 144,
  CastConsume = 145,
  CastEnsnare = 146,
  CastStasisField = 147,
  CastHallucination = 148,
  Patrol = 152,
  CTFCOP2 = 155,
  MedicHeal = 176,
  HealMove = 177,
  CastRestoration = 180,
  CastDisruptionWeb = 181,
  CastMindControl = 182,
  DarkArchonMeld = 183,
  CastFeedback = 184,
  CastOpticalFlare = 185,
  CastMaelstrom = 186,
  None = 189
};
}

// Common BWAPI UnitTypes::Enum ids used for special cases.
// Values verified against vendor BWAPI 4.4 UnitType.h (contiguous Enum).
namespace UT {
enum : int {
  Terran_Marine = 0,
  Terran_Vulture = 2,
  Terran_SCV = 7,
  Terran_Dropship = 11,
  Terran_Comsat_Station = 107,
  Terran_Nuclear_Silo = 108,
  Terran_Refinery = 110,
  Terran_Control_Tower = 115,
  Terran_Covert_Ops = 117,
  Terran_Physics_Lab = 118,
  Terran_Machine_Shop = 120,
  Terran_Reactor = 121,       // BWAPI name Unused_Terran2; Addon flag set
  Terran_Bunker = 125,
  Zerg_Larva = 35,
  Zerg_Zergling = 37,
  Zerg_Hydralisk = 38,
  Zerg_Overlord = 42,
  Zerg_Mutalisk = 43,
  Zerg_Infested_Terran = 50,  // not 40 (Broodling)
  Hero_Yggdrasill = 57,       // Overlord hero; not a building id
  Protoss_Probe = 64,
  Protoss_Shuttle = 69,
  Protoss_Carrier = 72,       // not 71 (Arbiter)
  Protoss_Interceptor = 73,
  Hero_Warbringer = 81,
  Hero_Gantrithor = 82,       // not 73 (Interceptor)
  Protoss_Reaver = 83,
  Protoss_Scarab = 85,
  Zerg_Hatchery = 131,
  Zerg_Lair = 132,
  Zerg_Nydus_Canal = 134,     // not 136 (Defiler_Mound)
  Zerg_Spire = 141,
  Zerg_Creep_Colony = 143,
  Zerg_Extractor = 149,
  Protoss_Assimilator = 157,
  None = 228
};
}

// Common TechTypes::Enum for Use_Tech*. Verified against TechType.h.
namespace Tech {
enum : int {
  Stim_Packs = 0,
  Lockdown = 1,
  EMP_Shockwave = 2,
  Spider_Mines = 3,
  Scanner_Sweep = 4,
  Tank_Siege_Mode = 5,
  Defensive_Matrix = 6,
  Irradiate = 7,
  Yamato_Gun = 8,
  Cloaking_Field = 9,         // not Personnel_Cloaking
  Personnel_Cloaking = 10,    // not Cloaking_Field
  Burrowing = 11,
  Infestation = 12,
  Spawn_Broodlings = 13,
  Dark_Swarm = 14,
  Plague = 15,
  Consume = 16,
  Ensnare = 17,
  Parasite = 18,
  Psionic_Storm = 19,
  Hallucination = 20,
  Recall = 21,
  Stasis_Field = 22,
  Archon_Warp = 23,           // not 14 (Dark_Swarm)
  Restoration = 24,
  Disruption_Web = 25,
  Mind_Control = 27,
  Dark_Archon_Meld = 28,      // not 15 (Plague)
  Feedback = 29,
  Optical_Flare = 30,
  Maelstrom = 31,
  Healing = 34,
  Nuclear_Strike = 45
};
}

struct Cmd {
  int type = UCT::None;       // UnitCommandTypes
  int unitIndex = -1;         // BWAPI unit id
  int targetIndex = -1;       // BWAPI unit id or -1
  int x = 0;
  int y = 0;
  int extra = 0;
  int unitType = -1;          // GameData.units[unitIndex].type; -1 if unknown
  int targetType = -1;        // GameData.units[targetIndex].type; -1 if unknown
  int selfRace = 1;           // BWAPI Races: Zerg=0 Terran=1 Protoss=2 (build order byte)
  // Snapshot of the issuing unit at ingress (for idle re-engage bypass).
  // Defaults leave offline encode paths unchanged (no idle bypass).
  bool unitIdle = false;      // GameData.units[unitIndex].isIdle
  int unitOrder = -1;         // GameData.units[unitIndex].order; -1 if unknown
};

// JBWAPI UnitCommand defaults x/y to Position.None (32000, 32032) for
// unit-targeted commands (Right_Click_Unit, Gather, Attack_Unit, …). Classic
// BWAPI/SCR packets need the target's pixel coords — Pluto's own AI path
// always fills them. Sentinel Positions (x>=32000 or y>=32000 or <0):
//   Invalid=(32000,32000) None=(32000,32032) Unknown=(32000,32064).
inline bool is_bwapi_position_sentinel(int x, int y) {
  return x >= 32000 || y >= 32000 || x < 0 || y < 0;
}

// BWAPI TilePosition sentinels (Build / Build_Addon / Land / Place_COP).
// None/Invalid/Unknown are all (1000, 1000); valid map tiles are 0..255.
inline bool is_bwapi_tile_sentinel(int x, int y) {
  return x < 0 || y < 0 || x >= 1000 || y >= 1000;
}

// 0x0c place/land packets carry TilePosition (not pixel Position).
inline bool is_tile_coordinate_uct(int type) {
  return type == UCT::Build || type == UCT::Build_Addon || type == UCT::Land
      || type == UCT::Place_COP;
}

// When the client left sentinel coords but named a target unit, copy that
// unit's Snapshot position into the command. Returns true if patched.
inline bool fill_target_position_if_sentinel(Cmd& c, int target_pos_x, int target_pos_y) {
  if (c.targetIndex < 0 || !is_bwapi_position_sentinel(c.x, c.y)) return false;
  if (target_pos_x < 0 || target_pos_y < 0 || target_pos_x >= 32000 || target_pos_y >= 32000)
    return false;
  c.x = target_pos_x;
  c.y = target_pos_y;
  return true;
}

// True when encode_legacy embeds c.x/c.y into a legacy 0x14 / 0x15 / 0x0c
// packet (translated to Remaster 0x60 / 0x61 / place-building). Train/Stop/
// Hold/etc. ignore Cmd x/y even when the client left Position.None.
inline bool command_packet_includes_xy(int type) {
  switch (type) {
    case UCT::Attack_Move:
    case UCT::Attack_Unit:
    case UCT::Build:
    case UCT::Build_Addon:
    case UCT::Set_Rally_Position:
    case UCT::Set_Rally_Unit:
    case UCT::Move:
    case UCT::Patrol:
    case UCT::Follow:
    case UCT::Gather:
    case UCT::Repair:
    case UCT::Land:
    case UCT::Load:
    case UCT::Unload_All:
    case UCT::Unload_All_Position:
    case UCT::Right_Click_Position:
    case UCT::Right_Click_Unit:
    case UCT::Use_Tech_Position:
    case UCT::Use_Tech_Unit:
    case UCT::Place_COP:
      return true;
    default:
      return false;
  }
}

// After fill_target_position_if_sentinel: still-sentinel xy that would be
// written into SCR packets. Drop rather than submit — Remaster historically
// ignored bad RC targets (idle-probe loop) or treated sentinel pixels as a
// far/off-map edge (endgame Attack/Move spam). Train-like cmds are exempt.
// Bunker Unload_All encodes 0x28 (no xy) even when Cmd still holds None.
// Build/Land/Place_COP use TilePosition sentinels (1000,1000), not pixels.
inline bool should_filter_sentinel_xy(const Cmd& c) {
  if (c.type == UCT::Unload_All && c.unitType == UT::Terran_Bunker) return false;
  if (!command_packet_includes_xy(c.type)) return false;
  if (is_tile_coordinate_uct(c.type)) return is_bwapi_tile_sentinel(c.x, c.y);
  return is_bwapi_position_sentinel(c.x, c.y);
}

inline void put16(std::vector<uint8_t>& b, int v) {
  b.push_back(static_cast<uint8_t>(v & 0xff));
  b.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
}

inline bool encodable_id(int id) { return id >= 0 && id < 0xffff; }

inline void select_one(std::vector<uint8_t>& b, int unit_id) {
  b.push_back(0x09);
  b.push_back(1);
  put16(b, unit_id + 1);
}

inline void select_two(std::vector<uint8_t>& b, int a, int b_id) {
  b.push_back(0x09);
  b.push_back(2);
  put16(b, a + 1);
  put16(b, b_id + 1);
}

// Classic / Remaster selection cap (legacy 0x09..0x0b count byte ≤ 12).
inline constexpr int kMaxSelectGroup = 12;

inline void select_n(std::vector<uint8_t>& b, const int* unit_ids, int n) {
  if (n <= 0 || n > kMaxSelectGroup || !unit_ids) return;
  b.push_back(0x09);
  b.push_back(static_cast<uint8_t>(n));
  for (int i = 0; i < n; ++i) put16(b, unit_ids[i] + 1);
}

// Move / AttackMove / AttackUnit / RightClick — safe to share one Select+Command.
inline bool is_batchable_command(int type) {
  switch (type) {
    case UCT::Move:
    case UCT::Attack_Move:
    case UCT::Attack_Unit:
    case UCT::Right_Click_Position:
    case UCT::Right_Click_Unit:
      return true;
    default:
      return false;
  }
}

// Split Select prefix (0x09..0x0b) from encode_legacy output → action bytes only.
inline bool split_select_action(const std::vector<uint8_t>& legacy, std::vector<uint8_t>& action,
                                int& select_count) {
  action.clear();
  select_count = 0;
  if (legacy.size() < 2 || legacy[0] < 0x09 || legacy[0] > 0x0b) return false;
  select_count = legacy[1];
  if (select_count < 1 || select_count > kMaxSelectGroup) return false;
  const size_t prefix = 2 + static_cast<size_t>(select_count) * 2;
  if (legacy.size() < prefix) return false;
  action.assign(legacy.begin() + prefix, legacy.end());
  return !action.empty();
}

// Drop identical *intent* for the same unit within the last N frames.
// Default N=48 (~2s at 24 fps): after stable-fp, PW still re-issues every
// frame; a half-second window still left ~9k bridge packets/min. Wider
// window keeps stable orders quiet. Build/Build_Addon use the short combat_*
// windows below (not this macro 48f) so Move→Build / Build retries stay live.
inline constexpr int kDefaultDedupFrames = 48;
// Min frames between *any* hot (Move/Attack/RC/Rally/Gather/…) submit for
// the same unit, even when the fingerprint changes (cross-tile micro /
// rally thrash). ~1 Hz per unit at 24 fps → hundreds–low thousands APM
// with typical army sizes. Train/Upgrade/Research/Morph/Cancel stay off this
// path (see is_rate_limited_uct). Build/Build_Addon use short combat_* hot.
inline constexpr int kDefaultHotRateLimitFrames = 24;
// Short identical-intent window for combat micro (Zealot/Dragoon kite),
// worker re-engage (Gather/Return_Cargo after Build), and Build/Build_Addon
// after Move/Gather: type changes and Build tile/type changes every 1–10
// frames must not stick behind the 48f macro dedup. Other hot UCTs
// (Rally/Follow/Repair) keep kDefaultDedupFrames.
inline constexpr int kDefaultCombatDedupFrames = 6;
// Short hot min-interval (combat + Gather/Return_Cargo + Build/Build_Addon).
// Same-type same-target / same-tile Build spam still throttled; type changes,
// unit-target retargets, and Build tile/building-type changes always pass
// (see should_rate_limit).
inline constexpr int kDefaultCombatHotRateLimitFrames = 2;
// Ground-order dedup grid. 32px ≈ 1 build tile; absorbs path/micro 1px jitter
// that would otherwise defeat byte-identical fingerprints every frame.
inline constexpr int kDedupTilePixels = 32;

inline int quantize_dedup_tile(int v) {
  return (v / kDedupTilePixels) * kDedupTilePixels;
}

// Hot path = dominant stream opcodes after #16 (Move/RC_Position 0x60,
// mineral RC, RallyPointTile 0x61, Attack_Unit). Train/Upgrade/Research/
// Morph/Cancel stay responsive (not rate-limited). Build/Build_Addon are not
// in this set — they share the shorter combat_* windows via is_combat_micro_uct.
inline bool is_rate_limited_uct(int type) {
  switch (type) {
    case UCT::Attack_Move:
    case UCT::Attack_Unit:
    case UCT::Set_Rally_Position:
    case UCT::Set_Rally_Unit:
    case UCT::Move:
    case UCT::Patrol:
    case UCT::Follow:
    case UCT::Gather:
    case UCT::Repair:
    case UCT::Right_Click_Position:
    case UCT::Right_Click_Unit:
      return true;
    default:
      return false;
  }
}

inline bool is_build_uct(int type) {
  return type == UCT::Build || type == UCT::Build_Addon;
}

// Short dedup/hot windows (combat_* knobs): kite/stutter-step, worker
// re-engage after Build, and Build/Build_Addon after Move/Gather. Stop/Hold
// use short dedup only (not in is_rate_limited_uct); Attack/Move/RC/Patrol/
// Gather/Build use short dedup + hot. Return_Cargo / Build_Addon are not in
// is_rate_limited_uct but still get short windows here so type changes
// (Move→Build, Build→Return_Cargo) pass immediately.
inline bool is_combat_micro_uct(int type) {
  switch (type) {
    case UCT::Attack_Unit:
    case UCT::Attack_Move:
    case UCT::Move:
    case UCT::Right_Click_Unit:
    case UCT::Right_Click_Position:
    case UCT::Stop:
    case UCT::Hold_Position:
    case UCT::Patrol:
    case UCT::Gather:
    case UCT::Return_Cargo:
    case UCT::Build:
    case UCT::Build_Addon:
      return true;
    default:
      return false;
  }
}

inline bool is_unit_targeted_uct(int type) {
  switch (type) {
    case UCT::Attack_Unit:
    case UCT::Set_Rally_Unit:
    case UCT::Follow:
    case UCT::Gather:
    case UCT::Repair:
    case UCT::Load:
    case UCT::Unload:
    case UCT::Right_Click_Unit:
    case UCT::Use_Tech_Unit:
      return true;
    default:
      return false;
  }
}

// Worker re-engage after Build / ResetCollision: SC:R may ignore the first
// Gather / Return_Cargo / Right_Click while the unit is still idle
// (PlayerGuard / Stop / Guard). Bot retries must not be dropped as duplicates.
inline bool is_idle_worker_reengage_uct(int type) {
  switch (type) {
    case UCT::Gather:
    case UCT::Return_Cargo:
    case UCT::Right_Click_Unit:
    case UCT::Right_Click_Position:
      return true;
    default:
      return false;
  }
}

inline bool unit_appears_idle(const Cmd& c) {
  if (c.unitIdle) return true;
  if (c.unitOrder < 0) return false;
  return c.unitOrder == Ord::PlayerGuard || c.unitOrder == Ord::Stop
      || c.unitOrder == Ord::Guard;
}

inline bool should_bypass_filters_for_idle_reengage(const Cmd& c) {
  return is_idle_worker_reengage_uct(c.type) && unit_appears_idle(c);
}

// Dedup fingerprint from encoded action bytes. Submitted packets keep exact
// coords; only the comparison key is stabilized:
//   - unit-targeted (Attack_Unit / Gather / RC_Unit / …): zero xy — live
//     fill_target_position_if_sentinel tracks moving targets every frame and
//     made byte-identical dedup a no-op after PR #11.
//   - pixel ground orders (Move / Attack_Move / RC_Position / …): quantize
//     xy to kDedupTilePixels so sub-tile micro does not re-flood Select+Command.
//   - 0x0c place/land (Build / Build_Addon / Land / Place_COP): keep exact
//     TilePosition — already tile-scale (0..255); 32px quantize collapses a
//     32×32 tile region into one key and falsely dedups adjacent build sites.
inline std::vector<uint8_t> make_dedup_fingerprint(const Cmd& c,
                                                   const std::vector<uint8_t>& action) {
  std::vector<uint8_t> fp = action;
  if (fp.size() < 5) return fp;

  auto put_xy = [&](size_t off, int x, int y) {
    if (fp.size() < off + 4) return;
    fp[off] = static_cast<uint8_t>(x & 0xff);
    fp[off + 1] = static_cast<uint8_t>((x >> 8) & 0xff);
    fp[off + 2] = static_cast<uint8_t>(y & 0xff);
    fp[off + 3] = static_cast<uint8_t>((y >> 8) & 0xff);
  };
  auto quantize_xy = [&](size_t off) {
    put_xy(off, quantize_dedup_tile(c.x), quantize_dedup_tile(c.y));
  };

  // 0x14 right-click (10B) / 0x15 targeted order (11B): [id][x:2][y:2][…]
  if ((fp[0] == 0x14 && fp.size() >= 10) || (fp[0] == 0x15 && fp.size() >= 11)) {
    if (is_unit_targeted_uct(c.type) && c.targetIndex >= 0)
      put_xy(1, 0, 0);
    else if (command_packet_includes_xy(c.type))
      quantize_xy(1);
    return fp;
  }
  // 0x0c place/land: [0x0c][order][x:2][y:2][type:2] — TilePosition, leave exact.
  return fp;
}

struct CommandDeduper {
  int window_frames = kDefaultDedupFrames;
  int hot_rate_limit_frames = kDefaultHotRateLimitFrames;
  int combat_window_frames = kDefaultCombatDedupFrames;
  int combat_hot_rate_limit_frames = kDefaultCombatHotRateLimitFrames;
  struct Entry {
    int frame = -1;
    std::vector<uint8_t> action;  // stabilized fingerprint, not raw packet bytes
  };
  struct HotEntry {
    int frame = -1;
    int uct = UCT::None;
    int target_index = -1;  // unit target when applicable; else -1
    int x = 0;              // exact TilePosition for Build / Build_Addon
    int y = 0;
    int extra = -1;         // building / addon type for Build*
  };
  std::unordered_map<int, Entry> by_unit;
  // Last successfully encoded hot/combat command per unit.
  std::unordered_map<int, HotEntry> last_hot;

  void reset() {
    by_unit.clear();
    last_hot.clear();
  }

  int dedup_window_for(int uct) const {
    return is_combat_micro_uct(uct) ? combat_window_frames : window_frames;
  }

  bool should_drop(int unit_index, int uct, int frame,
                   const std::vector<uint8_t>& action) const {
    const int win = dedup_window_for(uct);
    if (win <= 0 || action.empty()) return false;
    const auto it = by_unit.find(unit_index);
    if (it == by_unit.end()) return false;
    if (it->second.action != action) return false;
    const int dt = frame - it->second.frame;
    return dt >= 0 && dt < win;
  }

  // Drop hot UCTs that already submitted within the applicable rate window,
  // even when the fingerprint changed (path/rally thrash). Short-window UCTs
  // (combat + Gather/Return_Cargo + Build*): type change (Move→Build,
  // Move→Attack_Unit, Build→Gather) or unit-target change always passes.
  // Build/Build_Addon: tile or building-type change also passes. Train /
  // Upgrade / Research never hit this path.
  bool should_rate_limit(int unit_index, int uct, int target_index, int frame,
                         int x = 0, int y = 0, int extra = -1) const {
    const auto it = last_hot.find(unit_index);
    if (it == last_hot.end()) return false;

    if (is_combat_micro_uct(uct)) {
      if (combat_hot_rate_limit_frames <= 0) return false;
      // Type change → admit immediately (Move→Build / kite / Build→Gather).
      if (it->second.uct != uct) return false;
      // Unit-target retarget → admit (swap focus fire / mineral patch).
      if (is_unit_targeted_uct(uct) && it->second.target_index != target_index)
        return false;
      // Build site / building-type change → admit (retry at new tile or type).
      // TilePosition is already tile-scale — compare exact x/y (no 32px quantize).
      if (is_build_uct(uct)) {
        if (x != it->second.x || y != it->second.y || extra != it->second.extra)
          return false;
      }
      const int dt = frame - it->second.frame;
      return dt >= 0 && dt < combat_hot_rate_limit_frames;
    }

    if (hot_rate_limit_frames <= 0 || !is_rate_limited_uct(uct)) return false;
    const int dt = frame - it->second.frame;
    return dt >= 0 && dt < hot_rate_limit_frames;
  }

  void remember(int unit_index, int frame, const std::vector<uint8_t>& action) {
    by_unit[unit_index] = Entry{frame, action};
  }

  void remember_hot(int unit_index, int uct, int target_index, int frame,
                    int x = 0, int y = 0, int extra = -1) {
    if (!is_combat_micro_uct(uct) && !is_rate_limited_uct(uct)) return;
    HotEntry e;
    e.frame = frame;
    e.uct = uct;
    e.target_index = is_unit_targeted_uct(uct) ? target_index : -1;
    if (is_build_uct(uct)) {
      e.x = x;
      e.y = y;
      e.extra = extra;
    }
    last_hot[unit_index] = std::move(e);
  }
};

inline int build_order_byte(int race) {
  if (race == 0) return Ord::DroneStartBuild;
  if (race == 2) return Ord::PlaceProtossBuilding;
  return Ord::PlaceBuilding;
}

inline int race_of_unit_type(int type) {
  // Minimal race table for build/land path when selfRace alone is wrong.
  if (type < 0) return -1;
  if (type >= 0 && type <= 34) return 1;    // Terran units/buildings cluster (approx)
  if (type >= 35 && type <= 62) return 0;   // Zerg
  if (type >= 64 && type <= 105) return 2;  // Protoss
  if (type >= 106 && type <= 130) return 1; // Terran buildings
  if (type >= 131 && type <= 152) return 0; // Zerg buildings
  if (type >= 154 && type <= 175) return 2; // Protoss buildings
  return -1;
}

inline bool is_addon_type(int type) {
  // BWAPI UnitPrototypeFlags::Addon (vendor UnitType.cpp): Comsat, Silo,
  // Control Tower, Covert Ops, Physics Lab, Machine Shop, Unused_Terran2
  // (Reactor). Not Starport(114), Science Facility(116), or Engineering Bay(122).
  return type == UT::Terran_Comsat_Station || type == UT::Terran_Nuclear_Silo
      || type == UT::Terran_Control_Tower || type == UT::Terran_Covert_Ops
      || type == UT::Terran_Physics_Lab || type == UT::Terran_Machine_Shop
      || type == UT::Terran_Reactor;
}

// Mirror of TechType::getOrder() (vendor TechType.cpp techOrders[]).
// Returns Ord::None when the tech is a toggle / merge (no 0x15 order).
inline int tech_order(int tech) {
  switch (tech) {
    case Tech::Lockdown:          return Ord::CastLockdown;
    case Tech::EMP_Shockwave:     return Ord::CastEMPShockwave;
    case Tech::Spider_Mines:      return Ord::PlaceMine;
    case Tech::Scanner_Sweep:     return Ord::CastScannerSweep;
    case Tech::Defensive_Matrix:  return Ord::CastDefensiveMatrix;
    case Tech::Irradiate:         return Ord::CastIrradiate;
    case Tech::Yamato_Gun:        return Ord::FireYamatoGun;
    case Tech::Infestation:       return Ord::CastInfestation;
    case Tech::Spawn_Broodlings:  return Ord::CastSpawnBroodlings;
    case Tech::Dark_Swarm:        return Ord::CastDarkSwarm;
    case Tech::Plague:            return Ord::CastPlague;
    case Tech::Consume:           return Ord::CastConsume;
    case Tech::Ensnare:           return Ord::CastEnsnare;
    case Tech::Parasite:          return Ord::CastParasite;
    case Tech::Psionic_Storm:     return Ord::CastPsionicStorm;
    case Tech::Hallucination:     return Ord::CastHallucination;
    case Tech::Recall:            return Ord::CastRecall;
    case Tech::Stasis_Field:      return Ord::CastStasisField;
    case Tech::Restoration:       return Ord::CastRestoration;
    case Tech::Disruption_Web:    return Ord::CastDisruptionWeb;
    case Tech::Mind_Control:      return Ord::CastMindControl;
    case Tech::Feedback:          return Ord::CastFeedback;
    case Tech::Optical_Flare:     return Ord::CastOpticalFlare;
    case Tech::Maelstrom:         return Ord::CastMaelstrom;
    case Tech::Healing:           return Ord::MedicHeal;
    case Tech::Nuclear_Strike:    return Ord::NukePaint;
    default:                      return Ord::None;
  }
}

inline bool is_building_type(int type) {
  return (type >= 106 && type <= 152) || (type >= 154 && type <= 175);
}

// Gas buildings (ResourceContainer morph-from-geyser). Attack_Unit → RightClick
// engages them on Remaster; OrderTargeted Attack1 can be ignored while units
// path-circle the footprint (live last-Refinery stall).
inline bool is_refinery_type(int type) {
  return type == UT::Terran_Refinery || type == UT::Zerg_Extractor
      || type == UT::Protoss_Assimilator;
}

inline void right_click(std::vector<uint8_t>& b, int x, int y, int target_id,
                        int target_type, bool queued) {
  b.push_back(0x14);
  put16(b, x);
  put16(b, y);
  put16(b, target_id < 0 ? 0 : target_id + 1);
  put16(b, target_type < 0 ? UT::None : target_type);
  b.push_back(queued ? 1 : 0);
}

inline void targeted_order(std::vector<uint8_t>& b, int x, int y, int target_id,
                           int order, bool queued) {
  b.push_back(0x15);
  put16(b, x);
  put16(b, y);
  put16(b, target_id < 0 ? 0 : target_id + 1);
  put16(b, UT::None);
  b.push_back(static_cast<uint8_t>(order));
  b.push_back(queued ? 1 : 0);
}

// Queued bit lives in UnitCommand.extra for some commands; BWAPI packs it as
// (extra & 1) for movement-style commands. Match client UnitCommand::isQueued.
inline bool queued_bit(const Cmd& c) { return (c.extra & 1) != 0; }

// Returns empty vector when the command cannot be encoded (unsupported / bad ids).
// On success: Select (+ optional second select) then action packet(s).
inline std::vector<uint8_t> encode_legacy(const Cmd& c) {
  std::vector<uint8_t> b;
  if (!encodable_id(c.unitIndex)) return b;

  const int ut = c.unitType;
  const int tt = c.targetType;
  const bool q = queued_bit(c);

  // Archon warp / Dark Archon meld: select both units, then merge opcode.
  if (c.type == UCT::Use_Tech_Unit
      && (c.extra == Tech::Archon_Warp || c.extra == Tech::Dark_Archon_Meld)) {
    if (!encodable_id(c.targetIndex)) return {};
    select_two(b, c.unitIndex, c.targetIndex);
    b.push_back(c.extra == Tech::Dark_Archon_Meld ? 0x5a : 0x2a);
    return b;
  }

  select_one(b, c.unitIndex);

  switch (c.type) {
    case UCT::Attack_Move:
      if (ut == UT::Zerg_Infested_Terran)
        targeted_order(b, c.x, c.y, -1, Ord::Attack1, q);
      else
        targeted_order(b, c.x, c.y, -1, Ord::AttackMove, q);
      break;
    case UCT::Attack_Unit: {
      if (!encodable_id(c.targetIndex)) return {};
      // Refinery/Extractor/Assimilator: Remaster engages via 0x14 RightClick with
      // the real target type; 0x15+Attack1 can leave armies circling the building.
      if (is_refinery_type(tt)) {
        right_click(b, c.x, c.y, c.targetIndex, tt, q);
        break;
      }
      int order = Ord::Attack1;
      if (ut == UT::Protoss_Carrier || ut == UT::Hero_Gantrithor) order = Ord::CarrierAttack;
      else if (ut == UT::Protoss_Reaver || ut == UT::Hero_Warbringer) order = Ord::ReaverAttack;
      else if (is_building_type(ut)) order = Ord::TowerAttack;
      targeted_order(b, c.x, c.y, c.targetIndex, order, q);
      break;
    }
    case UCT::Build: {
      const int built = c.extra;
      if (ut == UT::Zerg_Nydus_Canal && built == UT::Zerg_Nydus_Canal) {
        b.push_back(0x0c);
        b.push_back(static_cast<uint8_t>(Ord::BuildNydusExit));
        put16(b, c.x);
        put16(b, c.y);
        put16(b, built);
      } else if (is_addon_type(built)) {
        b.push_back(0x0c);
        b.push_back(static_cast<uint8_t>(Ord::PlaceAddon));
        put16(b, c.x);
        put16(b, c.y);
        put16(b, built);
      } else {
        int race = race_of_unit_type(built);
        if (race < 0) race = c.selfRace;
        b.push_back(0x0c);
        b.push_back(static_cast<uint8_t>(build_order_byte(race)));
        put16(b, c.x);
        put16(b, c.y);
        put16(b, built);
      }
      break;
    }
    case UCT::Build_Addon: {
      // Host tile + (4,1); extra = addon type. x/y from client already set by JBWAPI.
      b.push_back(0x0c);
      b.push_back(static_cast<uint8_t>(Ord::PlaceAddon));
      put16(b, c.x);
      put16(b, c.y);
      put16(b, c.extra);
      break;
    }
    case UCT::Train: {
      const int trained = c.extra;
      if (ut == UT::Zerg_Larva || ut == UT::Zerg_Mutalisk || ut == UT::Zerg_Hydralisk) {
        b.push_back(0x23);
        put16(b, trained);
      } else if (ut == UT::Zerg_Hatchery || ut == UT::Zerg_Lair || ut == UT::Zerg_Spire
                 || ut == UT::Zerg_Creep_Colony) {
        b.push_back(0x35);
        put16(b, trained);
      } else if (trained == UT::Protoss_Interceptor || trained == UT::Protoss_Scarab
                 || ut == UT::Protoss_Carrier || ut == UT::Hero_Gantrithor
                 || ut == UT::Protoss_Reaver || ut == UT::Hero_Warbringer) {
        // Remaster TrainFighter (0x27): no unit-type payload. Won's bridge.log
        // showed 546× packet 1f4900 = Train 0x1F + le16 type 73 (Interceptor);
        // generic Train is ignored for fighters — Carriers over enemy with
        // zero Interceptors. Scarab same shape (0x1F + type 85 → 0x27).
        b.push_back(0x27);
      } else {
        b.push_back(0x1f);
        put16(b, trained);
      }
      break;
    }
    case UCT::Morph: {
      if (is_building_type(c.extra)) {
        b.push_back(0x35);
        put16(b, c.extra);
      } else {
        b.push_back(0x23);
        put16(b, c.extra);
      }
      break;
    }
    case UCT::Research:
      b.push_back(0x30);
      b.push_back(static_cast<uint8_t>(c.extra));
      break;
    case UCT::Upgrade:
      b.push_back(0x32);
      b.push_back(static_cast<uint8_t>(c.extra));
      break;
    case UCT::Set_Rally_Position:
      targeted_order(b, c.x, c.y, -1, Ord::RallyPointTile, false);
      break;
    case UCT::Set_Rally_Unit:
      if (!encodable_id(c.targetIndex)) return {};
      targeted_order(b, c.x, c.y, c.targetIndex, Ord::RallyPointUnit, false);
      break;
    case UCT::Move:
      // Remaster SCR: Pluto opening encode uses 0x14 ground right-click for Move
      // (null target, type None). 0x15+Orders::Move does not drive workers to
      // build/scout tiles — Live C pylon builder / natural probe stall after
      // gather RC-fix. Keep Attack_Move as 0x15 AttackMove.
      right_click(b, c.x, c.y, -1, UT::None, q);
      break;
    case UCT::Patrol:
      targeted_order(b, c.x, c.y, -1, Ord::Patrol, q);
      break;
    case UCT::Hold_Position:
      b.push_back(0x2b);
      b.push_back(q ? 1 : 0);
      break;
    case UCT::Stop:
      if (ut == UT::Protoss_Reaver || ut == UT::Hero_Warbringer) b.push_back(0x1c);
      else if (ut == UT::Protoss_Carrier || ut == UT::Hero_Gantrithor) b.push_back(0x1b);
      else {
        b.push_back(0x1a);
        b.push_back(q ? 1 : 0);
      }
      break;
    case UCT::Follow:
      if (!encodable_id(c.targetIndex)) return {};
      targeted_order(b, c.x, c.y, c.targetIndex, Ord::Follow, q);
      break;
    case UCT::Gather:
      if (!encodable_id(c.targetIndex)) return {};
      targeted_order(b, c.x, c.y, c.targetIndex, Ord::Harvest1, q);
      break;
    case UCT::Return_Cargo:
      b.push_back(0x1e);
      b.push_back(q ? 1 : 0);
      break;
    case UCT::Repair:
      if (!encodable_id(c.targetIndex)) return {};
      targeted_order(b, c.x, c.y, c.targetIndex, Ord::Repair, q);
      break;
    case UCT::Burrow:
      b.push_back(0x2c);
      b.push_back(0);
      break;
    case UCT::Unburrow:
      b.push_back(0x2d);
      b.push_back(0);
      break;
    case UCT::Cloak:
      b.push_back(0x21);
      b.push_back(0);
      break;
    case UCT::Decloak:
      b.push_back(0x22);
      b.push_back(0);
      break;
    case UCT::Siege:
      b.push_back(0x26);
      b.push_back(0);
      break;
    case UCT::Unsiege:
      b.push_back(0x25);
      b.push_back(0);
      break;
    case UCT::Lift:
      b.push_back(0x2f);
      b.push_back(0);
      b.push_back(0);
      b.push_back(0);
      b.push_back(0);
      break;
    case UCT::Land:
      b.push_back(0x0c);
      b.push_back(static_cast<uint8_t>(Ord::BuildingLand));
      put16(b, c.x);
      put16(b, c.y);
      put16(b, ut < 0 ? UT::None : ut);
      break;
    case UCT::Load: {
      if (!encodable_id(c.targetIndex)) return {};
      if (ut == UT::Terran_Bunker)
        targeted_order(b, c.x, c.y, c.targetIndex, Ord::PickupBunker, q);
      else if (ut == UT::Terran_Dropship || ut == UT::Protoss_Shuttle || ut == UT::Zerg_Overlord
               || ut == UT::Hero_Yggdrasill)
        targeted_order(b, c.x, c.y, c.targetIndex, Ord::PickupTransport, q);
      else
        right_click(b, c.x, c.y, c.targetIndex, tt < 0 ? UT::None : tt, q);
      break;
    }
    case UCT::Unload:
      if (!encodable_id(c.targetIndex)) return {};
      b.push_back(0x29);
      put16(b, c.targetIndex + 1);
      break;
    case UCT::Unload_All:
      if (ut == UT::Terran_Bunker) {
        b.push_back(0x28);
        b.push_back(0);
      } else
        targeted_order(b, c.x, c.y, -1, Ord::MoveUnload, q);
      break;
    case UCT::Unload_All_Position:
      targeted_order(b, c.x, c.y, -1, Ord::MoveUnload, q);
      break;
    case UCT::Right_Click_Position:
      right_click(b, c.x, c.y, -1, UT::None, q);
      break;
    case UCT::Right_Click_Unit:
      if (!encodable_id(c.targetIndex)) return {};
      right_click(b, c.x, c.y, c.targetIndex, tt < 0 ? UT::None : tt, q);
      break;
    case UCT::Halt_Construction:
      b.push_back(0x1a);
      b.push_back(0);
      break;
    case UCT::Cancel_Construction:
      b.push_back(0x18);
      break;
    case UCT::Cancel_Addon:
      b.push_back(0x34);
      break;
    case UCT::Cancel_Train:
    case UCT::Cancel_Train_Slot:
      b.push_back(0x20);
      b.push_back(static_cast<uint8_t>(c.extra));
      b.push_back(0);
      break;
    case UCT::Cancel_Morph:
      if (is_building_type(ut)) b.push_back(0x18);
      else b.push_back(0x19);
      break;
    case UCT::Cancel_Research:
      b.push_back(0x31);
      break;
    case UCT::Cancel_Upgrade:
      b.push_back(0x33);
      break;
    case UCT::Use_Tech: {
      switch (c.extra) {
        case Tech::Stim_Packs:
          b.push_back(0x36);
          break;
        case Tech::Tank_Siege_Mode:
          // Without isSieged state, prefer Siege; live path may issue Unsiege via
          // separate UnitCommandTypes::Unsiege. Documented approximation.
          b.push_back(0x26);
          b.push_back(0);
          break;
        case Tech::Personnel_Cloaking:
        case Tech::Cloaking_Field:
          b.push_back(0x21);
          b.push_back(0);
          break;
        case Tech::Burrowing:
          b.push_back(0x2c);
          b.push_back(0);
          break;
        default:
          return {};  // targeted techs need Use_Tech_Position / Use_Tech_Unit
      }
      break;
    }
    case UCT::Use_Tech_Position: {
      // Healing on ground uses HealMove (177); TechType::getOrder is MedicHeal.
      if (c.extra == Tech::Healing) {
        targeted_order(b, c.x, c.y, -1, Ord::HealMove, false);
        break;
      }
      const int order = tech_order(c.extra);
      if (order == Ord::None) return {};
      targeted_order(b, c.x, c.y, -1, order, false);
      break;
    }
    case UCT::Use_Tech_Unit: {
      // Archon / Dark Archon handled above (Select-2 + merge opcode).
      if (!encodable_id(c.targetIndex)) return {};
      const int order = tech_order(c.extra);
      if (order == Ord::None) return {};
      targeted_order(b, c.x, c.y, c.targetIndex, order, false);
      break;
    }
    case UCT::Place_COP:
      b.push_back(0x0c);
      b.push_back(static_cast<uint8_t>(Ord::CTFCOP2));
      put16(b, c.x);
      put16(b, c.y);
      put16(b, ut < 0 ? UT::None : ut);
      break;
    default:
      return {};
  }
  return b;
}

struct EncodeResult {
  int encoded = 0;
  int rejected = 0;
  int unsupported = 0;
  int sentinel_filtered = 0;
  int deduped = 0;
  int rate_limited = 0;   // hot UCT dropped by per-unit min-interval
  int select_groups = 0;  // Select+Command pairs written (batched or solo)
};

// Encode a batch. Appends to `out_bytes` as a concatenated legacy stream
// suitable for translate_commands().
//
// Dedup (optional): when `deduper` is set, identical action bytes for the same
// unit within the last N frames are dropped (see CommandDeduper). Combat micro,
// Gather/Return_Cargo, and Build/Build_Addon use combat_* windows; other hot
// UCTs use the longer macro windows. Type / unit-target / Build tile-or-type
// changes on short-window UCTs skip hot rate-limit. Train/Upgrade/Research
// are never rate-limited. Idle workers issuing Gather / Return_Cargo /
// Right_Click_* bypass both filters (SCR may have ignored the prior packet).
//
// Batch: same-frame Move / Attack_Move / Attack_Unit / Right_Click_* that share
// identical action bytes are grouped into Select(n≤12)+Command. Other commands
// stay Select(1)+Command (or Select(2) for Archon merge via encode_legacy).
inline EncodeResult encode_batch(const Cmd* cmds, int count, std::vector<uint8_t>& out_bytes,
                                 CommandDeduper* deduper = nullptr, int frame = 0) {
  EncodeResult r;
  if (!cmds || count <= 0) return r;

  struct Item {
    int unit_index = -1;
    int type = UCT::None;
    std::vector<uint8_t> action;
    std::vector<uint8_t> legacy;  // non-batchable: full encode_legacy bytes
    bool batchable = false;
  };
  std::vector<Item> kept;
  kept.reserve(static_cast<size_t>(count));

  for (int i = 0; i < count; ++i) {
    const Cmd& c = cmds[i];
    if (should_filter_sentinel_xy(c)) {
      ++r.sentinel_filtered;
      continue;
    }
    auto legacy = encode_legacy(c);
    if (legacy.empty()) {
      if (c.type == UCT::Use_Tech_Unit || c.type == UCT::Use_Tech_Position || c.type == UCT::Use_Tech)
        ++r.unsupported;
      else
        ++r.rejected;
      continue;
    }

    std::vector<uint8_t> action;
    int select_count = 0;
    const bool split_ok = split_select_action(legacy, action, select_count);
    // Stabilized fingerprint (xy zeroed / tile-quantized); raw action still emitted.
    const std::vector<uint8_t> fp =
        make_dedup_fingerprint(c, split_ok ? action : legacy);
    // Idle worker re-engage: previous Gather/RC may not have applied (e.g. after
    // CreateProtossBuilding / ResetCollision). Bypass dedup + hot so retries
    // resend immediately while the unit is still idle.
    const bool idle_reengage = should_bypass_filters_for_idle_reengage(c);
    if (!idle_reengage && deduper
        && deduper->should_drop(c.unitIndex, c.type, frame, fp)) {
      ++r.deduped;
      continue;
    }
    if (!idle_reengage && deduper
        && deduper->should_rate_limit(c.unitIndex, c.type, c.targetIndex, frame,
                                      c.x, c.y, c.extra)) {
      ++r.rate_limited;
      continue;
    }
    // Claim unit+intent immediately so duplicate rows in the same ingress
    // (and later frames inside the window) are dropped before Select emit.
    if (deduper) {
      deduper->remember(c.unitIndex, frame, fp);
      deduper->remember_hot(c.unitIndex, c.type, c.targetIndex, frame, c.x, c.y, c.extra);
    }

    Item item;
    item.unit_index = c.unitIndex;
    item.type = c.type;
    item.batchable = is_batchable_command(c.type) && split_ok && select_count == 1;
    if (item.batchable) {
      item.action = std::move(action);
    } else {
      item.legacy = std::move(legacy);
      if (split_ok) item.action = std::move(action);
      else item.action = item.legacy;
    }
    kept.push_back(std::move(item));
  }

  std::vector<char> used(kept.size(), 0);
  for (size_t i = 0; i < kept.size(); ++i) {
    if (used[i]) continue;
    Item& head = kept[i];

    if (!head.batchable) {
      out_bytes.insert(out_bytes.end(), head.legacy.begin(), head.legacy.end());
      ++r.select_groups;
      ++r.encoded;
      used[i] = 1;
      continue;
    }

    // Gather same action among remaining batchable cmds (stable order).
    std::vector<int> units;
    units.reserve(8);
    auto take = [&](size_t idx) {
      used[idx] = 1;
      units.push_back(kept[idx].unit_index);
    };
    take(i);
    for (size_t j = i + 1; j < kept.size(); ++j) {
      if (used[j] || !kept[j].batchable) continue;
      if (kept[j].action != head.action) continue;
      take(j);
    }

    const int n_units = static_cast<int>(units.size());
    for (int off = 0; off < n_units; off += kMaxSelectGroup) {
      const int chunk = n_units - off < kMaxSelectGroup ? n_units - off : kMaxSelectGroup;
      select_n(out_bytes, units.data() + off, chunk);
      out_bytes.insert(out_bytes.end(), head.action.begin(), head.action.end());
      ++r.select_groups;
      r.encoded += chunk;
    }
  }
  return r;
}

}  // namespace jbwapi_cmds
