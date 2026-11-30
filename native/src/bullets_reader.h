#pragma once
// Live SCR first_active_bullet slot resolve + GameData::bullets[100] fill.
// Anchor: verified first_free_bullet slot_rva 0x00b94a4c (PR #66 logs). Active
// slot is nearby (±0x20); classic CBullet 0x70 layout (1.16.1 offsets).
// Pool bounds come from walking the free-bullet list (≥2 nodes, 0x70-aligned);
// list_len==1 alone must not accept out-of-pool heads (false-positive fix).
// Pure helpers below are offline-testable. Live SEH path is bullets_reader.cpp
// (host DLL only). PLUTO_DIAG_BULLETS remains discovery-only (bullets_diag).
#include "snapshot_convert.h"
#include <BWAPI/Client/BulletData.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace bullets_reader {

inline constexpr int k_max_bullets = 100;
inline constexpr std::size_t k_cbullet_size = 0x70;  // 112
inline constexpr std::uint32_t k_first_free_bullet_rva = 0x00b94a4cu;
inline constexpr int k_slot_scan_radius = 0x20;  // ± bytes around free slot
inline constexpr int k_max_players = 12;
inline constexpr const char* k_resolved_stage = "bullets_active_slot_resolved";

// Classic BW::CBullet.h / verified SCR field offsets (bytes).
namespace Off {
inline constexpr std::size_t prev = 0x00;
inline constexpr std::size_t next = 0x04;
inline constexpr std::size_t exists = 0x08;
inline constexpr std::size_t sprite = 0x0C;
inline constexpr std::size_t current_direction = 0x21;
inline constexpr std::size_t position_x = 0x28;
inline constexpr std::size_t position_y = 0x2A;
inline constexpr std::size_t velocity_x = 0x38;
inline constexpr std::size_t velocity_y = 0x3C;
inline constexpr std::size_t player = 0x4C;
inline constexpr std::size_t target_pos_x = 0x58;
inline constexpr std::size_t target_pos_y = 0x5A;
inline constexpr std::size_t target_unit = 0x5C;
inline constexpr std::size_t weapon_type = 0x60;
inline constexpr std::size_t remove_timer = 0x61;
inline constexpr std::size_t source_unit = 0x64;
}  // namespace Off

inline std::uint32_t rd32_le(const std::uint8_t* b, std::size_t o) {
  std::uint32_t x = 0;
  for (int i = 0; i < 4; ++i) x |= std::uint32_t(b[o + i]) << (8 * i);
  return x;
}

inline std::uint16_t rd16_le(const std::uint8_t* b, std::size_t o) {
  return std::uint16_t(b[o] | (std::uint16_t(b[o + 1]) << 8));
}

// Two pool addresses share CBullet stride when their difference is a multiple of 0x70.
inline bool node_stride_ok(std::uint32_t a, std::uint32_t b) {
  if (a == 0 || b == 0) return false;
  const std::uint32_t d = a > b ? a - b : b - a;
  return (d % static_cast<std::uint32_t>(k_cbullet_size)) == 0;
}

// Full 100-slot pool span from the lowest free-list node.
inline std::uint32_t pool_span_bytes() {
  return static_cast<std::uint32_t>(k_max_bullets) *
         static_cast<std::uint32_t>(k_cbullet_size);
}

// Derive [pool_min, pool_max] from a free-list walk. Requires ≥2 nodes and every
// node 0x70-aligned from pool_min. Returns false on failure (bounds unchanged).
inline bool derive_pool_bounds(const std::uint32_t* nodes, int count,
                               std::uint32_t* out_min, std::uint32_t* out_max) {
  if (!nodes || count < 2 || !out_min || !out_max) return false;
  std::uint32_t mn = nodes[0];
  std::uint32_t mx = nodes[0];
  for (int i = 0; i < count; ++i) {
    if (nodes[i] == 0) return false;
    if (nodes[i] < mn) mn = nodes[i];
    if (nodes[i] > mx) mx = nodes[i];
  }
  for (int i = 0; i < count; ++i) {
    if (((nodes[i] - mn) % static_cast<std::uint32_t>(k_cbullet_size)) != 0) return false;
  }
  // Observed free span must itself fit inside the classic 100-slot pool.
  if (mx < mn) return false;
  if ((mx - mn) >= pool_span_bytes()) return false;
  *out_min = mn;
  *out_max = mx;
  return true;
}

// True when addr is in the observed free span, or 0x70-aligned within the full
// 100-slot window starting at pool_min. Rejects unrelated structs (list_len==1
// false positives near first_free_bullet).
inline bool addr_in_bullet_pool(std::uint32_t addr, std::uint32_t pool_min,
                                std::uint32_t pool_max) {
  if (addr == 0 || pool_min == 0) return false;
  if (addr < pool_min) return false;
  if (((addr - pool_min) % static_cast<std::uint32_t>(k_cbullet_size)) != 0) return false;
  if (pool_max >= pool_min && addr <= pool_max) return true;
  return (addr - pool_min) < pool_span_bytes();
}

// Ordered slot address deltas relative to first_free_bullet: prefer -0x08, +0x08,
// then remaining ±0x20 (step 4), excluding 0. Writes up to 16 deltas; returns count.
inline int ordered_slot_deltas(int* out, int cap) {
  if (!out || cap <= 0) return 0;
  int n = 0;
  auto push = [&](int d) {
    if (n < cap) out[n++] = d;
  };
  push(-0x08);
  push(+0x08);
  for (int abs = 0x04; abs <= k_slot_scan_radius; abs += 0x04) {
    if (abs == 0x08) continue;
    push(-abs);
    push(+abs);
  }
  return n;
}

// Validate a pre-walked next-chain: 1..max_len, no cycles, consecutive stride % 0x70 == 0.
// Returns list length on success, 0 on failure.
inline int validate_active_chain(const std::uint32_t* nodes, int count, int max_len) {
  if (!nodes || count < 1 || count > max_len) return 0;
  for (int i = 0; i < count; ++i) {
    if (nodes[i] == 0) return 0;
    for (int j = 0; j < i; ++j) {
      if (nodes[j] == nodes[i]) return 0;
    }
    if (i > 0 && !node_stride_ok(nodes[i - 1], nodes[i])) return 0;
  }
  return count;
}

// Same as validate_active_chain, plus every node must sit in the derived pool.
// Rejects list_len==1 heads that are not 0x70-aligned in-pool.
inline int validate_active_chain_in_pool(const std::uint32_t* nodes, int count, int max_len,
                                         std::uint32_t pool_min, std::uint32_t pool_max) {
  if (validate_active_chain(nodes, count, max_len) != count) return 0;
  for (int i = 0; i < count; ++i) {
    if (!addr_in_bullet_pool(nodes[i], pool_min, pool_max)) return 0;
  }
  return count;
}

// Head-node gate used when probing a candidate active slot (bytes[0..0x70)).
// prev==0, sprite!=0, exists!=0, player<12.
inline bool head_node_looks_active(const std::uint8_t* raw, std::size_t n) {
  if (!raw || n < k_cbullet_size) return false;
  const std::uint32_t prev = rd32_le(raw, Off::prev);
  const std::uint32_t exists = rd32_le(raw, Off::exists);
  const std::uint32_t sprite = rd32_le(raw, Off::sprite);
  const std::uint8_t player = raw[Off::player];
  return prev == 0 && exists != 0 && sprite != 0 && player < k_max_players;
}

// Candidate head must pass the field gate and sit in the free-list-derived pool.
inline bool active_head_candidate_ok(std::uint32_t head, const std::uint8_t* raw,
                                     std::size_t n, std::uint32_t pool_min,
                                     std::uint32_t pool_max) {
  if (!addr_in_bullet_pool(head, pool_min, pool_max)) return false;
  return head_node_looks_active(raw, n);
}

// Parse one CBullet into the shared view (verified offsets).
inline snapshot_convert::CBulletView parse_cbullet_verified(const std::uint8_t* b,
                                                            std::size_t n) {
  snapshot_convert::CBulletView v;
  if (!b || n < k_cbullet_size) return v;
  v.exists = rd32_le(b, Off::exists);
  v.sprite = rd32_le(b, Off::sprite);
  v.current_direction = b[Off::current_direction];
  v.position_x = rd16_le(b, Off::position_x);
  v.position_y = rd16_le(b, Off::position_y);
  v.velocity_x = static_cast<std::int32_t>(rd32_le(b, Off::velocity_x));
  v.velocity_y = static_cast<std::int32_t>(rd32_le(b, Off::velocity_y));
  v.player = b[Off::player];
  v.target_pos_x = rd16_le(b, Off::target_pos_x);
  v.target_pos_y = rd16_le(b, Off::target_pos_y);
  v.target_unit = rd32_le(b, Off::target_unit);
  v.weapon_type = b[Off::weapon_type];
  v.remove_timer = b[Off::remove_timer];
  v.source_unit = rd32_le(b, Off::source_unit);
  return v;
}

// Map CUnit* → BWAPI unit id; null / unknown → -1.
template <typename ResolveFn>
inline int map_unit_id(std::uint32_t unit_ptr, ResolveFn&& resolve) {
  if (unit_ptr == 0) return -1;
  const int id = static_cast<int>(resolve(unit_ptr));
  return id >= 0 ? id : -1;
}

void set_log(FILE* f);

// Resolve (once) first_active_bullet slot near first_free, then clear+fill bullets.
// Empty active head → all exists=false. SEH on every live read. Returns filled count.
// resolve(ctx, cunit_ptr) → unit id or negative.
using ResolveFn = int (*)(void* ctx, std::uint32_t cunit_ptr);
int fill_from_active_list(BWAPI::BulletData (&bullets)[k_max_bullets], ResolveFn resolve,
                          void* ctx, int self_player);

}  // namespace bullets_reader
