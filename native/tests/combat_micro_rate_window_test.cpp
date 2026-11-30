// Combat micro rate/dedup windows: Zealot/Dragoon kite (Move→Attack_Unit→Move
// every 4–8 frames) must not be dropped as rate_limited/deduped. Gather /
// Return_Cargo / Build / Build_Addon share the short windows; macro windows
// stay long for Rally/Follow/Repair/Train.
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

  expect(kDefaultCombatDedupFrames == 6, "default combat dedup 6");
  expect(kDefaultCombatHotRateLimitFrames == 2, "default combat hot 2");
  expect(kDefaultDedupFrames == 48 && kDefaultHotRateLimitFrames == 24,
         "macro windows remain 48/24");
  expect(is_combat_micro_uct(UCT::Move) && is_combat_micro_uct(UCT::Attack_Unit)
             && is_combat_micro_uct(UCT::Attack_Move) && is_combat_micro_uct(UCT::Patrol)
             && is_combat_micro_uct(UCT::Right_Click_Unit)
             && is_combat_micro_uct(UCT::Right_Click_Position)
             && is_combat_micro_uct(UCT::Stop) && is_combat_micro_uct(UCT::Hold_Position)
             && is_combat_micro_uct(UCT::Gather) && is_combat_micro_uct(UCT::Return_Cargo)
             && is_combat_micro_uct(UCT::Build) && is_combat_micro_uct(UCT::Build_Addon),
         "combat micro UCT set includes Gather/Return_Cargo/Build");
  expect(!is_combat_micro_uct(UCT::Follow) && !is_combat_micro_uct(UCT::Set_Rally_Position)
             && !is_combat_micro_uct(UCT::Repair) && !is_combat_micro_uct(UCT::Train),
         "Follow/Rally/Repair/Train stay macro");

  // ---- Zealot kite: Move → Attack_Unit → Move at 4–8 frame cadence ----
  {
    CommandDeduper dedup;  // defaults: combat 6/2, macro 48/24
    constexpr int kUnit = 42;  // stand-in Zealot/Dragoon index
    Cmd move;
    move.type = UCT::Move;
    move.unitIndex = kUnit;
    move.x = 640;
    move.y = 480;
    Cmd attack;
    attack.type = UCT::Attack_Unit;
    attack.unitIndex = kUnit;
    attack.targetIndex = 99;
    attack.x = 700;
    attack.y = 500;
    attack.unitType = UT::Protoss_Probe;  // type id unused for Attack_Unit path
    attack.targetType = UT::Zerg_Zergling;

    std::vector<uint8_t> out;
    auto r0 = encode_batch(&move, 1, out, &dedup, 1000);
    expect(r0.encoded == 1 && r0.rate_limited == 0 && r0.deduped == 0,
           "kite: first Move encodes");

    // 4 frames later: Attack_Unit (type change) must pass.
    out.clear();
    auto r1 = encode_batch(&attack, 1, out, &dedup, 1004);
    expect(r1.encoded == 1 && r1.rate_limited == 0 && r1.deduped == 0,
           "kite: Move→Attack_Unit at +4f not dropped");

    // 8 frames after attack: Move again (type change) must pass.
    out.clear();
    auto r2 = encode_batch(&move, 1, out, &dedup, 1012);
    expect(r2.encoded == 1 && r2.rate_limited == 0 && r2.deduped == 0,
           "kite: Attack_Unit→Move at +8f not dropped");

    // Full stutter cycle at 6f: Move→Attack→Move→Attack
    CommandDeduper d2;
    int frame = 2000;
    int encoded = 0;
    int dropped = 0;
    for (int i = 0; i < 8; ++i) {
      Cmd c = (i % 2 == 0) ? move : attack;
      out.clear();
      auto r = encode_batch(&c, 1, out, &d2, frame);
      encoded += r.encoded;
      dropped += r.rate_limited + r.deduped;
      frame += 6;
    }
    expect(encoded == 8 && dropped == 0,
           "kite: 8 alternating cmds every 6f all encode");
  }

  // ---- Dragoon: Attack_Unit target swap must bypass combat hot rate ----
  {
    CommandDeduper dedup;
    Cmd a;
    a.type = UCT::Attack_Unit;
    a.unitIndex = 7;
    a.targetIndex = 10;
    a.x = 100;
    a.y = 100;
    a.unitType = UT::Protoss_Probe;
    a.targetType = UT::Terran_Marine;
    Cmd b = a;
    b.targetIndex = 11;  // new focus
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&a, 1, out, &dedup, 50);
    out.clear();
    auto r2 = encode_batch(&b, 1, out, &dedup, 51);  // dt=1 < combat_hot=2
    expect(r1.encoded == 1 && r2.encoded == 1 && r2.rate_limited == 0,
           "Attack_Unit target change bypasses combat hot rate");
  }

  // ---- Same-type same-target Move spam still combat-rate-limited ----
  {
    CommandDeduper dedup;
    Cmd m;
    m.type = UCT::Move;
    m.unitIndex = 3;
    m.x = 0;
    m.y = 0;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&m, 1, out, &dedup, 10);
    Cmd m2 = m;
    m2.x = 64;  // new tile → new fingerprint (bypasses dedup)
    out.clear();
    auto r2 = encode_batch(&m2, 1, out, &dedup, 11);  // dt=1 < 2
    expect(r1.encoded == 1 && r2.encoded == 0 && r2.rate_limited == 1,
           "same-type Move retarget still combat-rate-limited at dt<2");
    out.clear();
    auto r3 = encode_batch(&m2, 1, out, &dedup, 12);  // dt=2
    expect(r3.encoded == 1 && r3.rate_limited == 0,
           "combat hot edge re-admit at dt==2");
  }

  // ---- Gather retarget uses short windows (target change bypasses hot) ----
  {
    CommandDeduper dedup;
    Cmd g;
    g.type = UCT::Gather;
    g.unitIndex = 5;
    g.targetIndex = 80;
    g.x = 32;
    g.y = 32;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&g, 1, out, &dedup, 100);
    Cmd g2 = g;
    g2.targetIndex = 81;  // retarget mineral
    g2.x = 96;
    out.clear();
    auto r2 = encode_batch(&g2, 1, out, &dedup, 101);  // dt=1 < combat_hot=2
    expect(r1.encoded == 1 && r2.encoded == 1 && r2.rate_limited == 0 && r2.deduped == 0,
           "Gather target change bypasses short hot rate");
  }

  // ---- Macro Follow still uses long hot window ----
  {
    CommandDeduper dedup;
    Cmd f;
    f.type = UCT::Follow;
    f.unitIndex = 5;
    f.targetIndex = 80;
    f.x = 32;
    f.y = 32;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&f, 1, out, &dedup, 100);
    Cmd f2 = f;
    f2.targetIndex = 81;
    f2.x = 96;
    out.clear();
    auto r2 = encode_batch(&f2, 1, out, &dedup, 105);
    expect(r1.encoded == 1 && r2.encoded == 0 && r2.rate_limited == 1,
           "Follow retarget still macro-rate-limited inside 24f");
    out.clear();
    auto r3 = encode_batch(&f2, 1, out, &dedup, 124);
    expect(r3.encoded == 1 && r3.rate_limited == 0,
           "Follow re-admit at macro hot edge dt==24");
  }

  // ---- Train never rate-limited; identical Train still dedup-safe ----
  {
    CommandDeduper dedup;
    Cmd train;
    train.type = UCT::Train;
    train.unitIndex = 20;
    train.extra = UT::Protoss_Probe;
    train.unitType = 154;  // Gateway-ish
    std::vector<uint8_t> out;
    auto t1 = encode_batch(&train, 1, out, &dedup, 1);
    out.clear();
    auto t2 = encode_batch(&train, 1, out, &dedup, 2);
    expect(t1.encoded == 1 && t1.rate_limited == 0, "Train first ok");
    expect(t2.rate_limited == 0 && t2.deduped == 1, "Train repeat deduped not rate-limited");
  }

  if (failures) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("all combat micro rate-window tests passed\n");
  return 0;
}
