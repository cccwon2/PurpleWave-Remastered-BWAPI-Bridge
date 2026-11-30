#include "bullets_reader.h"
#include "bullet_snapshot.h"
#include "scr_layout.h"

#include <Windows.h>

#include <atomic>
#include <cstring>

namespace bullets_reader {
namespace {

std::atomic<FILE*> g_log{nullptr};
std::atomic<std::uint32_t> g_cached_pool_base{0};
std::atomic<bool> g_pool_resolved_logged{false};
std::atomic<bool> g_active_seen_logged{false};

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

std::uint32_t module_base() {
  HMODULE mod = GetModuleHandleW(nullptr);
  return static_cast<std::uint32_t>(reinterpret_cast<uintptr_t>(mod));
}

// Once per match: free-list → pool_base. Retries each frame until bounds lock.
std::uint32_t resolve_pool_base() {
  const std::uint32_t cached = g_cached_pool_base.load(std::memory_order_acquire);
  if (cached != 0) return cached;

  const std::uint32_t base = module_base();
  if (base == 0) return 0;
  const std::uint32_t free_slot = base + k_first_free_bullet_rva;

  std::uint32_t free_head = 0;
  if (!read_u32(free_slot, &free_head)) return 0;
  if (free_head == 0 || !looks_like_user_ptr(free_head)) return 0;

  std::uint32_t free_nodes[k_max_bullets]{};
  int free_len = 0;
  if (!walk_free_list(free_head, free_nodes, &free_len)) return 0;

  std::uint32_t pool_min = 0;
  std::uint32_t pool_max = 0;
  if (!derive_pool_bounds(free_nodes, free_len, &pool_min, &pool_max)) return 0;

  g_cached_pool_base.store(pool_min, std::memory_order_release);
  FILE* log = g_log.load(std::memory_order_acquire);
  if (!g_pool_resolved_logged.exchange(true) && log) {
    std::fprintf(log,
                 "{\"stage\":\"%s\",\"pool_base\":%u,\"pool_base_hex\":\"0x%08x\","
                 "\"free_count\":%d,\"free_slot_rva\":%u}\n",
                 k_pool_resolved_stage, pool_min, pool_min, free_len,
                 k_first_free_bullet_rva);
    std::fflush(log);
  }
  return pool_min;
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

void set_log(FILE* f) { g_log.store(f, std::memory_order_release); }

void reset_match_cache() {
  g_cached_pool_base.store(0, std::memory_order_release);
  g_pool_resolved_logged.store(false, std::memory_order_release);
  g_active_seen_logged.store(false, std::memory_order_release);
}

int fill_from_pool(BWAPI::BulletData (&bullets)[k_max_bullets], ResolveFn resolve, void* ctx,
                   int self_player, int frame) {
  bullet_snapshot::clear_all(bullets);

  const std::uint32_t pool_base = resolve_pool_base();
  if (pool_base == 0) return 0;

  // Single bulk SEH copy of the contiguous 100-slot pool; fall back per-slot.
  constexpr std::size_t k_pool_bytes =
      static_cast<std::size_t>(k_max_bullets) * k_cbullet_size;
  alignas(std::uint32_t) std::uint8_t pool_buf[k_pool_bytes]{};
  const bool bulk_ok =
      looks_like_user_ptr(pool_base) &&
      safe_copy(pool_buf, reinterpret_cast<const void*>(static_cast<uintptr_t>(pool_base)),
                k_pool_bytes);

  int active = 0;
  FILE* log = g_log.load(std::memory_order_acquire);
  for (int i = 0; i < k_max_bullets; ++i) {
    std::uint8_t raw[k_cbullet_size]{};
    bool got = false;
    if (bulk_ok) {
      std::memcpy(raw, pool_buf + static_cast<std::size_t>(i) * k_cbullet_size,
                  k_cbullet_size);
      got = true;
    } else {
      const std::uint32_t addr =
          pool_base + static_cast<std::uint32_t>(i) * static_cast<std::uint32_t>(k_cbullet_size);
      got = read_node(addr, raw);
    }
    if (!got || !slot_looks_active(raw, k_cbullet_size)) {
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
    ++active;

    if (!g_active_seen_logged.exchange(true) && log) {
      std::fprintf(log,
                   "{\"stage\":\"%s\",\"frame\":%d,\"slot\":%d,\"player\":%u,"
                   "\"weapon_type\":%u,\"x\":%u,\"y\":%u,\"source\":%d,\"target\":%d}\n",
                   k_pool_active_seen_stage, frame, i, static_cast<unsigned>(view.player),
                   static_cast<unsigned>(view.weapon_type),
                   static_cast<unsigned>(view.position_x),
                   static_cast<unsigned>(view.position_y), src, tgt);
      std::fflush(log);
    }
  }
  return active;
}

}  // namespace bullets_reader
