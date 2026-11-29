#pragma once
// Pure Remaster CUnit/CBullet → BWAPI 4.4 Client *Data helpers.
// Authority: bwapi/bwapi UnitUpdate.cpp + CUnit.h / CBullet.h (CUnit size 336, CBullet 112).
// No SCR process reads here — Snapshot::update_* calls these after layout:: reads.
#include <BWAPI/Client/BulletData.h>
#include <BWAPI/Client/UnitData.h>
#include <BWAPI/TechType.h>
#include <BWAPI/UnitType.h>
#include <cstddef>
#include <cstdint>

namespace snapshot_convert {

// CUnit::unit_specific (0xC0) carrier/reaver hangar counts (BWAPI UnitUpdate.cpp).
constexpr std::size_t k_carrier_in_hanger_count = 192 + 8;   // u8
constexpr std::size_t k_carrier_out_hanger_count = 192 + 9;  // u8
// CUnit::unit_specific2 silo.bReady (Nuclear Silo hasNuke).
constexpr std::size_t k_silo_ready = 208 + 4;  // bool at +4 after pNuke*
// CUnit::building research fields inside unit_specific.
constexpr std::size_t k_upgrade_research_time = 192 + 6;  // u16
constexpr std::size_t k_tech_type = 192 + 8;              // u8
constexpr std::size_t k_upgrade_type = 192 + 9;           // u8
constexpr std::size_t k_larva_timer = 192 + 10;            // u8
constexpr std::size_t k_cunit_size = 336;
constexpr std::size_t k_cbullet_size = 112;

// BWAPI uses ceil(fixed/256); for non-negative ints identical to (x+255)/256.
inline int ceil256(int fixed_points) {
  return (fixed_points + 255) / 256;
}

// TechTypes whose whatResearches() is None (always available). Indices from
// BWAPILIB TechType.cpp whatResearches[]; Nuclear_Strike is special-cased.
inline bool tech_always_researched(int tech) {
  switch (tech) {
    case BWAPI::TechTypes::Enum::Scanner_Sweep:
    case BWAPI::TechTypes::Enum::Defensive_Matrix:
    case BWAPI::TechTypes::Enum::Infestation:
    case BWAPI::TechTypes::Enum::Dark_Swarm:
    case BWAPI::TechTypes::Enum::Parasite:
    case BWAPI::TechTypes::Enum::Archon_Warp:
    case BWAPI::TechTypes::Enum::Unused_26:
    case BWAPI::TechTypes::Enum::Dark_Archon_Meld:
    case BWAPI::TechTypes::Enum::Feedback:
    case BWAPI::TechTypes::Enum::Unused_33:
    case BWAPI::TechTypes::Enum::Healing:
      return true;
    default:
      return false;
  }
}

// BWAPI UnitUpdate: scarabCount = carrier.inHangerCount; interceptorCount =
// inHangerCount + outHangerCount. Spider mines stay separate (vulture byte 0).
inline void fill_fighter_counts(BWAPI::UnitData& d, int unit_type,
                                std::uint8_t in_hanger, std::uint8_t out_hanger) {
  d.scarabCount = 0;
  d.interceptorCount = 0;
  switch (unit_type) {
    case BWAPI::UnitTypes::Enum::Protoss_Reaver:
    case BWAPI::UnitTypes::Enum::Hero_Warbringer:
      d.scarabCount = static_cast<int>(in_hanger);
      break;
    case BWAPI::UnitTypes::Enum::Protoss_Carrier:
    case BWAPI::UnitTypes::Enum::Hero_Gantrithor:
      d.interceptorCount = static_cast<int>(in_hanger) + static_cast<int>(out_hanger);
      break;
    default:
      break;
  }
}

inline void fill_fighter_counts_from_cunit(BWAPI::UnitData& d, int unit_type,
                                           const std::uint8_t* cunit) {
  fill_fighter_counts(d, unit_type, cunit[k_carrier_in_hanger_count],
                      cunit[k_carrier_out_hanger_count]);
}

// Minimal CBullet field view (BW::CBullet, 112 bytes). Offsets match CBullet.h.
struct CBulletView {
  std::uint32_t exists = 0;       // +0x08
  std::uint32_t sprite = 0;       // +0x0C
  std::uint16_t position_x = 0;   // +0x28
  std::uint16_t position_y = 0;   // +0x2A
  std::int32_t velocity_x = 0;    // +0x40
  std::int32_t velocity_y = 0;    // +0x44
  std::uint8_t player = 0;       // +0x4C
  std::uint16_t type = 0;         // flingy at +0x24; BWAPI BulletType uses weapon — see note
  std::uint8_t weapon_type = 0;   // +0x60 (BWAPI BulletImpl maps type from this)
  std::uint8_t remove_timer = 0;  // +0x61
  std::uint8_t current_direction = 0;  // +0x4A
  std::uint16_t target_pos_x = 0; // attackTarget.pt +0x58
  std::uint16_t target_pos_y = 0; // +0x5A
  std::uint32_t target_unit = 0;  // +0x5C
  std::uint32_t source_unit = 0;  // +0x64
  std::uint8_t sprite_visibility = 0;  // sprite+12 when sprite non-null
};

inline CBulletView parse_cbullet(const std::uint8_t* b) {
  CBulletView v;
  auto rd32 = [b](std::size_t o) {
    std::uint32_t x = 0;
    for (int i = 0; i < 4; ++i) x |= std::uint32_t(b[o + i]) << (8 * i);
    return x;
  };
  auto rd16 = [b](std::size_t o) {
    return std::uint16_t(b[o] | (std::uint16_t(b[o + 1]) << 8));
  };
  auto rd32s = [&rd32](std::size_t o) { return static_cast<std::int32_t>(rd32(o)); };
  v.exists = rd32(0x08);
  v.sprite = rd32(0x0C);
  v.type = rd16(0x24);  // flingy id in shared header; fill uses weapon_type
  v.position_x = rd16(0x28);
  v.position_y = rd16(0x2A);
  v.velocity_x = rd32s(0x40);
  v.velocity_y = rd32s(0x44);
  v.current_direction = b[0x4A];
  v.player = b[0x4C];
  v.target_pos_x = rd16(0x58);
  v.target_pos_y = rd16(0x5A);
  v.target_unit = rd32(0x5C);
  v.weapon_type = b[0x60];
  v.remove_timer = b[0x61];
  v.source_unit = rd32(0x64);
  return v;
}

// BWAPI BulletImpl::updateData mapping (visible/exists gating is caller's job).
inline void fill_bullet_data(BWAPI::BulletData& out, int id, const CBulletView& v,
                             int source_unit_id, int target_unit_id, int self_player) {
  out = {};
  out.id = id;
  out.player = v.player;
  // BWAPI exposes BulletType from the weapon id (not flingy).
  out.type = v.weapon_type;
  out.source = source_unit_id;
  out.positionX = v.position_x;
  out.positionY = v.position_y;
  int d = int(v.current_direction) - 64;
  if (d < 0) d += 256;
  out.angle = double(d) * 3.14159265358979323846 / 128.0;
  out.velocityX = v.velocity_x / 256.0;
  out.velocityY = v.velocity_y / 256.0;
  out.target = target_unit_id;
  out.targetPositionX = v.target_pos_x;
  out.targetPositionY = v.target_pos_y;
  out.removeTimer = v.remove_timer;
  out.exists = v.exists != 0;
  for (int i = 0; i < 9; ++i) {
    if (i == self_player)
      out.isVisible[i] = (v.sprite_visibility & (1u << self_player)) != 0;
    else
      out.isVisible[i] = false;
  }
  if (self_player < 0 || self_player >= 9) {
    for (int i = 0; i < 9; ++i) out.isVisible[i] = out.exists;
  }
}

}  // namespace snapshot_convert
