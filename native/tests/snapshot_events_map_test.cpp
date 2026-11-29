// Offline EventData transition + map/vision decode contracts (no SCR).
// Authority: bwapi/bwapi GameUnits.cpp, GameUpdate.cpp, Map.cpp, Structures.h.
#include "snapshot_events.h"
#include "snapshot_map.h"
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

static void test_own_birth_order() {
  Log log;
  auto emit = logger(log);
  snapshot_events::UnitHistory h{};
  snapshot_events::UnitFrameState u{7, true, true, true, true, 64, 0};  // Probe
  snapshot_events::emit_match_start(emit);
  snapshot_events::emit_accessible_primary(u, h, emit);
  snapshot_events::emit_morph_renegade(u, h, emit);
  snapshot_events::commit_accessible(h, u);
  snapshot_events::emit_match_frame(emit);

  expect(log.size() >= 5, "own birth event count");
  expect(log[0].type == BWAPI::EventType::MatchStart, "MatchStart first");
  expect(log.back().type == BWAPI::EventType::MatchFrame, "MatchFrame last");
  expect(seq_has(log, {BWAPI::EventType::UnitCreate, BWAPI::EventType::UnitComplete,
                       BWAPI::EventType::UnitDiscover, BWAPI::EventType::UnitShow}),
         "Create→Complete→Discover→Show");
  expect_eq(log[1].v1, 7, "Create unit id");
}

static void test_fog_discover_no_create() {
  Log log;
  auto emit = logger(log);
  snapshot_events::UnitHistory h{};
  // Enemy born in fog: alive but not accessible → was_alive set, no events.
  h.was_alive = true;
  snapshot_events::UnitFrameState u{3, true, true, true, true, 7, 1};  // SCV enemy
  snapshot_events::emit_accessible_primary(u, h, emit);
  expect(!seq_has(log, {BWAPI::EventType::UnitCreate}), "no Create after fog birth");
  expect(seq_has(log, {BWAPI::EventType::UnitComplete, BWAPI::EventType::UnitDiscover,
                       BWAPI::EventType::UnitShow}),
         "Complete→Discover→Show on fog reveal");
}

static void test_destroy_vs_evade() {
  Log evade_log, destroy_log;
  snapshot_events::UnitHistory he{true, true, true, true, 64, 0, false};
  snapshot_events::emit_leave({}, he, 9, true, logger(evade_log));
  expect(seq_has(evade_log, {BWAPI::EventType::UnitHide, BWAPI::EventType::UnitEvade}),
         "fog leave Hide→Evade");
  expect(!seq_has(evade_log, {BWAPI::EventType::UnitDestroy}), "fog leave no Destroy");

  snapshot_events::UnitHistory hd{true, true, true, true, 64, 0, false};
  snapshot_events::emit_leave({}, hd, 9, false, logger(destroy_log));
  expect(seq_has(destroy_log, {BWAPI::EventType::UnitHide, BWAPI::EventType::UnitEvade,
                               BWAPI::EventType::UnitDestroy}),
         "death Hide→Evade→Destroy");
}

static void test_morph_renegade_and_complete() {
  Log log;
  auto emit = logger(log);
  snapshot_events::UnitHistory h{};
  h.was_alive = true;
  h.was_accessible = true;
  h.was_visible = true;
  h.was_completed = true;
  h.last_type = 59;  // Drone
  h.last_player = 0;
  snapshot_events::UnitFrameState u{1, true, true, true, false, 131, 0};  // Extractor incomplete
  snapshot_events::emit_accessible_primary(u, h, emit);
  snapshot_events::emit_morph_renegade(u, h, emit);
  expect(seq_has(log, {BWAPI::EventType::UnitMorph}), "UnitMorph on type change");
  expect(!h.was_completed, "morph clears was_completed");
  expect(!seq_has(log, {BWAPI::EventType::UnitCreate}), "no Create on morph");

  log.clear();
  h.last_player = 0;
  u.player = 1;
  u.type = 131;
  h.last_type = 131;
  snapshot_events::emit_morph_renegade(u, h, emit);
  expect(seq_has(log, {BWAPI::EventType::UnitRenegade}), "UnitRenegade on owner change");
}

static void test_nuke_and_player_left() {
  Log log;
  auto emit = logger(log);
  snapshot_events::UnitHistory h{};
  snapshot_events::emit_nuke_detect(h, true, true, 100, 200, emit);
  expect_eq(static_cast<int>(log[0].type), static_cast<int>(BWAPI::EventType::NukeDetect),
            "NukeDetect type");
  expect_eq(log[0].v1, 100, "NukeDetect x");
  expect_eq(log[0].v2, 200, "NukeDetect y");
  log.clear();
  snapshot_events::emit_nuke_detect(h, true, true, 100, 200, emit);
  expect(log.empty(), "NukeDetect once until reset");

  h.nuke_detected = false;
  snapshot_events::emit_nuke_detect(h, true, false, 100, 200, emit);
  expect_eq(log[0].v1, -1, "NukeDetect Unknown x");
  expect_eq(log[0].v2, -1, "NukeDetect Unknown y");

  log.clear();
  snapshot_events::emit_player_left(2, false, true, emit);
  expect_eq(static_cast<int>(log[0].type), static_cast<int>(BWAPI::EventType::PlayerLeft),
            "PlayerLeft");
  expect_eq(log[0].v1, 2, "PlayerLeft id");
  expect(snapshot_events::player_left_type(10), "PlayerLeft type id");
  expect(snapshot_events::player_left_type(11), "ComputerLeft type id");
  expect(!snapshot_events::player_left_type(2), "Player type not left");
}

static void test_match_end() {
  Log log;
  snapshot_events::emit_match_end(true, logger(log));
  expect_eq(static_cast<int>(log[0].type), static_cast<int>(BWAPI::EventType::MatchEnd),
            "MatchEnd");
  expect_eq(log[0].v1, 1, "MatchEnd winner");
}

static void test_map_flags() {
  // self=0: visibility bit0 clear ⇒ visible; explored bit8 clear ⇒ explored.
  std::uint32_t f = 0;
  expect(snapshot_map::is_visible(f, 0), "visible when bit0 clear");
  expect(snapshot_map::is_explored(f, 0), "explored when bit8 clear");
  f |= 1u;
  expect(!snapshot_map::is_visible(f, 0), "not visible when bit0 set");
  f = (1u << 8);
  expect(!snapshot_map::is_explored(f, 0), "not explored when bit8 set");

  f = snapshot_map::k_has_creep;
  expect(snapshot_map::has_creep(f, 0), "hasCreep permanent");
  f = snapshot_map::k_temporary_creep;
  expect(snapshot_map::has_creep(f, 0), "hasCreep temporary");
  f = snapshot_map::k_has_creep | 1u;  // not visible to self
  expect(!snapshot_map::has_creep(f, 0), "creep hidden in fog");
  expect(snapshot_map::has_creep(f, 0, true), "creep with CMI");

  f = snapshot_map::k_occupied;
  expect(snapshot_map::is_occupied(f, 0), "occupied when visible");
  f = snapshot_map::k_always_unbuildable;
  expect(!snapshot_map::is_buildable(f), "alwaysUnbuildable");
  f = snapshot_map::k_unwalkable;
  expect(!snapshot_map::is_buildable(f), "unwalkable tile not buildable");
  f = 0;
  expect(snapshot_map::is_buildable(f), "clear flags buildable");

  f = (3u << 24);
  expect_eq(snapshot_map::ground_height(f), 3, "ground height bits 24..26");

  expect(snapshot_map::walk_edge_blocked(0, 128 * 4 - 1, 128, 128), "bottom edge blocked");
  expect(snapshot_map::is_walkable(40, 40, 128, 128, true), "interior walkable");
  expect(!snapshot_map::is_walkable(40, 40, 128, 128, false), "minitile not walkable");
}

static void test_start_and_region_shim() {
  int tx = 0, ty = 0;
  snapshot_map::start_tile_from_pixel(64 + 32 * 10, 48 + 32 * 20, tx, ty);
  expect_eq(tx, 10, "start tile x (pixel-64)/32");
  expect_eq(ty, 20, "start tile y (pixel-48)/32");
  // Non-aligned pixel: BWAPI truncates toward zero after subtract.
  snapshot_map::start_tile_from_pixel(64 + 32 * 10 + 16, 48 + 32 * 20 + 16, tx, ty);
  expect_eq(tx, 10, "start tile x with +16");
  expect_eq(ty, 20, "start tile y with +16");

  auto r = snapshot_map::one_island_shim(128, 96);
  expect_eq(r.island_id, 0, "regions1 islandID");
  expect(r.accessible, "regions1 accessible");
  expect_eq(r.center_x, 128 * 16, "regions1 center_x");
  expect_eq(r.right, 128 * 32 - 1, "regions1 rightMost");
  expect_eq(r.bottom, 96 * 32 - 1, "regions1 bottomMost");
}

int main() {
  test_own_birth_order();
  test_fog_discover_no_create();
  test_destroy_vs_evade();
  test_morph_renegade_and_complete();
  test_nuke_and_player_left();
  test_match_end();
  test_map_flags();
  test_start_and_region_shim();
  std::printf("snapshot_events_map failures=%d\n", failures);
  return failures == 0 ? 0 : 1;
}
