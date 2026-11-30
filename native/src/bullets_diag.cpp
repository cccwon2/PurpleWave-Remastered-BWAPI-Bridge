#include "bullets_diag.h"

#include <Windows.h>

#include <atomic>
#include <cstring>

namespace bullets_diag {
namespace {

FILE* g_log = nullptr;
std::atomic<int> g_dumps{0};
int g_last_dump_frame = -100000;

struct AttackNote {
  int frame = 0;
  int unit_id = 0;
  int unit_type = 0;
  std::uint32_t unit_ptr = 0;
  int pos_x = 0;
  int pos_y = 0;
};
AttackNote g_notes[k_max_attack_notes]{};
int g_note_count = 0;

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

bool looks_like_user_ptr(std::uint32_t p) {
  return p >= 0x10000u && p < 0xFFF00000u;
}

void hex_append(char* out, std::size_t cap, std::size_t& used, const std::uint8_t* bytes,
                std::size_t n) {
  for (std::size_t i = 0; i < n; ++i) {
    if (used + 2 >= cap) return;
    std::snprintf(out + used, cap - used, "%02x", bytes[i]);
    used += 2;
  }
}

int matching_note(std::uint32_t source_unit) {
  for (int i = 0; i < g_note_count; ++i) {
    if (g_notes[i].unit_ptr == source_unit) return i;
  }
  return -1;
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

void note_attack_start(int frame, int unit_id, int unit_type, std::uint32_t unit_ptr,
                       int pos_x, int pos_y) {
  if (!enabled()) return;
  if (!is_ranged_probe_type(unit_type)) return;
  if (unit_ptr == 0) return;
  if (g_note_count >= k_max_attack_notes) {
    // Drop oldest.
    for (int i = 1; i < k_max_attack_notes; ++i) g_notes[i - 1] = g_notes[i];
    g_note_count = k_max_attack_notes - 1;
  }
  g_notes[g_note_count++] = AttackNote{frame, unit_id, unit_type, unit_ptr, pos_x, pos_y};
}

void maybe_dump(int frame, std::uint32_t first_active_unit_slot) {
  if (!enabled()) return;
  if (!g_log) return;
  if (g_dumps.load(std::memory_order_relaxed) >= k_max_dumps) return;
  if (first_active_unit_slot == 0) return;
  if (frame - g_last_dump_frame < k_summary_interval_frames) return;
  // Prefer dumping when we recently saw a ranged attack start.
  bool recent_attack = false;
  for (int i = 0; i < g_note_count; ++i) {
    if (frame - g_notes[i].frame <= k_summary_interval_frames) {
      recent_attack = true;
      break;
    }
  }
  if (!recent_attack && g_note_count == 0) {
    // Still allow a sparse baseline dump every ~1s after the first note window
    // once operators have fired; until then wait for an attack.
    return;
  }
  if (!recent_attack) return;

  const int dump_i = g_dumps.fetch_add(1, std::memory_order_relaxed);
  if (dump_i >= k_max_dumps) return;
  g_last_dump_frame = frame;

  std::fprintf(g_log,
      "{\"stage\":\"bullets_diag\",\"frame\":%d,\"dump\":%d,"
      "\"first_active_unit_slot\":\"0x%08x\","
      "\"note\":\"Case B discovery — no GameData.bullets fill; classic offsets are hypothesis\","
      "\"attack_notes\":[",
      frame, dump_i, first_active_unit_slot);
  for (int i = 0; i < g_note_count; ++i) {
    if (i) std::fputc(',', g_log);
    const auto& n = g_notes[i];
    std::fprintf(g_log,
        "{\"frame\":%d,\"unit\":%d,\"type\":%d,\"ptr\":\"0x%08x\",\"x\":%d,\"y\":%d}",
        n.frame, n.unit_id, n.unit_type, n.unit_ptr, n.pos_x, n.pos_y);
  }
  std::fprintf(g_log, "],\"candidates\":[");

  bool first = true;
  int source_hits = 0;
  for (int slot = k_slot_scan_lo; slot <= k_slot_scan_hi; ++slot) {
    const std::uint32_t slot_addr =
        first_active_unit_slot + static_cast<std::uint32_t>(slot * 4);
    std::uint32_t head = 0;
    if (!safe_copy(&head, reinterpret_cast<const void*>(static_cast<uintptr_t>(slot_addr)),
                   sizeof(head))) {
      continue;
    }
    if (!looks_like_user_ptr(head)) continue;

    // Walk a short linked list via classic next@+4 hypothesis; dump first node hex.
    std::uint32_t cur = head;
    int walk = 0;
    int matched = 0;
    char first_hex[k_cbullet_size * 2 + 1]{};
    HypothesisFields first_hyp{};
    bool first_ok = false;
    while (walk < k_max_list_walk && looks_like_user_ptr(cur)) {
      std::uint8_t raw[k_cbullet_size]{};
      if (!safe_copy(raw, reinterpret_cast<const void*>(static_cast<uintptr_t>(cur)),
                     k_cbullet_size)) {
        break;
      }
      const auto hyp = parse_hypothesis(raw, k_cbullet_size);
      if (walk == 0) {
        first_ok = true;
        first_hyp = hyp;
        std::size_t hu = 0;
        hex_append(first_hex, sizeof(first_hex), hu, raw, k_cbullet_size);
      }
      if (matching_note(hyp.source_unit) >= 0) ++matched;
      std::uint32_t next = 0;
      std::memcpy(&next, raw + 4, 4);  // classic next @ +0x04
      if (next == cur) break;
      cur = next;
      ++walk;
    }
    if (!first_ok || walk == 0) continue;
    if (matched) source_hits += matched;

    if (!first) std::fputc(',', g_log);
    first = false;
    std::fprintf(g_log,
        "{\"slot_rel\":%d,\"slot_addr\":\"0x%08x\",\"head\":\"0x%08x\","
        "\"walk\":%d,\"source_matches\":%d,"
        "\"hyp\":{\"exists\":%u,\"pos_x\":%u,\"pos_y\":%u,\"player\":%u,"
        "\"weapon\":%u,\"removeTimer\":%u,\"source\":\"0x%08x\",\"target\":\"0x%08x\"},"
        "\"hex\":\"%s\"}",
        slot, slot_addr, head, walk, matched, first_hyp.exists, first_hyp.pos_x,
        first_hyp.pos_y, static_cast<unsigned>(first_hyp.player),
        static_cast<unsigned>(first_hyp.weapon_type),
        static_cast<unsigned>(first_hyp.remove_timer), first_hyp.source_unit,
        first_hyp.target_unit, first_hex);
  }

  std::fprintf(g_log, "],\"source_hit_nodes\":%d}\n", source_hits);
  std::fflush(g_log);

  // Clear stale notes after a dump so the next window is fresh.
  g_note_count = 0;
}

}  // namespace bullets_diag
