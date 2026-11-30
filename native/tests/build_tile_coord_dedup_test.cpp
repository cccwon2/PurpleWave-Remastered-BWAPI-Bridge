// Build/Land TilePosition must stay exact in dedup/hot fingerprints (no 32px
// quantize), and TilePosition::None (1000,1000) must be sentinel-filtered.
// Pixel ground orders (Move / Attack_Move / RC_Position) keep 32px quantize.
#include "jbwapi_unit_commands.h"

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

}  // namespace

int main() {
  using namespace jbwapi_cmds;

  constexpr int kPylon = 156;  // Protoss_Pylon
  constexpr int kProbe = 11;

  expect(is_tile_coordinate_uct(UCT::Build) && is_tile_coordinate_uct(UCT::Build_Addon)
             && is_tile_coordinate_uct(UCT::Land) && is_tile_coordinate_uct(UCT::Place_COP),
         "Build/Land/Place_COP are tile-coordinate UCTs");
  expect(!is_tile_coordinate_uct(UCT::Move) && !is_tile_coordinate_uct(UCT::Attack_Move)
             && !is_tile_coordinate_uct(UCT::Right_Click_Position),
         "Move/Attack_Move/RC_Position are pixel UCTs");
  expect(is_bwapi_tile_sentinel(1000, 1000) && is_bwapi_tile_sentinel(-1, 0)
             && is_bwapi_tile_sentinel(0, 1000),
         "tile sentinel (1000,1000) / negatives");
  expect(!is_bwapi_tile_sentinel(10, 10) && !is_bwapi_tile_sentinel(0, 0)
             && !is_bwapi_tile_sentinel(255, 255),
         "valid tiles are not sentinels");
  expect(!is_building_type(105) && is_building_type(131) && is_building_type(UT::Zerg_Hatchery),
         "is_building_type covers Hatchery without redundant || 131");

  // ---- Adjacent Build tiles → distinct fingerprints; not dropped ----
  {
    Cmd a;
    a.type = UCT::Build;
    a.unitIndex = kProbe;
    a.x = 10;
    a.y = 10;
    a.extra = kPylon;
    a.unitType = UT::Protoss_Probe;
    a.selfRace = 2;

    Cmd b = a;
    b.x = 11;  // adjacent tile — collapses under 32px quantize

    auto legacy_a = encode_legacy(a);
    auto legacy_b = encode_legacy(b);
    expect(!legacy_a.empty() && !legacy_b.empty() && legacy_a[4] == 0x0c && legacy_b[4] == 0x0c,
           "adjacent Builds encode 0x0c");

    std::vector<uint8_t> action_a, action_b;
    int sel_a = 0, sel_b = 0;
    expect(split_select_action(legacy_a, action_a, sel_a), "split Build A");
    expect(split_select_action(legacy_b, action_b, sel_b), "split Build B");

    const auto fp_a = make_dedup_fingerprint(a, action_a);
    const auto fp_b = make_dedup_fingerprint(b, action_b);
    expect(fp_a != fp_b, "adjacent Build tiles → distinct fingerprints");
    expect(fp_a == action_a && fp_b == action_b,
           "0x0c fingerprint keeps exact TilePosition (no quantize)");

    CommandDeduper dedup;
    expect(!dedup.should_drop(kProbe, UCT::Build, 100, fp_a), "no prior → no drop");
    dedup.remember(kProbe, 100, fp_a);
    dedup.remember_hot(kProbe, UCT::Build, -1, 100, a.x, a.y, a.extra);

    expect(!dedup.should_drop(kProbe, UCT::Build, 101, fp_b),
           "adjacent Build not should_drop");
    expect(!dedup.should_rate_limit(kProbe, UCT::Build, -1, 101, b.x, b.y, b.extra),
           "adjacent Build not should_rate_limit");

    std::vector<uint8_t> out;
    auto r1 = encode_batch(&a, 1, out, &dedup, 200);
    out.clear();
    // Fresh deduper path already remembered above; use new batch frames.
    CommandDeduper dedup2;
    out.clear();
    auto ra = encode_batch(&a, 1, out, &dedup2, 300);
    out.clear();
    auto rb = encode_batch(&b, 1, out, &dedup2, 301);
    expect(r1.encoded == 1 && ra.encoded == 1 && rb.encoded == 1 && rb.deduped == 0
               && rb.rate_limited == 0,
           "adjacent Builds both encode (not dropped/rate-limited)");
  }

  // ---- TilePosition::None filtered for Build / Build_Addon / Land ----
  {
    for (int uct : {UCT::Build, UCT::Build_Addon, UCT::Land}) {
      Cmd c;
      c.type = uct;
      c.unitIndex = kProbe;
      c.x = 1000;
      c.y = 1000;
      c.extra = kPylon;
      c.unitType = (uct == UCT::Land) ? 110 : UT::Protoss_Probe;  // Land embeds unit type
      char name[96];
      std::snprintf(name, sizeof(name), "TilePosition::None filtered for uct=%d", uct);
      expect(should_filter_sentinel_xy(c), name);

      c.x = 10;
      c.y = 10;
      std::snprintf(name, sizeof(name), "valid tile kept for uct=%d", uct);
      expect(!should_filter_sentinel_xy(c), name);
    }

    Cmd cop;
    cop.type = UCT::Place_COP;
    cop.unitIndex = 0;
    cop.x = 1000;
    cop.y = 1000;
    expect(should_filter_sentinel_xy(cop), "Place_COP TilePosition::None filtered");
    cop.x = 10;
    cop.y = 10;
    expect(!should_filter_sentinel_xy(cop), "Place_COP valid tile kept");
  }

  // ---- Pixel ground orders still quantize to 32px ----
  {
    auto check_quantize = [](int uct, int x1, int y1, int x2, int y2, const char* label) {
      Cmd a;
      a.type = uct;
      a.unitIndex = 1;
      a.x = x1;
      a.y = y1;
      Cmd b = a;
      b.x = x2;
      b.y = y2;

      auto la = encode_legacy(a);
      auto lb = encode_legacy(b);
      std::vector<uint8_t> aa, ab;
      int sa = 0, sb = 0;
      if (!split_select_action(la, aa, sa) || !split_select_action(lb, ab, sb)) {
        expect(false, label);
        return;
      }
      const auto fa = make_dedup_fingerprint(a, aa);
      const auto fb = make_dedup_fingerprint(b, ab);
      expect(fa == fb, label);
      expect(fa != aa || (quantize_dedup_tile(x1) == x1 && quantize_dedup_tile(y1) == y1),
             "pixel fingerprint applies 32px quantize when needed");
    };

    // Same 32px tile: (100,200) and (110,210) → both quantize to (96,192).
    check_quantize(UCT::Move, 100, 200, 110, 210, "Move same 32px tile → same fp");
    check_quantize(UCT::Attack_Move, 100, 200, 110, 210,
                   "Attack_Move same 32px tile → same fp");
    check_quantize(UCT::Right_Click_Position, 100, 200, 110, 210,
                   "RC_Position same 32px tile → same fp");

    // Cross-tile pixel Move must differ.
    Cmd m1;
    m1.type = UCT::Move;
    m1.unitIndex = 1;
    m1.x = 100;
    m1.y = 200;
    Cmd m2 = m1;
    m2.x = 140;  // next 32px tile
    auto lm1 = encode_legacy(m1);
    auto lm2 = encode_legacy(m2);
    std::vector<uint8_t> am1, am2;
    int sm1 = 0, sm2 = 0;
    split_select_action(lm1, am1, sm1);
    split_select_action(lm2, am2, sm2);
    expect(make_dedup_fingerprint(m1, am1) != make_dedup_fingerprint(m2, am2),
           "Move across 32px tiles → distinct fp");
  }

  if (failures) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("all build-tile-coord dedup tests passed\n");
  return 0;
}
