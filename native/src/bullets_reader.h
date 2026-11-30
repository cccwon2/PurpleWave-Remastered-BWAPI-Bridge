#pragma once
// Live SCR 100-slot CBullet pool scan → GameData::bullets[100].
// Anchor: verified first_free_bullet slot_rva 0x00b94a4c (PR #66 logs).
// Once per match: walk the free list; if free_count>=50, all nodes
// (node-pool_min)%0x70==0, pool_max-pool_min < 100*0x70, and either
// free_count==100 or (pool_max-pool_min)==99*0x70, cache pool_base=pool_min
// (log bullets_pool_resolved). Full free list / full span avoids locking a
// shifted base when slot 0 is already active. Each frame: one bulk SEH-copy
// of the contiguous pool (fallback: per-slot); fill when sprite is a
// user-space ptr && exists!=0 && player<12. Reset cache on rematch.
// PLUTO_DIAG_BULLETS remains discovery-only.
#include "snapshot_convert.h"
#include <BWAPI/Client/BulletData.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace bullets_reader {

inline constexpr int k_max_bullets = 100;
inline constexpr std::size_t k_cbullet_size = 0x70;  // 112
inline constexpr std::uint32_t k_first_free_bullet_rva = 0x00b94a4cu;
inline constexpr int k_max_players = 12;
inline constexpr int k_min_free_count = 50;
inline constexpr const char* k_pool_resolved_stage = "bullets_pool_resolved";
inline constexpr const char* k_pool_active_seen_stage = "bullets_pool_active_seen";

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

inline std::uint32_t pool_span_bytes() {
  return static_cast<std::uint32_t>(k_max_bullets) *
         static_cast<std::uint32_t>(k_cbullet_size);
}

// Full pool index span: (slot 0 .. slot 99) → 99 * 0x70 bytes.
inline std::uint32_t pool_full_index_span_bytes() {
  return static_cast<std::uint32_t>(k_max_bullets - 1) *
         static_cast<std::uint32_t>(k_cbullet_size);
}

// User-space pointer gate shared by free-list walks and slot_looks_active.
inline bool looks_like_user_ptr(std::uint32_t p) {
  return p >= 0x10000u && p < 0xFFF00000u;
}

// Derive pool_base(=pool_min) from a free-list walk. Requires free_count>=50,
// every (node-pool_min)%0x70==0, pool_max-pool_min < 100*0x70, and either
// free_count==100 or (pool_max-pool_min)==99*0x70 (full span / slot 0 present).
inline bool derive_pool_bounds(const std::uint32_t* nodes, int count,
                               std::uint32_t* out_min, std::uint32_t* out_max) {
  if (!nodes || count < k_min_free_count || !out_min || !out_max) return false;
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
  if (mx < mn) return false;
  if ((mx - mn) >= pool_span_bytes()) return false;
  // Reject shifted bases (e.g. slot 0 already active → min at slot 1+).
  if (count != k_max_bullets && (mx - mn) != pool_full_index_span_bytes()) return false;
  *out_min = mn;
  *out_max = mx;
  return true;
}

// Pool-slot active gate: user-ptr sprite && exists!=0 && player<12.
inline bool slot_looks_active(const std::uint8_t* raw, std::size_t n) {
  if (!raw || n < k_cbullet_size) return false;
  const std::uint32_t exists = rd32_le(raw, Off::exists);
  const std::uint32_t sprite = rd32_le(raw, Off::sprite);
  const std::uint8_t player = raw[Off::player];
  return looks_like_user_ptr(sprite) && exists != 0 && player < k_max_players;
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

// Offline: scan a contiguous mock 100-slot pool (100*0x70 bytes). Fills
// bullets[i] when slot_looks_active (user-ptr sprite); else exists=false.
template <typename ResolveFn>
inline int extract_from_pool(BWAPI::BulletData (&bullets)[k_max_bullets],
                             const std::uint8_t* pool, std::size_t pool_bytes,
                             ResolveFn&& resolve, int self_player) {
  for (auto& b : bullets) b = {};
  if (!pool || pool_bytes < pool_span_bytes()) {
    for (int i = 0; i < k_max_bullets; ++i) {
      bullets[i].id = i;
      bullets[i].exists = false;
    }
    return 0;
  }
  int active = 0;
  for (int i = 0; i < k_max_bullets; ++i) {
    const std::uint8_t* raw = pool + static_cast<std::size_t>(i) * k_cbullet_size;
    if (!slot_looks_active(raw, k_cbullet_size)) {
      bullets[i].id = i;
      bullets[i].source = -1;
      bullets[i].target = -1;
      bullets[i].exists = false;
      continue;
    }
    const auto view = parse_cbullet_verified(raw, k_cbullet_size);
    const int src = map_unit_id(view.source_unit, resolve);
    const int tgt = map_unit_id(view.target_unit, resolve);
    snapshot_convert::fill_bullet_data(bullets[i], i, view, src, tgt, self_player);
    ++active;
  }
  return active;
}

void set_log(FILE* f);

// Clear cached pool_base / one-shot logs (call on rematch / frame_reset).
void reset_match_cache();

// Resolve pool_base once (free list), then SEH-scan 100 slots into bullets.
// Unresolved pool → all exists=false. Returns active count.
// resolve(ctx, cunit_ptr) → unit id or negative. frame is for active_seen log.
using ResolveFn = int (*)(void* ctx, std::uint32_t cunit_ptr);
int fill_from_pool(BWAPI::BulletData (&bullets)[k_max_bullets], ResolveFn resolve, void* ctx,
                   int self_player, int frame);

}  // namespace bullets_reader
