#include "isattackframe_diag.h"

#include <Windows.h>

#include <atomic>
#include <cstring>

namespace isattackframe_diag {
namespace {

FILE* g_log = nullptr;
std::atomic<int> g_dumps{0};

// IsBadReadPtr + SEH memcpy — never throw / never crash the SCR host.
bool readable(const void* p, std::size_t n) {
  if (!p || n == 0) return false;
  if (IsBadReadPtr(p, n)) return false;
  return true;
}

int seh_memcpy(void* dst, const void* src, std::size_t n) {
  __try {
    std::memcpy(dst, src, n);
    return 1;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}

bool safe_copy(void* dst, const void* src, std::size_t n) {
  if (!readable(src, n)) return false;
  return seh_memcpy(dst, src, n) != 0;
}

void hex_append(char* out, std::size_t cap, std::size_t& used, const std::uint8_t* bytes,
                std::size_t n) {
  for (std::size_t i = 0; i < n; ++i) {
    if (used + 2 >= cap) return;
    std::snprintf(out + used, cap - used, "%02x", bytes[i]);
    used += 2;
  }
}

bool looks_like_user_ptr(std::uint32_t p) {
  // Reject null and obvious low/kernel-ish values; still validated by safe_copy.
  return p >= 0x10000u && p < 0xFFF00000u;
}

}  // namespace

bool enabled() {
  static const int v = [] {
    char buf[16]{};
    const DWORD n = GetEnvironmentVariableA(k_env_name, buf, static_cast<DWORD>(sizeof(buf)));
    if (n == 0 || n >= sizeof(buf)) return 0;
    return (buf[0] == '1' && buf[1] == '\0') ? 1 : 0;
  }();
  return v != 0;
}

void set_log(FILE* f) { g_log = f; }

void maybe_dump(int frame, int unit_id, int unit_type, std::uint32_t unit_ptr,
                std::uint32_t sprite, int ground_cd, int old_ground_cd, int air_cd,
                int old_air_cd) {
  if (!enabled()) return;
  if (!g_log) return;
  if (g_dumps.load(std::memory_order_relaxed) >= k_max_dumps) return;
  if (!is_target_unit_type(unit_type)) return;
  if (!is_attack_start(ground_cd, old_ground_cd, air_cd, old_air_cd)) return;
  if (sprite == 0) return;

  std::uint8_t sprite_bytes[k_sprite_bytes]{};
  if (!safe_copy(sprite_bytes, reinterpret_cast<const void*>(static_cast<uintptr_t>(sprite)),
                 k_sprite_bytes)) {
    const int n = g_dumps.fetch_add(1, std::memory_order_relaxed);
    if (n < k_max_dumps) {
      std::fprintf(g_log,
          "{\"stage\":\"isattackframe_diag\",\"frame\":%d,\"unit\":%d,\"type\":%d,"
          "\"unit_ptr\":\"0x%08x\",\"sprite\":\"0x%08x\",\"error\":\"sprite_unreadable\","
          "\"gcd\":%d,\"ogcd\":%d,\"acd\":%d,\"oacd\":%d}\n",
          frame, unit_id, unit_type, unit_ptr, sprite, ground_cd, old_ground_cd, air_cd,
          old_air_cd);
      std::fflush(g_log);
    }
    return;
  }

  char sprite_hex[k_sprite_bytes * 2 + 1]{};
  std::size_t hex_used = 0;
  hex_append(sprite_hex, sizeof(sprite_hex), hex_used, sprite_bytes, k_sprite_bytes);

  const int n = g_dumps.fetch_add(1, std::memory_order_relaxed);
  if (n >= k_max_dumps) return;

  std::fprintf(g_log,
      "{\"stage\":\"isattackframe_diag\",\"frame\":%d,\"unit\":%d,\"type\":%d,"
      "\"unit_ptr\":\"0x%08x\",\"sprite\":\"0x%08x\",\"sprite_hex\":\"%s\","
      "\"gcd\":%d,\"ogcd\":%d,\"acd\":%d,\"oacd\":%d,\"note\":"
      "\"look for anim u8 GndAttkInit=0x02 GndAttkRpt=0x05 AirAttkInit=0x03 AirAttkRpt=0x06\","
      "\"candidates\":[",
      frame, unit_id, unit_type, unit_ptr, sprite, sprite_hex, ground_cd, old_ground_cd,
      air_cd, old_air_cd);

  bool first = true;
  for (std::size_t off = k_cand_lo; off + 4 <= k_cand_hi; off += 4) {
    std::uint32_t cand = 0;
    std::memcpy(&cand, sprite_bytes + off, 4);
    if (!looks_like_user_ptr(cand)) continue;

    std::uint8_t image[k_image_front]{};
    const bool ok = safe_copy(image, reinterpret_cast<const void*>(static_cast<uintptr_t>(cand)),
                              k_image_front);
    if (!first) std::fputc(',', g_log);
    first = false;
    if (!ok) {
      std::fprintf(g_log,
          "{\"sprite_off\":%u,\"ptr\":\"0x%08x\",\"readable\":false}",
          static_cast<unsigned>(off), cand);
      continue;
    }
    char image_hex[k_image_front * 2 + 1]{};
    std::size_t ih = 0;
    hex_append(image_hex, sizeof(image_hex), ih, image, k_image_front);
    std::fprintf(g_log,
        "{\"sprite_off\":%u,\"ptr\":\"0x%08x\",\"readable\":true,\"image_hex\":\"%s\"}",
        static_cast<unsigned>(off), cand, image_hex);
  }

  std::fprintf(g_log, "]}\n");
  std::fflush(g_log);
}

}  // namespace isattackframe_diag
