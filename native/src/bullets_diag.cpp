#include "bullets_diag.h"

#include <Windows.h>

#include <atomic>
#include <cstring>

namespace bullets_diag {
namespace {

FILE* g_log = nullptr;
std::atomic<int> g_dumps{0};
int g_last_dump_frame = -100000;

std::atomic<int> g_data_scans{0};
int g_last_data_scan_frame = -100000;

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

// In-image .data slots are mapped readable; SEH alone avoids IsBadReadPtr cost.
bool safe_copy_mapped(void* dst, const void* src, std::size_t n) {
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

bool recent_attack_notes(int frame) {
  for (int i = 0; i < g_note_count; ++i) {
    if (frame - g_notes[i].frame <= k_data_scan_cooldown_frames) return true;
  }
  return false;
}

bool pe_data_range(uintptr_t& start, uintptr_t& end, std::uint32_t& module_base) {
  HMODULE mod = GetModuleHandleW(nullptr);
  if (!mod) return false;
  module_base = static_cast<std::uint32_t>(reinterpret_cast<uintptr_t>(mod));
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(mod);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(
      reinterpret_cast<const std::uint8_t*>(mod) + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
  const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
  for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
    char name[9]{};
    std::memcpy(name, sec[i].Name, 8);
    if (std::strcmp(name, ".data") != 0) continue;
    start = reinterpret_cast<uintptr_t>(mod) + sec[i].VirtualAddress;
    DWORD sz = sec[i].Misc.VirtualSize;
    if (sec[i].SizeOfRawData > sz) sz = sec[i].SizeOfRawData;
    end = start + sz;
    return end > start;
  }
  return false;
}

int collect_active_units(std::uint32_t head, std::uint32_t* out, int cap) {
  if (!out || cap <= 0 || !looks_like_user_ptr(head)) return 0;
  int n = 0;
  std::uint32_t cur = head;
  while (n < cap && looks_like_user_ptr(cur)) {
    // Cycle check against collected.
    for (int i = 0; i < n; ++i) {
      if (out[i] == cur) return n;
    }
    out[n++] = cur;
    std::uint32_t next = 0;
    if (!safe_copy(&next, reinterpret_cast<const void*>(static_cast<uintptr_t>(cur + 4)),
                   sizeof(next))) {
      break;
    }
    if (next == cur) break;
    cur = next;
  }
  return n;
}

struct DataCand {
  std::uint32_t slot_rva = 0;
  std::uint32_t head = 0;
  int list_len = 0;
  int source_offset = -1;
  bool firing_unit_hit = false;
  int rank = 0;
  char node_hex[k_node_hex_bytes * 2 + 1]{};
};

bool walk_bullet_list(std::uint32_t head, std::size_t next_off, int* out_len) {
  if (out_len) *out_len = 0;
  if (!looks_like_user_ptr(head) || (next_off != k_link_prev && next_off != k_link_next)) {
    return false;
  }
  std::uint32_t seen[k_max_data_list_walk]{};
  int len = 0;
  std::uint32_t cur = head;
  while (len < k_max_data_list_walk && looks_like_user_ptr(cur)) {
    for (int i = 0; i < len; ++i) {
      if (seen[i] == cur) return false;  // cycle
    }
    seen[len++] = cur;
    std::uint8_t link[8]{};
    if (!safe_copy(link, reinterpret_cast<const void*>(static_cast<uintptr_t>(cur)),
                   sizeof(link))) {
      return false;
    }
    const std::uint32_t next = rd32_le(link, next_off);
    if (next == 0) break;
    if (next == cur) return false;
    cur = next;
  }
  if (len < 1 || len > k_max_data_list_walk) return false;
  // Cap: require successful walk ended (null terminator or max) without overflow fail.
  if (out_len) *out_len = len;
  return true;
}

bool try_list_from_head(std::uint32_t head, int* out_len, std::size_t* out_next_off,
                        bool* out_prev_null) {
  std::uint32_t prev = 0xFFFFFFFFu;
  std::uint8_t head8[8]{};
  if (!safe_copy(head8, reinterpret_cast<const void*>(static_cast<uintptr_t>(head)),
                 sizeof(head8))) {
    return false;
  }
  prev = rd32_le(head8, k_link_prev);
  const bool prev_null = (prev == 0);
  if (out_prev_null) *out_prev_null = prev_null;

  // Prefer next@+0x04 when prev==null; always try +0x04 first, then +0x00.
  const std::size_t first = k_link_next;
  const std::size_t second = k_link_prev;
  int len = 0;
  if (walk_bullet_list(head, first, &len)) {
    if (out_len) *out_len = len;
    if (out_next_off) *out_next_off = first;
    return true;
  }
  if (walk_bullet_list(head, second, &len)) {
    if (out_len) *out_len = len;
    if (out_next_off) *out_next_off = second;
    return true;
  }
  return false;
}

void insert_candidate(DataCand* cands, int* cand_n, const DataCand& c) {
  if (!cands || !cand_n) return;
  if (*cand_n < k_max_data_candidates) {
    cands[(*cand_n)++] = c;
  } else {
    // Replace weakest if stronger.
    int worst = 0;
    for (int i = 1; i < k_max_data_candidates; ++i) {
      if (cands[i].rank < cands[worst].rank) worst = i;
    }
    if (c.rank > cands[worst].rank) cands[worst] = c;
  }
  // Keep sorted best-first (small N).
  for (int i = 0; i < *cand_n; ++i) {
    for (int j = i + 1; j < *cand_n; ++j) {
      if (cands[j].rank > cands[i].rank) {
        DataCand tmp = cands[i];
        cands[i] = cands[j];
        cands[j] = tmp;
      }
    }
  }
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

void maybe_data_scan(int frame, std::uint32_t first_active_unit_slot) {
  if (!enabled()) return;
  if (!g_log) return;
  if (g_data_scans.load(std::memory_order_relaxed) >= k_max_data_scans) return;
  if (first_active_unit_slot == 0) return;
  if (frame - g_last_data_scan_frame < k_data_scan_cooldown_frames) return;
  // Trigger only when a unit's weapon cooldown rose recently (attack notes).
  if (!recent_attack_notes(frame)) return;

  uintptr_t data_lo = 0;
  uintptr_t data_hi = 0;
  std::uint32_t module_base = 0;
  if (!pe_data_range(data_lo, data_hi, module_base)) return;

  const int scan_i = g_data_scans.fetch_add(1, std::memory_order_relaxed);
  if (scan_i >= k_max_data_scans) return;
  g_last_data_scan_frame = frame;

  // Collect active unit pointers (exclude these as list heads).
  std::uint32_t first_unit = 0;
  if (!safe_copy(&first_unit,
                 reinterpret_cast<const void*>(static_cast<uintptr_t>(first_active_unit_slot)),
                 sizeof(first_unit))) {
    first_unit = 0;
  }
  std::uint32_t active[k_max_active_units_diag]{};
  const int active_n = collect_active_units(first_unit, active, k_max_active_units_diag);

  std::uint32_t firing[k_max_attack_notes]{};
  int firing_n = 0;
  for (int i = 0; i < g_note_count && firing_n < k_max_attack_notes; ++i) {
    if (g_notes[i].unit_ptr == 0) continue;
    firing[firing_n++] = g_notes[i].unit_ptr;
  }

  DataCand cands[k_max_data_candidates]{};
  int cand_n = 0;

  // Align start to 4 bytes within [.data start, end).
  uintptr_t slot = data_lo;
  if (slot & 3u) slot = (slot + 3u) & ~uintptr_t(3u);
  for (; slot + 4 <= data_hi; slot += 4) {
    std::uint32_t head = 0;
    if (!safe_copy_mapped(&head, reinterpret_cast<const void*>(slot), sizeof(head))) {
      continue;
    }
    if (!looks_like_user_ptr(head)) continue;
    if (!is_aligned_u32(head)) continue;
    // Exclude CUnit list heads already on the active_units chain.
    if (ptr_in_set(head, active, active_n)) continue;

    int list_len = 0;
    std::size_t next_off = k_link_next;
    bool prev_null = false;
    if (!try_list_from_head(head, &list_len, &next_off, &prev_null)) continue;
    if (list_len < 1 || list_len > k_max_data_list_walk) continue;
    // Prefer prev==null heads (classic list head); still accept others at lower rank.
    (void)next_off;

    std::uint8_t node[k_node_scan_bytes]{};
    if (!safe_copy(node, reinterpret_cast<const void*>(static_cast<uintptr_t>(head)),
                   sizeof(node))) {
      continue;
    }
    const SourceScanHit hit =
        scan_node_unit_ptrs(node, sizeof(node), firing, firing_n, active, active_n);
    if (hit.source_offset < 0) continue;  // need a unit ptr in +0x40..+0x90

    DataCand c;
    c.slot_rva = slot_rva(static_cast<std::uint32_t>(slot), module_base);
    c.head = head;
    c.list_len = list_len;
    c.source_offset = hit.source_offset;
    c.firing_unit_hit = hit.firing_unit_hit;
    // Prefer prev-null heads slightly.
    c.rank = candidate_rank_key(hit.firing_unit_hit, true, list_len) + (prev_null ? 50 : 0);
    std::size_t hu = 0;
    hex_append(c.node_hex, sizeof(c.node_hex), hu, node, k_node_scan_bytes);
    insert_candidate(cands, &cand_n, c);
  }

  std::fprintf(g_log,
      "{\"stage\":\"bullets_data_scan\",\"frame\":%d,\"scan\":%d,"
      "\"module_base\":\"0x%08x\",\"data_lo\":\"0x%08x\",\"data_hi\":\"0x%08x\","
      "\"active_units\":%d,\"firing_units\":%d,"
      "\"note\":\"PE .data scan for first_active_bullet slot RVA; no GameData.bullets fill\","
      "\"candidates\":[",
      frame, scan_i, module_base, static_cast<std::uint32_t>(data_lo),
      static_cast<std::uint32_t>(data_hi), active_n, firing_n);
  for (int i = 0; i < cand_n; ++i) {
    if (i) std::fputc(',', g_log);
    const auto& c = cands[i];
    std::fprintf(g_log,
        "{\"slot_rva\":\"0x%08x\",\"head\":\"0x%08x\",\"list_len\":%d,"
        "\"source_offset\":%d,\"firing_unit_hit\":%s,\"node_hex\":\"%s\"}",
        c.slot_rva, c.head, c.list_len, c.source_offset,
        c.firing_unit_hit ? "true" : "false", c.node_hex);
  }
  std::fprintf(g_log, "]}\n");
  std::fflush(g_log);
}

}  // namespace bullets_diag
