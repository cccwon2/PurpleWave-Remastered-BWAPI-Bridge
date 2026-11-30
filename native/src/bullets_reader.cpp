#include "bullets_reader.h"
#include "bullet_snapshot.h"
#include "scr_layout.h"

#include <Windows.h>

#include <atomic>
#include <cstring>

namespace bullets_reader {
namespace {

FILE* g_log = nullptr;
std::atomic<std::uint32_t> g_cached_slot_rva{0};
std::atomic<bool> g_resolve_logged{false};

int seh_memcpy(void* dst, const void* src, std::size_t n) {
  __try {
    std::memcpy(dst, src, n);
    return 1;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}

bool safe_copy(void* dst, const void* src, std::size_t n) {
  if (!dst || !src || n == 0) return false;
  return seh_memcpy(dst, src, n) != 0;
}

bool looks_like_user_ptr(std::uint32_t p) {
  return p >= 0x10000u && p < 0xFFF00000u;
}

bool read_u32(std::uint32_t addr, std::uint32_t* out) {
  if (!out) return false;
  return safe_copy(out, reinterpret_cast<const void*>(static_cast<uintptr_t>(addr)),
                   sizeof(*out));
}

bool read_node(std::uint32_t addr, std::uint8_t* raw) {
  if (!raw || !looks_like_user_ptr(addr)) return false;
  return safe_copy(raw, reinterpret_cast<const void*>(static_cast<uintptr_t>(addr)),
                   k_cbullet_size);
}

// Walk first_free_bullet next-chain. Free nodes need not look "active"; only
// pointer validity + cycle checks. Consecutive free links may skip slots.
bool walk_free_list(std::uint32_t head, std::uint32_t* out_nodes, int* out_len) {
  if (out_len) *out_len = 0;
  if (!looks_like_user_ptr(head) || !out_nodes) return false;
  std::uint32_t cur = head;
  int len = 0;
  while (len < k_max_bullets && looks_like_user_ptr(cur)) {
    for (int i = 0; i < len; ++i) {
      if (out_nodes[i] == cur) return false;  // cycle
    }
    out_nodes[len++] = cur;
    std::uint8_t link[8]{};
    if (!safe_copy(link, reinterpret_cast<const void*>(static_cast<uintptr_t>(cur)),
                   sizeof(link))) {
      return false;
    }
    const std::uint32_t next = rd32_le(link, Off::next);
    if (next == 0) break;
    if (next == cur) return false;
    cur = next;
  }
  if (len < 1 || len > k_max_bullets) return false;
  if (out_len) *out_len = len;
  return true;
}

bool walk_active_list(std::uint32_t head, std::uint32_t* out_nodes, int* out_len,
                      std::uint32_t pool_min, std::uint32_t pool_max) {
  if (out_len) *out_len = 0;
  if (!looks_like_user_ptr(head) || !out_nodes) return false;
  std::uint32_t cur = head;
  int len = 0;
  while (len < k_max_bullets && looks_like_user_ptr(cur)) {
    for (int i = 0; i < len; ++i) {
      if (out_nodes[i] == cur) return false;  // cycle
    }
    if (len > 0 && !node_stride_ok(out_nodes[len - 1], cur)) return false;
    if (!addr_in_bullet_pool(cur, pool_min, pool_max)) return false;
    out_nodes[len++] = cur;
    std::uint8_t link[8]{};
    if (!safe_copy(link, reinterpret_cast<const void*>(static_cast<uintptr_t>(cur)),
                   sizeof(link))) {
      return false;
    }
    const std::uint32_t next = rd32_le(link, Off::next);
    if (next == 0) break;
    if (next == cur) return false;
    cur = next;
  }
  if (len < 1 || len > k_max_bullets) return false;
  if (out_len) *out_len = len;
  return validate_active_chain_in_pool(out_nodes, len, k_max_bullets, pool_min, pool_max) ==
         len;
}

bool derive_live_pool(std::uint32_t free_slot, std::uint32_t* out_min,
                      std::uint32_t* out_max) {
  if (!out_min || !out_max) return false;
  std::uint32_t free_head = 0;
  if (!read_u32(free_slot, &free_head)) return false;
  if (free_head == 0 || !looks_like_user_ptr(free_head)) return false;
  std::uint32_t free_nodes[k_max_bullets]{};
  int free_len = 0;
  if (!walk_free_list(free_head, free_nodes, &free_len)) return false;
  return derive_pool_bounds(free_nodes, free_len, out_min, out_max);
}

bool probe_slot(std::uint32_t slot_addr, std::uint32_t pool_min, std::uint32_t pool_max,
                std::uint32_t* out_head, int* out_len, std::uint8_t* out_raw) {
  std::uint32_t head = 0;
  if (!read_u32(slot_addr, &head)) return false;
  if (head == 0 || !looks_like_user_ptr(head)) return false;
  std::uint8_t raw[k_cbullet_size]{};
  if (!read_node(head, raw)) return false;
  if (!active_head_candidate_ok(head, raw, k_cbullet_size, pool_min, pool_max)) return false;
  std::uint32_t nodes[k_max_bullets]{};
  int len = 0;
  if (!walk_active_list(head, nodes, &len, pool_min, pool_max)) return false;
  if (out_head) *out_head = head;
  if (out_len) *out_len = len;
  if (out_raw) std::memcpy(out_raw, raw, k_cbullet_size);
  return true;
}

std::uint32_t module_base() {
  HMODULE mod = GetModuleHandleW(nullptr);
  return static_cast<std::uint32_t>(reinterpret_cast<uintptr_t>(mod));
}

// One-shot resolve near first_free_bullet. Caches slot RVA on success.
std::uint32_t resolve_active_slot_rva() {
  const std::uint32_t cached = g_cached_slot_rva.load(std::memory_order_acquire);
  if (cached != 0) return cached;

  // Only attempt resolve once we've never succeeded; retry each frame until found
  // (bullets may be absent at match start).
  const std::uint32_t base = module_base();
  if (base == 0) return 0;
  const std::uint32_t free_slot = base + k_first_free_bullet_rva;

  std::uint32_t pool_min = 0;
  std::uint32_t pool_max = 0;
  if (!derive_live_pool(free_slot, &pool_min, &pool_max)) return 0;

  int deltas[16]{};
  const int n = ordered_slot_deltas(deltas, 16);
  for (int i = 0; i < n; ++i) {
    const std::int32_t d = deltas[i];
    const std::uint32_t slot = static_cast<std::uint32_t>(static_cast<std::int32_t>(free_slot) + d);
    // Exclude the free-bullet slot itself.
    if (slot == free_slot) continue;
    std::uint32_t head = 0;
    int len = 0;
    std::uint8_t head_raw[k_cbullet_size]{};
    if (!probe_slot(slot, pool_min, pool_max, &head, &len, head_raw)) continue;
    const std::uint32_t rva = slot - base;
    g_cached_slot_rva.store(rva, std::memory_order_release);
    if (!g_resolve_logged.exchange(true) && g_log) {
      const std::uint8_t weapon_type = head_raw[Off::weapon_type];
      const std::uint8_t player = head_raw[Off::player];
      std::fprintf(g_log,
                   "{\"stage\":\"%s\",\"slot_rva\":%u,\"slot_rva_hex\":\"0x%08x\","
                   "\"delta\":%d,\"head\":%u,\"list_len\":%d,"
                   "\"free_slot_rva\":%u,\"pool_min\":%u,\"pool_max\":%u,"
                   "\"weapon_type\":%u,\"player\":%u}\n",
                   k_resolved_stage, rva, rva, d, head, len, k_first_free_bullet_rva,
                   pool_min, pool_max, static_cast<unsigned>(weapon_type),
                   static_cast<unsigned>(player));
      std::fflush(g_log);
    }
    return rva;
  }
  return 0;
}

std::uint8_t read_sprite_visibility(std::uint32_t sprite) {
  if (!looks_like_user_ptr(sprite)) return 0;
  std::uint8_t vis = 0;
  if (!safe_copy(&vis,
                 reinterpret_cast<const void*>(
                     static_cast<uintptr_t>(sprite + layout::Sprite::visibility_mask)),
                 sizeof(vis))) {
    return 0;
  }
  return vis;
}

}  // namespace

void set_log(FILE* f) { g_log = f; }

int fill_from_active_list(BWAPI::BulletData (&bullets)[k_max_bullets], ResolveFn resolve,
                          void* ctx, int self_player) {
  bullet_snapshot::clear_all(bullets);

  const std::uint32_t rva = resolve_active_slot_rva();
  if (rva == 0) return 0;

  const std::uint32_t base = module_base();
  if (base == 0) return 0;
  const std::uint32_t free_slot = base + k_first_free_bullet_rva;
  const std::uint32_t slot = base + rva;

  std::uint32_t pool_min = 0;
  std::uint32_t pool_max = 0;
  // Re-derive pool each frame so fill stays gated even after a cached slot RVA.
  if (!derive_live_pool(free_slot, &pool_min, &pool_max)) return 0;

  std::uint32_t head = 0;
  if (!read_u32(slot, &head)) return 0;
  // Empty active list → bullets already cleared.
  if (head == 0) return 0;
  if (!looks_like_user_ptr(head)) return 0;

  std::uint32_t nodes[k_max_bullets]{};
  int len = 0;
  if (!walk_active_list(head, nodes, &len, pool_min, pool_max)) return 0;

  for (int i = 0; i < len; ++i) {
    std::uint8_t raw[k_cbullet_size]{};
    if (!read_node(nodes[i], raw)) {
      bullets[i].id = i;
      bullets[i].source = -1;
      bullets[i].target = -1;
      bullets[i].exists = false;
      continue;
    }
    auto view = parse_cbullet_verified(raw, k_cbullet_size);
    if (view.sprite != 0) {
      view.sprite_visibility = read_sprite_visibility(view.sprite);
    }
    int src = -1;
    int tgt = -1;
    if (resolve) {
      src = map_unit_id(view.source_unit, [&](std::uint32_t p) { return resolve(ctx, p); });
      tgt = map_unit_id(view.target_unit, [&](std::uint32_t p) { return resolve(ctx, p); });
    }
    snapshot_convert::fill_bullet_data(bullets[i], i, view, src, tgt, self_player);
  }
  return len;
}

}  // namespace bullets_reader
