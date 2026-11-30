#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>

// Env-gated SCR CBullet pool / field discovery dump (Case B).
// Unset PLUTO_DIAG_BULLETS → enabled() is false; callers should no-op with
// near-zero cost (one cached getenv). Live dumps go to the FILE* from set_log
// (bridge.log). Does NOT invent or bind a first-active bullet VA into
// GameData::bullets — discovery only (classic CBullet offsets labeled hypothesis).
namespace bullets_diag {

inline constexpr const char* k_env_name = "PLUTO_DIAG_BULLETS";
inline constexpr int k_max_dumps = 32;
inline constexpr int k_summary_interval_frames = 24;  // ~1s at fastest speed
inline constexpr std::size_t k_cbullet_size = 112;
// Scan ±N pointer slots around the verified first_active_unit *slot* address.
// Relative strides only — never treated as a hard-coded bullet-pool VA.
inline constexpr int k_slot_scan_lo = -64;
inline constexpr int k_slot_scan_hi = 64;
inline constexpr int k_max_list_walk = 16;
inline constexpr int k_max_attack_notes = 8;

// Classic BW::CBullet.h field offsets — hypothesis annotations for dump JSON only.
namespace Hyp {
inline constexpr std::size_t exists = 0x08;
inline constexpr std::size_t position = 0x28;       // xy u16
inline constexpr std::size_t player = 0x4C;
inline constexpr std::size_t target_unit = 0x5C;
inline constexpr std::size_t weapon_type = 0x60;
inline constexpr std::size_t remove_timer = 0x61;
inline constexpr std::size_t source_unit = 0x64;
}  // namespace Hyp

struct HypothesisFields {
  std::uint32_t exists = 0;
  std::uint16_t pos_x = 0;
  std::uint16_t pos_y = 0;
  std::uint8_t player = 0;
  std::uint8_t weapon_type = 0;
  std::uint8_t remove_timer = 0;
  std::uint32_t source_unit = 0;
  std::uint32_t target_unit = 0;
};

// Pure helpers (offline-testable; no Windows).
inline HypothesisFields parse_hypothesis(const std::uint8_t* b, std::size_t n) {
  HypothesisFields h;
  if (!b || n < k_cbullet_size) return h;
  auto rd32 = [b](std::size_t o) {
    std::uint32_t x = 0;
    for (int i = 0; i < 4; ++i) x |= std::uint32_t(b[o + i]) << (8 * i);
    return x;
  };
  auto rd16 = [b](std::size_t o) {
    return std::uint16_t(b[o] | (std::uint16_t(b[o + 1]) << 8));
  };
  h.exists = rd32(Hyp::exists);
  h.pos_x = rd16(Hyp::position);
  h.pos_y = rd16(Hyp::position + 2);
  h.player = b[Hyp::player];
  h.weapon_type = b[Hyp::weapon_type];
  h.remove_timer = b[Hyp::remove_timer];
  h.source_unit = rd32(Hyp::source_unit);
  h.target_unit = rd32(Hyp::target_unit);
  return h;
}

inline bool source_matches(const HypothesisFields& h, std::uint32_t unit_ptr) {
  return unit_ptr != 0 && h.source_unit == unit_ptr;
}

// Ranged units that commonly spawn visible bullets (correlate source).
inline bool is_ranged_probe_type(int unit_type) {
  switch (unit_type) {
    case 0:   // Terran_Marine
    case 20:  // Terran_Ghost
    case 30:  // Zerg_Hydralisk
    case 66:  // Protoss_Dragoon
    case 78:  // Hero_Fenix_Dragoon
    case 64:  // Protoss_Scout
    case 83:  // Protoss_Carrier (interceptors fire)
      return true;
    default:
      return false;
  }
}

inline bool is_attack_start(int ground_cd, int old_ground_cd, int air_cd,
                            int old_air_cd) {
  return ground_cd > old_ground_cd || air_cd > old_air_cd;
}

// True only when getenv(k_env_name) == "1" (cached for process lifetime).
bool enabled();

void set_log(FILE* f);

// Remember a unit that just started attacking (cooldown rise).
void note_attack_start(int frame, int unit_id, int unit_type, std::uint32_t unit_ptr,
                       int pos_x, int pos_y);

// Rate-limited discovery dump around the verified first_active_unit pointer *slot*
// (address of the global, not its value). Safe-reads only; never fills GameData.
void maybe_dump(int frame, std::uint32_t first_active_unit_slot);

}  // namespace bullets_diag
