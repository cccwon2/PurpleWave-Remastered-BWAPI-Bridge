// Offline Remaster→BWAPI 4.4 GameData conversion contracts (no SCR).
// Mirrors bwapi/bwapi UnitUpdate.cpp + CUnit.h / CBullet.h / Client *Data.h.
#include "snapshot_convert.h"
#include "scr_layout.h"
#include "isattackframe_diag.h"
#include <BWAPI/Client/BulletData.h>
#include <BWAPI/Client/PlayerData.h>
#include <BWAPI/Client/UnitData.h>
#include <BWAPI/TechType.h>
#include <BWAPI/UnitType.h>
#include <BWAPI/UpgradeType.h>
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

static void test_layout_constants() {
  expect(layout::Unit::size == snapshot_convert::k_cunit_size, "CUnit size 336");
  expect(layout::Bullet::size == snapshot_convert::k_cbullet_size, "CBullet size 112");
  expect_eq(static_cast<int>(layout::Unit::carrier_in_hanger_count), 200,
            "carrier.inHangerCount offset");
  expect_eq(static_cast<int>(layout::Unit::carrier_out_hanger_count), 201,
            "carrier.outHangerCount offset");
  expect_eq(static_cast<int>(layout::Unit::silo_ready), 212, "silo.bReady offset");
  expect_eq(static_cast<int>(layout::Unit::building_upgrade_research_time), 198,
            "building.upgradeResearchTime");
  expect_eq(static_cast<int>(layout::Unit::building_tech_type), 200, "building.techType");
  expect_eq(static_cast<int>(layout::Unit::building_upgrade_type), 201,
            "building.upgradeType");
}

static void test_ceil256() {
  expect_eq(snapshot_convert::ceil256(0), 0, "ceil256(0)");
  expect_eq(snapshot_convert::ceil256(1), 1, "ceil256(1)");
  expect_eq(snapshot_convert::ceil256(256), 1, "ceil256(256)");
  expect_eq(snapshot_convert::ceil256(257), 2, "ceil256(257)");
  expect_eq(snapshot_convert::ceil256(255), 1, "ceil256(255)");
}

static void test_fighter_counts() {
  BWAPI::UnitData d{};
  snapshot_convert::fill_fighter_counts(d, BWAPI::UnitTypes::Enum::Protoss_Carrier, 4, 2);
  expect_eq(d.interceptorCount, 6, "Carrier interceptors in+out");
  expect_eq(d.scarabCount, 0, "Carrier scarabs zero");

  d = {};
  snapshot_convert::fill_fighter_counts(d, BWAPI::UnitTypes::Enum::Hero_Gantrithor, 8, 0);
  expect_eq(d.interceptorCount, 8, "Gantrithor interceptors");

  d = {};
  snapshot_convert::fill_fighter_counts(d, BWAPI::UnitTypes::Enum::Protoss_Reaver, 5, 99);
  expect_eq(d.scarabCount, 5, "Reaver scarabs=inHanger only");
  expect_eq(d.interceptorCount, 0, "Reaver interceptors zero");

  d = {};
  snapshot_convert::fill_fighter_counts(d, BWAPI::UnitTypes::Enum::Hero_Warbringer, 3, 1);
  expect_eq(d.scarabCount, 3, "Warbringer scarabs");

  d = {};
  snapshot_convert::fill_fighter_counts(d, BWAPI::UnitTypes::Enum::Protoss_Zealot, 7, 7);
  expect_eq(d.interceptorCount, 0, "Zealot no hangar");
  expect_eq(d.scarabCount, 0, "Zealot no scarabs");

  std::vector<std::uint8_t> raw(layout::Unit::size, 0);
  raw[layout::Unit::carrier_in_hanger_count] = 2;
  raw[layout::Unit::carrier_out_hanger_count] = 3;
  d = {};
  snapshot_convert::fill_fighter_counts_from_cunit(
      d, BWAPI::UnitTypes::Enum::Protoss_Carrier, raw.data());
  expect_eq(d.interceptorCount, 5, "from_cunit Carrier 2+3");
}

static void test_tech_always_researched() {
  expect(snapshot_convert::tech_always_researched(BWAPI::TechTypes::Enum::Scanner_Sweep),
         "Scanner_Sweep always");
  expect(snapshot_convert::tech_always_researched(BWAPI::TechTypes::Enum::Healing),
         "Healing always");
  expect(snapshot_convert::tech_always_researched(BWAPI::TechTypes::Enum::Archon_Warp),
         "Archon_Warp always");
  expect(snapshot_convert::tech_always_researched(BWAPI::TechTypes::Enum::Dark_Archon_Meld),
         "Dark_Archon_Meld always");
  expect(!snapshot_convert::tech_always_researched(BWAPI::TechTypes::Enum::Stim_Packs),
         "Stim not always");
  expect(!snapshot_convert::tech_always_researched(BWAPI::TechTypes::Enum::Psionic_Storm),
         "Psi Storm not always");
}

static void test_bullet_parse_and_fill() {
  std::vector<std::uint8_t> raw(layout::Bullet::size, 0);
  // exists=1 at +8
  raw[8] = 1;
  // position 100,200 at +0x28
  raw[0x28] = 100;
  raw[0x29] = 0;
  raw[0x2A] = 200;
  raw[0x2B] = 0;
  // velocity 256,0 → 1.0, 0.0 (classic current_speedX @0x38)
  raw[0x38] = 0;
  raw[0x39] = 1;  // 256 le
  // direction 64 → angle 0 (currentDirection1 @0x21)
  raw[0x21] = 64;
  raw[0x4C] = 3;   // player
  raw[0x60] = 42;  // weapon / BulletType
  raw[0x61] = 17;  // removeTimer
  // target pos
  raw[0x58] = 50;
  raw[0x59] = 0;
  raw[0x5A] = 60;
  raw[0x5B] = 0;

  auto view = snapshot_convert::parse_cbullet(raw.data());
  expect_eq(static_cast<int>(view.exists), 1, "parse exists");
  expect_eq(view.position_x, 100, "parse posX");
  expect_eq(view.position_y, 200, "parse posY");
  expect_eq(view.player, 3, "parse player");
  expect_eq(view.weapon_type, 42, "parse weapon");
  expect_eq(view.remove_timer, 17, "parse timer");

  BWAPI::BulletData out{};
  view.sprite_visibility = 1u << 1;  // visible to player 1
  snapshot_convert::fill_bullet_data(out, 7, view, 11, 22, /*self=*/1);
  expect_eq(out.id, 7, "bullet id");
  expect_eq(out.type, 42, "bullet type=weapon");
  expect_eq(out.source, 11, "bullet source");
  expect_eq(out.target, 22, "bullet target");
  expect_eq(out.positionX, 100, "bullet x");
  expect_eq(out.positionY, 200, "bullet y");
  expect_eq(out.removeTimer, 17, "bullet timer");
  expect(out.exists, "bullet exists");
  expect(out.isVisible[1], "visible to self");
  expect(!out.isVisible[0], "not visible p0 without CMI");
  expect(out.angle == 0.0, "direction 64 → angle 0");
  expect(out.velocityX == 1.0, "velocityX 256/256");
}

static void test_client_struct_field_presence() {
  // Sanity: fields the audit targets exist at stable Client layout positions
  // (full ABI offsetof proof remains jbwapi-layout-test on Win32).
  BWAPI::UnitData u{};
  u.interceptorCount = 1;
  u.scarabCount = 2;
  u.shields = 3;
  u.energy = 4;
  u.isCloaked = true;
  u.isDetected = true;
  u.isInvincible = true;
  u.isCompleted = true;
  u.isConstructing = true;
  u.remainingBuildTime = 5;
  u.remainingTrainTime = 6;
  u.remainingResearchTime = 7;
  u.remainingUpgradeTime = 8;
  u.order = 9;
  u.target = 10;
  u.carrier = 11;
  u.addon = 12;
  expect_eq(u.interceptorCount, 1, "UnitData.interceptorCount writable");
  expect_eq(u.scarabCount, 2, "UnitData.scarabCount writable");

  BWAPI::PlayerData p{};
  p.upgradeLevel[0] = 2;
  p.hasResearched[BWAPI::TechTypes::Enum::Stim_Packs] = true;
  p.hasResearched[BWAPI::TechTypes::Enum::Nuclear_Strike] = true;
  expect_eq(p.upgradeLevel[0], 2, "PlayerData.upgradeLevel writable");
  expect(p.hasResearched[BWAPI::TechTypes::Enum::Nuclear_Strike],
         "PlayerData.hasResearched[Nuclear_Strike]");

  BWAPI::BulletData b{};
  b.exists = true;
  b.type = 1;
  expect(b.exists, "BulletData.exists writable");
}

static void test_is_attack_frame_anim() {
  namespace IA = snapshot_convert::IscriptAnim;
  // Exact iscript ids used by SCR CImage::anim (verified Dragoon dumps).
  expect_eq(static_cast<int>(IA::GndAttkInit), 0x02, "GndAttkInit==0x02");
  expect_eq(static_cast<int>(IA::AirAttkInit), 0x03, "AirAttkInit==0x03");
  expect_eq(static_cast<int>(IA::GndAttkRpt), 0x05, "GndAttkRpt==0x05");
  expect_eq(static_cast<int>(IA::AirAttkRpt), 0x06, "AirAttkRpt==0x06");
  expect(snapshot_convert::is_attack_frame_anim(IA::GndAttkInit), "GndAttkInit");
  expect(snapshot_convert::is_attack_frame_anim(IA::GndAttkRpt), "GndAttkRpt");
  expect(snapshot_convert::is_attack_frame_anim(IA::AirAttkInit), "AirAttkInit");
  expect(snapshot_convert::is_attack_frame_anim(IA::AirAttkRpt), "AirAttkRpt");
  expect(snapshot_convert::is_attack_frame_anim(0x02), "raw 0x02 attack");
  expect(snapshot_convert::is_attack_frame_anim(0x05), "raw 0x05 attack");
  expect(snapshot_convert::is_attack_frame_anim(0x03), "raw 0x03 attack");
  expect(snapshot_convert::is_attack_frame_anim(0x06), "raw 0x06 attack");
  expect(!snapshot_convert::is_attack_frame_anim(IA::Walking), "Walking not attack");
  expect(!snapshot_convert::is_attack_frame_anim(IA::GndAttkToIdle),
         "GndAttkToIdle not attack");
  expect(!snapshot_convert::is_attack_frame_anim(IA::CastSpell),
         "CastSpell not attack-frame");
  expect(!snapshot_convert::is_attack_frame_anim(IA::Init), "Init not");
}

// Offline multi-frame: Zealot/Dragoon-style Init then Rpt must keep
// isAttackFrame true for the whole swing (cooldown-rise proxy is only 1 frame).
static void test_is_attack_frame_multi_frame_anim() {
  namespace IA = snapshot_convert::IscriptAnim;
  // Frame sequence: idle → GndAttkInit (several frames) → GndAttkRpt → idle.
  const std::uint8_t seq[] = {
      IA::Walking,     IA::GndAttkInit, IA::GndAttkInit, IA::GndAttkInit,
      IA::GndAttkRpt,  IA::GndAttkRpt,  IA::GndAttkRpt,  IA::WalkingToIdle};
  // Cooldown-rise only on the first attack frame (legacy proxy).
  const bool starting[] = {false, true, false, false, false, false, false, false};
  int true_streak = 0;
  int max_streak = 0;
  for (std::size_t i = 0; i < sizeof(seq); ++i) {
    const bool legacy =
        snapshot_convert::compute_is_attack_frame(starting[i], false, 0);
    const bool anim_based =
        snapshot_convert::compute_is_attack_frame(starting[i], true, seq[i]);
    if (i == 1) {
      expect(legacy, "legacy true only on cooldown rise");
      expect(anim_based, "anim true on GndAttkInit start");
    } else if (i >= 2 && i <= 6) {
      expect(!legacy, "legacy false mid-swing");
      expect(anim_based, "anim true mid-swing");
    } else {
      expect(!legacy, "legacy false idle");
      expect(!anim_based, "anim false idle");
    }
    if (anim_based) {
      ++true_streak;
      if (true_streak > max_streak) max_streak = true_streak;
    } else {
      true_streak = 0;
    }
  }
  expect_eq(max_streak, 6, "anim isAttackFrame stays true for 6-frame swing");
}

static void test_sprite_image_offsets_verified() {
  // SC:R 1.23.10.13515 verified (Dragoon type=66): mainGraphic @0x1C, anim @0x16.
  expect(layout::Sprite::size == 40, "Sprite size 40");
  expect(layout::Sprite::version_specific == 20, "Sprite.version_specific @20");
  expect_eq(static_cast<int>(layout::Sprite::main_graphic), 0x1C,
            "Sprite.main_graphic @0x1C");
  expect_eq(static_cast<int>(layout::Image::anim), 0x16, "Image.anim @0x16");
  expect(isattackframe_diag::k_cand_lo == layout::Sprite::version_specific,
         "diag cand_lo matches version_specific");
  expect(isattackframe_diag::k_sprite_bytes == layout::Sprite::size,
         "diag sprite_bytes matches Sprite::size");
  // compute path: null mainGraphic keeps cooldown-proxy fallback.
  expect(snapshot_convert::compute_is_attack_frame(true, false, 0),
         "fallback true when no primary anim");
  expect(!snapshot_convert::compute_is_attack_frame(false, false, 0),
         "fallback false when no primary anim");
  expect(snapshot_convert::compute_is_attack_frame(false, true, 0x02),
         "primary GndAttkInit even without cooldown rise");
  expect(snapshot_convert::compute_is_attack_frame(false, true, 0x05),
         "primary GndAttkRpt");
  expect(snapshot_convert::compute_is_attack_frame(false, true, 0x03),
         "primary AirAttkInit");
  expect(snapshot_convert::compute_is_attack_frame(false, true, 0x06),
         "primary AirAttkRpt");
  expect(!snapshot_convert::compute_is_attack_frame(true, true, 0x0B),
         "primary Walking overrides cooldown-proxy true");
}

static void test_isattackframe_diag_helpers() {
  namespace d = isattackframe_diag;
  expect(d::is_target_unit_type(BWAPI::UnitTypes::Enum::Protoss_Zealot), "Zealot");
  expect(d::is_target_unit_type(BWAPI::UnitTypes::Enum::Protoss_Dragoon), "Dragoon");
  expect(d::is_target_unit_type(BWAPI::UnitTypes::Enum::Hero_Fenix_Zealot),
         "Fenix Zealot");
  expect(d::is_target_unit_type(BWAPI::UnitTypes::Enum::Hero_Fenix_Dragoon),
         "Fenix Dragoon");
  expect(!d::is_target_unit_type(BWAPI::UnitTypes::Enum::Protoss_Probe), "Probe not");
  expect(!d::is_target_unit_type(BWAPI::UnitTypes::Enum::Terran_Marine), "Marine not");
  expect(d::is_attack_start(/*gcd=*/15, /*ogcd=*/0, /*acd=*/0, /*oacd=*/0),
         "ground CD rise");
  expect(d::is_attack_start(0, 0, 22, 0), "air CD rise");
  expect(!d::is_attack_start(10, 10, 5, 5), "no CD rise");
  expect(!d::is_attack_start(5, 10, 3, 8), "CD falling not start");
}

static void test_recently_attacked_event() {
  namespace sc = snapshot_convert;
  expect(sc::recently_attacked_from_event(sc::k_attacked_event_color, 1),
         "color 174 + timer>0");
  expect(sc::recently_attacked_from_event(sc::k_attacked_event_color, 48),
         "color 174 + timer mid-window");
  expect(!sc::recently_attacked_from_event(sc::k_attacked_event_color, 0),
         "color 174 + timer 0 clears");
  expect(!sc::recently_attacked_from_event(17, 20), "train/morph color not attack");
  expect(!sc::recently_attacked_from_event(0, 0), "idle event");
  // Event path preferred when have_event_fields.
  expect(sc::compute_recently_attacked(true, sc::k_attacked_event_color, 5, 100, -1),
         "compute prefers event");
  expect(!sc::compute_recently_attacked(true, sc::k_attacked_event_color, 0, 100, 99),
         "event timer 0 wins over fresh damage frame");
}

// Offline: HP/shield drop turns recentlyAttacked on; clears after 48-frame window.
static void test_recently_attacked_damage_window() {
  namespace sc = snapshot_convert;
  expect_eq(sc::k_under_attack_window_frames, 48, "window 48");
  expect(sc::hp_or_shield_dropped(100, 80, 50, 50), "HP drop");
  expect(sc::hp_or_shield_dropped(100, 100, 50, 30), "shield drop");
  expect(!sc::hp_or_shield_dropped(80, 100, 30, 50), "heal not drop");
  expect(!sc::hp_or_shield_dropped(100, 100, 50, 50), "unchanged");

  int last = -1;
  last = sc::bump_last_damage_frame(/*frame=*/10, last, /*had_prior=*/true,
                                    100, 90, 40, 40);
  expect_eq(last, 10, "bump on HP drop");
  expect(sc::recently_attacked_from_damage(10, last), "on at damage frame");
  expect(sc::recently_attacked_from_damage(10 + 47, last), "still on at +47");
  expect(!sc::recently_attacked_from_damage(10 + 48, last), "clears at +48");
  expect(!sc::recently_attacked_from_damage(10 + 100, last), "stays clear later");

  // No prior snapshot (new unit / rematch): spawn HP must not arm the window.
  last = sc::bump_last_damage_frame(0, -1, /*had_prior=*/false, 0, 100, 0, 50);
  expect_eq(last, -1, "new unit no false damage");
  expect(!sc::recently_attacked_from_damage(0, last), "new unit not under attack");

  // Rematch clear: last_damage_frame reset to -1.
  expect(!sc::recently_attacked_from_damage(5, -1), "rematch cleared");

  // Damage-only compute path (no event fields).
  last = sc::bump_last_damage_frame(20, -1, true, 200, 150, 100, 80);
  expect(sc::compute_recently_attacked(false, 0, 0, 20, last), "damage path on");
  expect(!sc::compute_recently_attacked(false, 0, 0, 20 + 48, last),
         "damage path clears after window");

  // UnitData.recentlyAttacked is the shared-memory bit isUnderAttack reads.
  BWAPI::UnitData u{};
  u.recentlyAttacked = true;
  expect(u.recentlyAttacked, "UnitData.recentlyAttacked writable");
}

int main() {
  test_layout_constants();
  test_ceil256();
  test_fighter_counts();
  test_tech_always_researched();
  test_bullet_parse_and_fill();
  test_client_struct_field_presence();
  test_is_attack_frame_anim();
  test_is_attack_frame_multi_frame_anim();
  test_sprite_image_offsets_verified();
  test_isattackframe_diag_helpers();
  test_recently_attacked_event();
  test_recently_attacked_damage_window();
  std::printf("snapshot_conversion failures=%d\n", failures);
  return failures == 0 ? 0 : 1;
}
