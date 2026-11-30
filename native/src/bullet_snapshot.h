#pragma once
// Platform-independent raw CBullet bytes → BWAPI::BulletData / GameData::bullets[100].
// Field offsets: classic BW::CBullet.h (112 bytes) — same authority as layout::Bullet
// and snapshot_convert. No SCR process reads here; Snapshot / diag supply bytes and
// already-resolved unit IDs. Live Remaster first-active bullet VA is unbound
// (Case B): callers keep GameData::bullets empty until a verified pool bind exists.
#include "snapshot_convert.h"
#include <BWAPI/Client/BulletData.h>
#include <cstddef>
#include <cstdint>

namespace bullet_snapshot {

inline constexpr int k_max_bullets = 100;
inline constexpr std::size_t k_cbullet_size = snapshot_convert::k_cbullet_size;

// Zero-init every slot (exists=false). Call each frame when the live pool is unbound.
inline void clear_all(BWAPI::BulletData (&bullets)[k_max_bullets]) {
  for (auto& b : bullets) b = {};
}

// Map one raw CBullet into out. source_unit_id / target_unit_id must already be
// BWAPI unit ids, or -1 when the pointer is null / unknown (map failure).
inline void fill_slot(BWAPI::BulletData& out, int id, const std::uint8_t* raw,
                      std::size_t raw_bytes, int source_unit_id, int target_unit_id,
                      int self_player) {
  out = {};
  out.id = id;
  out.source = source_unit_id;
  out.target = target_unit_id;
  if (!raw || raw_bytes < k_cbullet_size) {
    out.exists = false;
    return;
  }
  const auto view = snapshot_convert::parse_cbullet(raw);
  snapshot_convert::fill_bullet_data(out, id, view, source_unit_id, target_unit_id,
                                     self_player);
}

// Resolve a CBullet unit pointer to a BWAPI unit id. Null or unknown → -1.
template <typename ResolveFn>
inline int resolve_unit_id(std::uint32_t unit_ptr, ResolveFn&& resolve) {
  if (unit_ptr == 0) return -1;
  const int id = static_cast<int>(resolve(unit_ptr));
  return id;
}

// Fill bullets[0..count) from raw CBullet records; remaining slots cleared.
// resolve(unit_ptr) → BWAPI unit id, or a negative value on failure (normalized to -1).
// Returns the number of slots written from raws (capped at k_max_bullets).
template <typename ResolveFn>
inline int fill_from_raw_list(BWAPI::BulletData (&bullets)[k_max_bullets],
                              const std::uint8_t* const* raws, int count,
                              ResolveFn&& resolve, int self_player) {
  clear_all(bullets);
  if (!raws || count <= 0) return 0;
  const int n = count < k_max_bullets ? count : k_max_bullets;
  for (int i = 0; i < n; ++i) {
    if (!raws[i]) {
      bullets[i].id = i;
      bullets[i].source = -1;
      bullets[i].target = -1;
      bullets[i].exists = false;
      continue;
    }
    const auto view = snapshot_convert::parse_cbullet(raws[i]);
    int src = -1;
    int tgt = -1;
    if (view.source_unit != 0) {
      const int r = static_cast<int>(resolve(view.source_unit));
      src = r >= 0 ? r : -1;
    }
    if (view.target_unit != 0) {
      const int r = static_cast<int>(resolve(view.target_unit));
      tgt = r >= 0 ? r : -1;
    }
    snapshot_convert::fill_bullet_data(bullets[i], i, view, src, tgt, self_player);
  }
  return n;
}

}  // namespace bullet_snapshot
