// Contract: rematch late connect at frame > 0 uses two rounds —
// handshake (no MatchStart) then MatchStart + unit birth reissue at 30s.
// Models bridge: ready_for_late_match_start(needs, pipe_detected, last_frame)
// → reset unit history → update(first=true). No SCR / no named pipes.
#include "jbwapi_late_connect.h"
#include "snapshot.h"
#include "snapshot_events.h"
#include <BWAPI/EventType.h>
#include <cstdio>
#include <vector>

namespace {
int failures = 0;
void expect(bool ok, const char* name) {
  if (!ok) {
    std::printf("FAIL %s\n", name);
    ++failures;
  } else {
    std::printf("OK %s\n", name);
  }
}
void expect_eq(int got, int want, const char* name) {
  if (got != want) {
    std::printf("FAIL %s got=%d want=%d\n", name, got, want);
    ++failures;
  } else {
    std::printf("OK %s=%d\n", name, got);
  }
}

struct Ev {
  BWAPI::EventType::Enum type;
  int v1;
  int v2;
};
using Log = std::vector<Ev>;

snapshot_events::Emit logger(Log& log) {
  return [&log](BWAPI::EventType::Enum t, int v1, int v2) { log.push_back({t, v1, v2}); };
}

bool seq_has(const Log& log, std::initializer_list<BWAPI::EventType::Enum> types) {
  size_t i = 0;
  for (auto t : types) {
    while (i < log.size() && log[i].type != t) ++i;
    if (i >= log.size()) return false;
    ++i;
  }
  return true;
}
}  // namespace

static void test_two_round_late_connect_gates() {
  using jbwapi_late_connect::is_late_connect_handshake_round;
  using jbwapi_late_connect::ready_for_late_match_start;
  using jbwapi_late_connect::should_reissue_match_start;

  // Menu-early: last_frame < 0 → neither round (natural first=true).
  expect(!is_late_connect_handshake_round(true, false, -1), "early: not handshake round");
  expect(!should_reissue_match_start(true, false, -1), "early: no reissue before detect");
  expect(!should_reissue_match_start(true, true, -1), "early: no reissue even after detect");
  expect(!ready_for_late_match_start(true, true, -1), "early: ready_for false");

  // Round 1: needs + !detected + last_frame>=0 → handshake only, NO MatchStart.
  expect(is_late_connect_handshake_round(true, false, 0), "round1 at frame0 boundary");
  expect(is_late_connect_handshake_round(true, false, 120), "round1 at frame>0");
  expect(!should_reissue_match_start(true, false, 120), "round1 must NOT reissue MatchStart");
  expect(!ready_for_late_match_start(true, false, 120), "round1 not ready_for MatchStart");

  // Round 2: needs + detected + last_frame>=0 → MatchStart reissue.
  expect(!is_late_connect_handshake_round(true, true, 120), "round2 not handshake");
  expect(should_reissue_match_start(true, true, 120), "round2 reissues MatchStart");
  expect(ready_for_late_match_start(true, true, 0), "round2 ready at frame0 boundary");
  expect(ready_for_late_match_start(true, true, 120), "round2 ready at frame>0");

  // After MatchStart ACK: needs cleared.
  expect(!is_late_connect_handshake_round(false, true, 120), "post-ACK not handshake");
  expect(!should_reissue_match_start(false, true, 120), "post-ACK no reissue");
  expect(!ready_for_late_match_start(false, true, 120), "post-ACK not ready");
}

static void test_menu_service_tick_gate() {
  using jbwapi_late_connect::should_service_menu_on_tick;
  // In-match: never service menu from this gate.
  expect(!should_service_menu_on_tick(true, false, false), "in-match frame tick no menu");
  expect(!should_service_menu_on_tick(false, false, false), "in-match non-frame no menu");
  // Post-match / pre-game while disconnected: non-frame ticks must accept.
  expect(should_service_menu_on_tick(false, false, true),
         "OOG disconnected non-frame tick services menu");
  expect(should_service_menu_on_tick(true, false, true),
         "OOG disconnected frame tick services menu");
  // Already connected: only frame ticks exchange (avoid non-frame flood).
  expect(!should_service_menu_on_tick(false, true, true),
         "OOG connected non-frame skips menu flood");
  expect(should_service_menu_on_tick(true, true, true),
         "OOG connected frame tick services menu");
}

static void test_late_matchstart_frame_selects_first_frame_wait() {
  using jbwapi_late_connect::is_late_connect_match_start_frame;
  using jbwapi_late_connect::select_frame_done_wait_ms;
  using jbwapi_late_connect::should_reissue_match_start;
  constexpr unsigned client_wait_ms = 3000;
  constexpr unsigned first_frame_wait_ms = 30000;

  // Round 2: needs + detected → reissue; this publish carries MatchStart.
  // Round-1 handshake already burned first_frame_done_pending_ (false here).
  expect(should_reissue_match_start(true, true, 50), "round2 gate true at frame>0");
  expect(is_late_connect_match_start_frame(true, true), "late MatchStart frame");
  expect_eq(static_cast<int>(select_frame_done_wait_ms(
                /*first_frame_done_pending=*/false,
                /*frame_has_match_start=*/true,
                /*client_needs_match_start=*/true, client_wait_ms, first_frame_wait_ms)),
            static_cast<int>(first_frame_wait_ms),
            "round2 MatchStart uses first_frame_wait_ms");

  // Round 1 handshake: pending extends wait; no MatchStart on the frame.
  expect_eq(static_cast<int>(select_frame_done_wait_ms(
                /*first_frame_done_pending=*/true,
                /*frame_has_match_start=*/false,
                /*client_needs_match_start=*/true, client_wait_ms, first_frame_wait_ms)),
            static_cast<int>(first_frame_wait_ms), "round1 handshake pending extends");

  // After round-1 ACK: pending false, needs still true, no MatchStart yet → 3s
  // (must NOT burn 30s on bare needs before round-2 fill).
  expect_eq(static_cast<int>(select_frame_done_wait_ms(false, false, true, client_wait_ms,
                                                       first_frame_wait_ms)),
            static_cast<int>(client_wait_ms),
            "between rounds needs alone keeps client_wait_ms");

  // Safety: MatchStart alone (needs already false) still keeps 30s.
  expect_eq(static_cast<int>(select_frame_done_wait_ms(
                /*first_frame_done_pending=*/false,
                /*frame_has_match_start=*/true,
                /*client_needs_match_start=*/false, client_wait_ms, first_frame_wait_ms)),
            static_cast<int>(first_frame_wait_ms),
            "MatchStart alone keeps first_frame_wait after prior ACK/detect");

  // After MatchStart ACK: needs cleared, no MatchStart → client_wait.
  expect_eq(static_cast<int>(select_frame_done_wait_ms(false, false, false, client_wait_ms,
                                                       first_frame_wait_ms)),
            static_cast<int>(client_wait_ms), "post-MatchStart frames use client_wait_ms");
}

static void test_stale_history_without_reset_skips_birth() {
  // Pre-fix: mid-match entries already was_alive/accessible → no Create/Discover.
  Log log;
  auto emit = logger(log);
  snapshot_events::UnitHistory h{};
  h.was_alive = true;
  h.was_accessible = true;
  h.was_visible = true;
  h.was_completed = true;
  h.last_type = 64;  // Probe
  h.last_player = 0;
  snapshot_events::UnitFrameState u{3, true, true, true, true, 64, 0};
  snapshot_events::emit_accessible_primary(u, h, emit);
  expect(log.empty(), "stale history emits no birth events");
}

static void test_late_connect_first_frame_events() {
  // After reset_unit_history_for_match_start, histories look fresh.
  Log log;
  auto emit = logger(log);
  snapshot_events::emit_match_start(emit);

  // Two current units as if reset cleared was_* flags.
  for (int id : {0, 5}) {
    snapshot_events::UnitHistory h{};  // all false / -1 — post-reset state
    snapshot_events::UnitFrameState u{id, true, true, true, true, id == 0 ? 64 : 7, 0};
    snapshot_events::emit_accessible_primary(u, h, emit);
    snapshot_events::emit_morph_renegade(u, h, emit);
    snapshot_events::commit_accessible(h, u);
    expect(h.was_alive && h.was_accessible, "commit after late birth");
  }
  snapshot_events::emit_match_frame(emit);

  expect(log[0].type == BWAPI::EventType::MatchStart, "MatchStart first on late connect");
  expect(log.back().type == BWAPI::EventType::MatchFrame, "MatchFrame last");
  expect(seq_has(log, {BWAPI::EventType::UnitCreate, BWAPI::EventType::UnitComplete,
                       BWAPI::EventType::UnitDiscover, BWAPI::EventType::UnitShow}),
         "Create→Complete→Discover→Show for current unit");
  // Both unit ids appear as Create targets.
  int creates = 0;
  for (const auto& e : log) {
    if (e.type == BWAPI::EventType::UnitCreate) ++creates;
  }
  expect_eq(creates, 2, "UnitCreate for each current unit");
}

static void test_reset_clears_entry_info_flags() {
  Snapshot snap;
  // No SCR: cannot grow entries via update(); exercise public reset as no-op
  // on empty, and confirm it remains callable / leaves entry_count stable.
  expect_eq(static_cast<int>(snap.entry_count()), 0, "fresh snapshot empty");
  snap.reset_unit_history_for_match_start();
  expect_eq(static_cast<int>(snap.entry_count()), 0, "reset keeps empty identity table");
}

int main() {
  test_two_round_late_connect_gates();
  test_menu_service_tick_gate();
  test_late_matchstart_frame_selects_first_frame_wait();
  test_stale_history_without_reset_skips_birth();
  test_late_connect_first_frame_events();
  test_reset_clears_entry_info_flags();
  std::printf("late_connect_matchstart_contract failures=%d\n", failures);
  return failures == 0 ? 0 : 1;
}
