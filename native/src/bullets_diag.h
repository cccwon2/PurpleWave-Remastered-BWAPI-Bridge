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

// Full PE .data scan for first_active_bullet *slot* RVA (PLUTO_DIAG_BULLETS only).
inline constexpr int k_max_data_scans = 5;
inline constexpr int k_data_scan_cooldown_frames = 24;
inline constexpr int k_max_data_list_walk = 100;
inline constexpr int k_max_data_candidates = 10;
inline constexpr int k_max_active_units_diag = 512;
// Bytes read from each list head for source-ptr scan + node_hex dump.
// Must cover classic source_unit@0x64 and the preferred window up to 0x90.
inline constexpr std::size_t k_node_scan_bytes = 160;
inline constexpr std::size_t k_node_hex_bytes = k_node_scan_bytes;
inline constexpr std::size_t k_source_scan_lo = 0x40;
inline constexpr std::size_t k_source_scan_hi = 0x90;  // inclusive end for ptr starts
inline constexpr std::size_t k_link_prev = 0x00;
inline constexpr std::size_t k_link_next = 0x04;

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
inline std::uint32_t rd32_le(const std::uint8_t* b, std::size_t o) {
  std::uint32_t x = 0;
  for (int i = 0; i < 4; ++i) x |= std::uint32_t(b[o + i]) << (8 * i);
  return x;
}

inline HypothesisFields parse_hypothesis(const std::uint8_t* b, std::size_t n) {
  HypothesisFields h;
  if (!b || n < k_cbullet_size) return h;
  auto rd16 = [b](std::size_t o) {
    return std::uint16_t(b[o] | (std::uint16_t(b[o + 1]) << 8));
  };
  h.exists = rd32_le(b, Hyp::exists);
  h.pos_x = rd16(Hyp::position);
  h.pos_y = rd16(Hyp::position + 2);
  h.player = b[Hyp::player];
  h.weapon_type = b[Hyp::weapon_type];
  h.remove_timer = b[Hyp::remove_timer];
  h.source_unit = rd32_le(b, Hyp::source_unit);
  h.target_unit = rd32_le(b, Hyp::target_unit);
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

inline bool is_aligned_u32(std::uint32_t addr) { return (addr & 3u) == 0u; }

inline bool ptr_in_set(std::uint32_t p, const std::uint32_t* set, int n) {
  if (!p || !set || n <= 0) return false;
  for (int i = 0; i < n; ++i) {
    if (set[i] == p) return true;
  }
  return false;
}

// Result of scanning node[+0x40..+0x90] for pointers that appear in active_units.
// Prefer a hit in firing_units (cooldown-bump units) when both match.
struct SourceScanHit {
  int source_offset = -1;     // byte offset of matched ptr, or -1
  bool firing_unit_hit = false;
  std::uint32_t matched = 0;
};

inline SourceScanHit scan_node_unit_ptrs(const std::uint8_t* node, std::size_t n,
                                         const std::uint32_t* firing, int firing_n,
                                         const std::uint32_t* units, int unit_n) {
  SourceScanHit hit;
  // Accept short buffers: scan as far as n allows within [lo, hi].
  // (Previously required n >= hi+4=148, so a 128-byte read always returned 0 hits.)
  if (!node || n < k_source_scan_lo + 4) return hit;
  // Pass 1: prefer firing units.
  for (std::size_t o = k_source_scan_lo; o + 4 <= n && o <= k_source_scan_hi; o += 4) {
    const std::uint32_t p = rd32_le(node, o);
    if (ptr_in_set(p, firing, firing_n)) {
      hit.source_offset = static_cast<int>(o);
      hit.firing_unit_hit = true;
      hit.matched = p;
      return hit;
    }
  }
  // Pass 2: any active unit.
  for (std::size_t o = k_source_scan_lo; o + 4 <= n && o <= k_source_scan_hi; o += 4) {
    const std::uint32_t p = rd32_le(node, o);
    if (ptr_in_set(p, units, unit_n)) {
      hit.source_offset = static_cast<int>(o);
      hit.firing_unit_hit = false;
      hit.matched = p;
      return hit;
    }
  }
  return hit;
}

// Validate a pre-walked address chain: no cycles, 1 <= len <= max_walk.
// Returns list_len on success, 0 on failure.
inline int validate_list_chain(const std::uint32_t* nodes, int count, int max_walk) {
  if (!nodes || count < 1 || count > max_walk) return 0;
  for (int i = 0; i < count; ++i) {
    if (nodes[i] == 0) return 0;
    for (int j = 0; j < i; ++j) {
      if (nodes[j] == nodes[i]) return 0;  // cycle / repeat
    }
  }
  return count;
}

// Prefer next@+0x04 when head prev@+0x00 is null; otherwise try +0x04 then +0x00.
inline std::size_t preferred_next_offset(std::uint32_t head_prev_field) {
  return head_prev_field == 0 ? k_link_next : k_link_next;
}

inline std::size_t alternate_next_offset(std::size_t preferred) {
  return preferred == k_link_next ? k_link_prev : k_link_next;
}

// Rank key for data-scan candidates: firing hits first, then any source hit, then longer lists.
inline int candidate_rank_key(bool firing_hit, bool any_source_hit, int list_len) {
  int key = 0;
  if (firing_hit) key += 1'000'000;
  if (any_source_hit) key += 100'000;
  if (list_len > 0) key += list_len;
  return key;
}

// Slot address → image RVA (offset from module base).
inline std::uint32_t slot_rva(std::uint32_t slot_addr, std::uint32_t module_base) {
  if (slot_addr < module_base) return 0;
  return slot_addr - module_base;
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

// Full StarCraft.exe .data scan for first_active_bullet global slot RVA.
// Triggered on cooldown-bump note windows; max k_max_data_scans, 24-frame cooldown.
// Safe-reads only; never fills GameData::bullets.
void maybe_data_scan(int frame, std::uint32_t first_active_unit_slot);

}  // namespace bullets_diag
