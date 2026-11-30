#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>

// Env-gated one-shot SCR sprite/CImage dump for verifying isAttackFrame offsets.
// Unset PLUTO_DIAG_ISATTACKFRAME → enabled() is false; callers should no-op with
// near-zero cost (one cached getenv). Live dumps go to the FILE* from set_log
// (bridge.log). Does not invent layout::Image / mainGraphic constants.
namespace isattackframe_diag {

inline constexpr const char* k_env_name = "PLUTO_DIAG_ISATTACKFRAME";
inline constexpr int k_max_dumps = 32;
inline constexpr std::size_t k_sprite_bytes = 40;   // layout::Sprite::size
inline constexpr std::size_t k_cand_lo = 20;        // layout::Sprite::version_specific
inline constexpr std::size_t k_cand_hi = 40;
inline constexpr std::size_t k_image_front = 128;

// True only when getenv(k_env_name) == "1" (cached for process lifetime).
bool enabled();

void set_log(FILE* f);

// Zealot / Dragoon (+ Fenix heroes) — the attack-cancel units we care about.
inline bool is_target_unit_type(int unit_type) {
  // BWAPI::UnitTypes::Enum values (keep free of BWAPI include for offline tests).
  switch (unit_type) {
    case 65:  // Protoss_Zealot
    case 66:  // Protoss_Dragoon
    case 77:  // Hero_Fenix_Zealot
    case 78:  // Hero_Fenix_Dragoon
      return true;
    default:
      return false;
  }
}

// True when ground (or air) weapon cooldown rose this frame — attack start proxy.
inline bool is_attack_start(int ground_cd, int old_ground_cd, int air_cd,
                            int old_air_cd) {
  return ground_cd > old_ground_cd || air_cd > old_air_cd;
}

// Live path: dump sprite[0,40) + safe reads of candidate image fronts.
// No-ops when !enabled(), budget exhausted, bad type, or sprite==0.
void maybe_dump(int frame, int unit_id, int unit_type, std::uint32_t unit_ptr,
                std::uint32_t sprite, int ground_cd, int old_ground_cd, int air_cd,
                int old_air_cd);

}  // namespace isattackframe_diag
