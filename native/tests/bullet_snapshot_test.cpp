// Offline GameData::bullets[100] mapping contracts (no SCR).
#include "bullet_snapshot.h"
#include "bullets_diag.h"
#include "bullets_reader.h"
#include "scr_layout.h"
#include "snapshot_convert.h"
#include <BWAPI/Client/BulletData.h>
#include <BWAPI/Client/GameData.h>
#include <cstdio>
#include <cstring>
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
}  // namespace

static void test_clear_all_exists_false() {
  BWAPI::BulletData bullets[bullet_snapshot::k_max_bullets];
  for (auto& b : bullets) {
    b.exists = true;
    b.id = 99;
    b.source = 7;
  }
  bullet_snapshot::clear_all(bullets);
  expect_eq(bullet_snapshot::k_max_bullets, 100, "max slots");
  int lingering = 0;
  for (int i = 0; i < bullet_snapshot::k_max_bullets; ++i) {
    if (bullets[i].exists) ++lingering;
  }
  expect_eq(lingering, 0, "all slots exists=false");
  expect_eq(static_cast<int>(bullets[0].id), 0, "cleared id zero");
  expect_eq(static_cast<int>(bullets[0].source), 0, "cleared source zero");
}

static std::vector<std::uint8_t> make_raw_bullet(std::uint32_t source, std::uint32_t target,
                                                 std::uint16_t x, std::uint16_t y,
                                                 std::uint8_t weapon, std::uint8_t timer) {
  std::vector<std::uint8_t> raw(bullet_snapshot::k_cbullet_size, 0);
  raw[0x08] = 1;  // exists
  raw[0x21] = 64;  // currentDirection1 → angle 0
  raw[0x28] = static_cast<std::uint8_t>(x & 0xff);
  raw[0x29] = static_cast<std::uint8_t>((x >> 8) & 0xff);
  raw[0x2A] = static_cast<std::uint8_t>(y & 0xff);
  raw[0x2B] = static_cast<std::uint8_t>((y >> 8) & 0xff);
  raw[0x4C] = 1;   // player
  raw[0x60] = weapon;
  raw[0x61] = timer;
  for (int i = 0; i < 4; ++i) {
    raw[0x5C + i] = static_cast<std::uint8_t>((target >> (8 * i)) & 0xff);
    raw[0x64 + i] = static_cast<std::uint8_t>((source >> (8 * i)) & 0xff);
  }
  return raw;
}

static void test_fill_slot_and_map_failure() {
  auto raw = make_raw_bullet(0x11110000u, 0x22220000u, 100, 200, 42, 17);
  BWAPI::BulletData out{};
  bullet_snapshot::fill_slot(out, 3, raw.data(), raw.size(), /*source*/11, /*target*/22,
                             /*self=*/0);
  expect_eq(out.id, 3, "slot id");
  expect_eq(out.type, 42, "slot type");
  expect_eq(out.source, 11, "slot source");
  expect_eq(out.target, 22, "slot target");
  expect_eq(out.positionX, 100, "slot x");
  expect_eq(out.positionY, 200, "slot y");
  expect_eq(out.removeTimer, 17, "slot timer");
  expect(out.exists, "slot exists");

  // Map failure → -1.
  bullet_snapshot::fill_slot(out, 4, raw.data(), raw.size(), -1, -1, 0);
  expect_eq(out.source, -1, "map fail source");
  expect_eq(out.target, -1, "map fail target");
  expect(out.exists, "still exists from raw");

  // Truncated raw → exists false, ids preserved as -1.
  bullet_snapshot::fill_slot(out, 5, raw.data(), 8, -1, -1, 0);
  expect(!out.exists, "short raw not exists");
  expect_eq(out.source, -1, "short raw source -1");
  expect_eq(out.target, -1, "short raw target -1");
}

static void test_fill_from_raw_list_resolve() {
  auto a = make_raw_bullet(0xAAAAu, 0xBBBBu, 10, 20, 1, 2);
  auto b = make_raw_bullet(0xCCCCu, 0, 30, 40, 3, 4);
  const std::uint8_t* raws[3] = {a.data(), b.data(), nullptr};
  BWAPI::BulletData bullets[bullet_snapshot::k_max_bullets];
  // Seed garbage in high slots to prove clear.
  bullets[99].exists = true;
  bullets[99].id = 99;

  const int n = bullet_snapshot::fill_from_raw_list(
      bullets, raws, 3,
      [](std::uint32_t p) -> int {
        if (p == 0xAAAAu) return 7;
        if (p == 0xBBBBu) return 8;
        // 0xCCCC unknown → negative ⇒ -1
        return -5;
      },
      /*self=*/0);

  expect_eq(n, 3, "wrote 3 slots");
  expect_eq(bullets[0].source, 7, "list0 source");
  expect_eq(bullets[0].target, 8, "list0 target");
  expect(bullets[0].exists, "list0 exists");
  expect_eq(bullets[1].source, -1, "unknown source → -1");
  expect_eq(bullets[1].target, -1, "null target → -1");
  expect(bullets[1].exists, "list1 exists");
  expect(!bullets[2].exists, "null raw slot");
  expect_eq(bullets[2].source, -1, "null raw source -1");
  expect(!bullets[99].exists, "tail cleared");
}

static void test_gamedata_bullets_array() {
  // GameData is huge — heap allocate (stack would overflow).
  auto* gd = new BWAPI::GameData();
  gd->bullets[0].exists = true;
  bullet_snapshot::clear_all(gd->bullets);
  expect(!gd->bullets[0].exists, "GameData.bullets cleared");
  expect_eq(static_cast<int>(sizeof(gd->bullets) / sizeof(gd->bullets[0])), 100,
            "GameData.bullets[100]");
  delete gd;
}

static void test_layout_matches_hypothesis() {
  expect_eq(static_cast<int>(layout::Bullet::size),
            static_cast<int>(bullet_snapshot::k_cbullet_size), "size 112");
  expect_eq(static_cast<int>(layout::Bullet::size), 0x70, "size 0x70");
  expect_eq(static_cast<int>(layout::Bullet::weapon_type),
            static_cast<int>(bullets_diag::Hyp::weapon_type), "weapon offs");
  expect_eq(static_cast<int>(layout::Bullet::remove_timer),
            static_cast<int>(bullets_diag::Hyp::remove_timer), "timer offs");
  expect_eq(static_cast<int>(layout::Bullet::source_unit),
            static_cast<int>(bullets_diag::Hyp::source_unit), "source offs");
  expect_eq(static_cast<int>(layout::Bullet::attack_target), 88, "attackTarget union");
  expect_eq(static_cast<int>(layout::Bullet::current_direction), 0x21, "direction 0x21");
  expect_eq(static_cast<int>(layout::Bullet::velocity_x), 0x38, "vel_x 0x38");
  expect_eq(static_cast<int>(layout::Bullet::velocity_y), 0x3C, "vel_y 0x3C");
}

static void test_reader_parse_112_and_unit_map() {
  expect_eq(static_cast<int>(bullets_reader::k_cbullet_size), 112, "reader size 112");
  expect_eq(static_cast<int>(bullets_reader::k_first_free_bullet_rva), 0x00b94a4c,
            "free slot rva");
  expect_eq(bullets_reader::k_min_free_count, 50, "min free_count 50");

  std::vector<std::uint8_t> raw(112, 0);
  raw[0x08] = 1;
  const std::uint32_t sprite_ok = 0x00100000u;  // user-space sprite for active gate
  for (int i = 0; i < 4; ++i) {
    raw[0x0C + i] = static_cast<std::uint8_t>((sprite_ok >> (8 * i)) & 0xff);
  }
  raw[0x21] = 64;
  raw[0x28] = 10;
  raw[0x2A] = 20;
  // velocity 512,256 → 2.0, 1.0
  raw[0x38] = 0;
  raw[0x39] = 2;
  raw[0x3C] = 0;
  raw[0x3D] = 1;
  raw[0x4C] = 2;
  raw[0x60] = 7;
  raw[0x61] = 9;
  const std::uint32_t src_ptr = 0x11110000u;
  const std::uint32_t tgt_ptr = 0x22220000u;
  for (int i = 0; i < 4; ++i) {
    raw[0x64 + i] = static_cast<std::uint8_t>((src_ptr >> (8 * i)) & 0xff);
    raw[0x5C + i] = static_cast<std::uint8_t>((tgt_ptr >> (8 * i)) & 0xff);
  }

  expect(bullets_reader::slot_looks_active(raw.data(), raw.size()), "slot active");
  const auto v = bullets_reader::parse_cbullet_verified(raw.data(), raw.size());
  expect_eq(static_cast<int>(v.exists), 1, "verified exists");
  expect_eq(v.position_x, 10, "verified x");
  expect_eq(v.position_y, 20, "verified y");
  expect_eq(v.velocity_x, 512, "verified vel_x");
  expect_eq(v.velocity_y, 256, "verified vel_y");
  expect_eq(static_cast<int>(v.current_direction), 64, "verified dir");
  expect_eq(static_cast<int>(v.weapon_type), 7, "verified weapon");
  expect(v.source_unit == src_ptr, "verified source ptr");
  expect(v.target_unit == tgt_ptr, "verified target ptr");

  // Align with snapshot_convert parse (same offsets).
  const auto v2 = snapshot_convert::parse_cbullet(raw.data());
  expect_eq(v2.velocity_x, 512, "convert vel_x");
  expect_eq(static_cast<int>(v2.current_direction), 64, "convert dir");

  BWAPI::BulletData out{};
  snapshot_convert::fill_bullet_data(out, 0, v, 5, 6, /*self=*/0);
  expect(out.velocityX == 2.0, "fill velX 512/256");
  expect(out.velocityY == 1.0, "fill velY 256/256");
  expect(out.angle == 0.0, "fill angle 0");

  const int mapped = bullets_reader::map_unit_id(src_ptr, [](std::uint32_t p) -> int {
    return p == 0x11110000u ? 42 : -1;
  });
  expect_eq(mapped, 42, "unit ptr map hit");
  expect_eq(bullets_reader::map_unit_id(0, [](std::uint32_t) { return 1; }), -1,
            "null ptr → -1");
  expect_eq(bullets_reader::map_unit_id(0x9999u, [](std::uint32_t) { return -3; }), -1,
            "unknown → -1");

  // sprite==0 and out-of-range user ptrs rejected.
  for (int i = 0; i < 4; ++i) raw[0x0C + i] = 0;
  expect(!bullets_reader::slot_looks_active(raw.data(), raw.size()), "sprite==0 rejected");
  const std::uint32_t sprite_low = 0x100u;
  for (int i = 0; i < 4; ++i) {
    raw[0x0C + i] = static_cast<std::uint8_t>((sprite_low >> (8 * i)) & 0xff);
  }
  expect(!bullets_reader::slot_looks_active(raw.data(), raw.size()),
         "sprite low 0x100 rejected");
  const std::uint32_t sprite_high = 0xFFFF0000u;
  for (int i = 0; i < 4; ++i) {
    raw[0x0C + i] = static_cast<std::uint8_t>((sprite_high >> (8 * i)) & 0xff);
  }
  expect(!bullets_reader::slot_looks_active(raw.data(), raw.size()),
         "sprite high 0xFFFF0000 rejected");
  for (int i = 0; i < 4; ++i) {
    raw[0x0C + i] = static_cast<std::uint8_t>((sprite_ok >> (8 * i)) & 0xff);
  }
  raw[0x4C] = 12;
  expect(!bullets_reader::slot_looks_active(raw.data(), raw.size()), "player>=12 rejected");
  expect(bullets_reader::looks_like_user_ptr(sprite_ok), "user ptr ok");
  expect(!bullets_reader::looks_like_user_ptr(sprite_low), "user ptr low");
  expect(!bullets_reader::looks_like_user_ptr(sprite_high), "user ptr high");
}

static void test_reader_pool_bounds_and_stride() {
  expect(bullets_reader::node_stride_ok(0x1000u, 0x1000u + 0x70u), "stride 0x70");
  expect(bullets_reader::node_stride_ok(0x1000u, 0x1000u + 0xE0u), "stride 2*0x70");
  expect(!bullets_reader::node_stride_ok(0x1000u, 0x1004u), "bad stride");
  expect(!bullets_reader::node_stride_ok(0, 0x1070u), "zero not ok");
  expect_eq(static_cast<int>(bullets_reader::pool_full_index_span_bytes()),
            static_cast<int>(99u * 0x70u), "full index span 99*0x70");

  // Partial free list spanning only slots 0..49: count!=100 and span!=99*0x70 → reject.
  std::uint32_t partial[50]{};
  for (int i = 0; i < 50; ++i) {
    partial[i] = 0x00B00000u + static_cast<std::uint32_t>(i) * 0x70u;
  }
  std::uint32_t pool_min = 0;
  std::uint32_t pool_max = 0;
  expect(!bullets_reader::derive_pool_bounds(partial, 49, &pool_min, &pool_max),
         "pool needs free_count>=50");
  expect(!bullets_reader::derive_pool_bounds(partial, 50, &pool_min, &pool_max),
         "reject partial span < 99*0x70");

  // Shifted base: slots 1..50 (slot 0 already active) → reject.
  std::uint32_t shifted[50]{};
  for (int i = 0; i < 50; ++i) {
    shifted[i] = 0x00B00000u + static_cast<std::uint32_t>(i + 1) * 0x70u;
  }
  expect(!bullets_reader::derive_pool_bounds(shifted, 50, &pool_min, &pool_max),
         "reject shifted pool_min (slot 0 active)");

  // Full-span free list: min at slot 0, max at slot 99, count>=50 → accept.
  std::uint32_t full_span[50]{};
  for (int i = 0; i < 49; ++i) {
    full_span[i] = 0x00B00000u + static_cast<std::uint32_t>(i) * 0x70u;
  }
  full_span[49] = 0x00B00000u + 99u * 0x70u;
  expect(bullets_reader::derive_pool_bounds(full_span, 50, &pool_min, &pool_max),
         "accept full-span free list");
  expect(pool_min == 0x00B00000u, "full-span pool_min");
  expect(pool_max == 0x00B00000u + 99u * 0x70u, "full-span pool_max");

  // Full 100-node free list → accept (even before checking span equality).
  std::uint32_t all_free[100]{};
  for (int i = 0; i < 100; ++i) {
    all_free[i] = 0x00B00000u + static_cast<std::uint32_t>(i) * 0x70u;
  }
  expect(bullets_reader::derive_pool_bounds(all_free, 100, &pool_min, &pool_max),
         "accept full 100-node pool");
  expect(pool_min == 0x00B00000u, "100-node pool_min");
  expect(pool_max == 0x00B00000u + 99u * 0x70u, "100-node pool_max");

  // Misaligned free node → reject.
  full_span[10] = full_span[10] + 4u;
  expect(!bullets_reader::derive_pool_bounds(full_span, 50, &pool_min, &pool_max),
         "reject non-0x70 free nodes");
  full_span[10] = 0x00B00000u + 10u * 0x70u;

  // Span >= 100*0x70 → reject (move last node past the window).
  full_span[49] = 0x00B00000u + 100u * 0x70u;
  expect(!bullets_reader::derive_pool_bounds(full_span, 50, &pool_min, &pool_max),
         "reject span >= 100*0x70");
}

// Offline: mock 100-slot pool extracts only user-ptr sprites (plus exists/player).
static void test_extract_from_pool_sprite_gate() {
  const std::size_t span = static_cast<std::size_t>(bullets_reader::pool_span_bytes());
  std::vector<std::uint8_t> pool(span, 0);

  auto write_slot = [&](int i, std::uint32_t sprite, std::uint32_t exists, std::uint8_t player,
                        std::uint16_t x, std::uint16_t y, std::uint8_t weapon,
                        std::uint32_t src, std::uint32_t tgt) {
    std::uint8_t* raw = pool.data() + static_cast<std::size_t>(i) * 0x70u;
    raw[0x08] = static_cast<std::uint8_t>(exists & 0xff);
    for (int b = 0; b < 4; ++b) {
      raw[0x0C + b] = static_cast<std::uint8_t>((sprite >> (8 * b)) & 0xff);
      raw[0x5C + b] = static_cast<std::uint8_t>((tgt >> (8 * b)) & 0xff);
      raw[0x64 + b] = static_cast<std::uint8_t>((src >> (8 * b)) & 0xff);
    }
    raw[0x28] = static_cast<std::uint8_t>(x & 0xff);
    raw[0x29] = static_cast<std::uint8_t>((x >> 8) & 0xff);
    raw[0x2A] = static_cast<std::uint8_t>(y & 0xff);
    raw[0x2B] = static_cast<std::uint8_t>((y >> 8) & 0xff);
    raw[0x4C] = player;
    raw[0x60] = weapon;
  };

  // Slot 0: exists but sprite==0 → skip (sprite gate).
  write_slot(0, /*sprite=*/0, /*exists=*/1, /*player=*/0, 1, 2, 9, 0xAAAAu, 0xBBBBu);
  // Slot 3: active (user-ptr sprite, exists, player<12).
  write_slot(3, 0x00100000u, 1, 1, 100, 200, 42, 0x11110000u, 0x22220000u);
  // Slot 7: valid sprite but player>=12 → skip.
  write_slot(7, 0x00200000u, 1, 12, 3, 4, 1, 0, 0);
  // Slot 50: low sprite (0x100) → skip.
  write_slot(50, 0x100u, 1, 0, 7, 8, 1, 0, 0);
  // Slot 99: active.
  write_slot(99, 0x00300000u, 1, 0, 50, 60, 7, 0x11110000u, 0);

  BWAPI::BulletData bullets[bullets_reader::k_max_bullets];
  bullets[0].exists = true;  // prove clear/overwrite
  const int n = bullets_reader::extract_from_pool(
      bullets, pool.data(), pool.size(),
      [](std::uint32_t p) -> int {
        if (p == 0x11110000u) return 11;
        if (p == 0x22220000u) return 22;
        return -1;
      },
      /*self=*/0);

  expect_eq(n, 2, "two active slots");
  expect(!bullets[0].exists, "sprite==0 not extracted");
  expect(!bullets[7].exists, "player>=12 not extracted");
  expect(!bullets[50].exists, "low sprite not extracted");
  expect(bullets[3].exists, "slot 3 extracted");
  expect_eq(bullets[3].id, 3, "slot 3 id");
  expect_eq(bullets[3].type, 42, "slot 3 weapon");
  expect_eq(bullets[3].positionX, 100, "slot 3 x");
  expect_eq(bullets[3].positionY, 200, "slot 3 y");
  expect_eq(bullets[3].source, 11, "slot 3 source");
  expect_eq(bullets[3].target, 22, "slot 3 target");
  expect(bullets[99].exists, "slot 99 extracted");
  expect_eq(bullets[99].source, 11, "slot 99 source");
  expect_eq(bullets[99].target, -1, "slot 99 null target");

  // Short pool → nothing extracted.
  BWAPI::BulletData short_out[bullets_reader::k_max_bullets];
  short_out[3].exists = true;
  expect_eq(bullets_reader::extract_from_pool(short_out, pool.data(), 16,
                                             [](std::uint32_t) { return 1; }, 0),
            0, "short pool → 0");
  expect(!short_out[3].exists, "short pool cleared");
}

static void test_diag_helpers() {
  expect(bullets_diag::is_ranged_probe_type(66), "Dragoon ranged");
  expect(!bullets_diag::is_ranged_probe_type(65), "Zealot not ranged probe");
  expect(bullets_diag::is_attack_start(10, 0, 0, 0), "gcd rise");
  expect(!bullets_diag::is_attack_start(5, 5, 3, 3), "no rise");

  auto raw = make_raw_bullet(0xDEADBEEFu, 0xCAFEBABAu, 12, 34, 9, 5);
  const auto h = bullets_diag::parse_hypothesis(raw.data(), raw.size());
  expect_eq(static_cast<int>(h.weapon_type), 9, "hyp weapon");
  expect_eq(static_cast<int>(h.remove_timer), 5, "hyp timer");
  expect_eq(static_cast<int>(h.pos_x), 12, "hyp x");
  expect_eq(static_cast<int>(h.pos_y), 34, "hyp y");
  expect(bullets_diag::source_matches(h, 0xDEADBEEFu), "source match");
  expect(!bullets_diag::source_matches(h, 0x1u), "source mismatch");
}

static void test_data_scan_match_helpers() {
  expect(bullets_diag::is_aligned_u32(0x1000u), "aligned");
  expect(!bullets_diag::is_aligned_u32(0x1001u), "unaligned");
  expect_eq(static_cast<int>(bullets_diag::slot_rva(0x010b36a4u, 0x00400000u)),
            static_cast<int>(0x00cb36a4u), "slot_rva");
  expect_eq(static_cast<int>(bullets_diag::preferred_next_offset(0)), 4, "prefer next@4");
  expect_eq(static_cast<int>(bullets_diag::alternate_next_offset(4)), 0, "alt prev@0");

  const std::uint32_t chain_ok[] = {0xA000u, 0xB000u, 0xC000u};
  expect_eq(bullets_diag::validate_list_chain(chain_ok, 3, 100), 3, "chain ok");
  const std::uint32_t chain_cycle[] = {0xA000u, 0xB000u, 0xA000u};
  expect_eq(bullets_diag::validate_list_chain(chain_cycle, 3, 100), 0, "chain cycle");
  expect_eq(bullets_diag::validate_list_chain(chain_ok, 0, 100), 0, "chain empty");
  expect_eq(bullets_diag::validate_list_chain(chain_ok, 3, 2), 0, "chain over max");

  // Node with source@0x64 = firing unit, target@0x5C = other active.
  std::uint8_t node[0x94]{};
  const std::uint32_t firing = 0x11110000u;
  const std::uint32_t other = 0x22220000u;
  for (int i = 0; i < 4; ++i) {
    node[0x5C + i] = static_cast<std::uint8_t>((other >> (8 * i)) & 0xff);
    node[0x64 + i] = static_cast<std::uint8_t>((firing >> (8 * i)) & 0xff);
  }
  const std::uint32_t firing_set[] = {firing};
  const std::uint32_t units[] = {firing, other};
  auto hit = bullets_diag::scan_node_unit_ptrs(node, sizeof(node), firing_set, 1, units, 2);
  expect(hit.firing_unit_hit, "firing preferred");
  expect_eq(hit.source_offset, 0x64, "source offs firing");
  expect(hit.matched == firing, "matched firing");

  // No firing set → first active hit in window (target@0x5C before source@0x64).
  hit = bullets_diag::scan_node_unit_ptrs(node, sizeof(node), nullptr, 0, units, 2);
  expect(!hit.firing_unit_hit, "no firing");
  expect_eq(hit.source_offset, 0x5C, "first active in window");

  // Regression: n==128 used to early-return (required n>=148); must still match @+0x64.
  std::uint8_t node128[128]{};
  for (int i = 0; i < 4; ++i) {
    node128[0x64 + i] = static_cast<std::uint8_t>((firing >> (8 * i)) & 0xff);
  }
  hit = bullets_diag::scan_node_unit_ptrs(node128, sizeof(node128), firing_set, 1, units, 2);
  expect(hit.firing_unit_hit, "n==128 firing hit");
  expect_eq(hit.source_offset, 0x64, "n==128 source offs");
  expect(hit.matched == firing, "n==128 matched firing");

  // Head in active_units → exclude via ptr_in_set.
  expect(bullets_diag::ptr_in_set(firing, units, 2), "head in active");
  expect(!bullets_diag::ptr_in_set(0x9999u, units, 2), "head not active");

  expect(bullets_diag::candidate_rank_key(true, true, 3) >
             bullets_diag::candidate_rank_key(false, true, 100),
         "firing ranks above long non-firing");
  expect_eq(bullets_diag::k_max_data_scans, 5, "max 5 data scans");
  expect_eq(bullets_diag::k_data_scan_cooldown_frames, 24, "24-frame cooldown");
  expect_eq(static_cast<int>(bullets_diag::k_node_scan_bytes), 160, "160-byte node scan");
}

int main() {
  test_clear_all_exists_false();
  test_fill_slot_and_map_failure();
  test_fill_from_raw_list_resolve();
  test_gamedata_bullets_array();
  test_layout_matches_hypothesis();
  test_reader_parse_112_and_unit_map();
  test_reader_pool_bounds_and_stride();
  test_extract_from_pool_sprite_gate();
  test_diag_helpers();
  test_data_scan_match_helpers();
  if (failures) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("all ok\n");
  return 0;
}
