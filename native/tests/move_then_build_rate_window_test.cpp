// Move/Gather → Build(Protoss_Pylon) within 1–10 frames must encode (not
// rate_limited / deduped). Same-unit Build→Build uses short hot=2 / dedup=6;
// tile or building-type changes pass immediately.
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
  constexpr int kForge = 166;  // Protoss_Forge (stand-in alternate type)
  constexpr int kProbe = 11;
  constexpr int kMineral = 200;

  expect(is_build_uct(UCT::Build) && is_build_uct(UCT::Build_Addon),
         "Build/Build_Addon classified");
  expect(is_combat_micro_uct(UCT::Build) && is_combat_micro_uct(UCT::Build_Addon),
         "Build/Build_Addon use short windows");
  expect(!is_rate_limited_uct(UCT::Build) && !is_rate_limited_uct(UCT::Build_Addon),
         "Build* not on macro hot=24 path");
  expect(kDefaultCombatDedupFrames == 6 && kDefaultCombatHotRateLimitFrames == 2,
         "short windows are hot=2 / dedup=6");

  Cmd move;
  move.type = UCT::Move;
  move.unitIndex = kProbe;
  move.x = 64;
  move.y = 64;
  move.unitType = UT::Protoss_Probe;

  Cmd gather;
  gather.type = UCT::Gather;
  gather.unitIndex = kProbe;
  gather.targetIndex = kMineral;
  gather.x = 320;
  gather.y = 240;
  gather.unitType = UT::Protoss_Probe;
  gather.targetType = 176;

  Cmd build;
  build.type = UCT::Build;
  build.unitIndex = kProbe;
  build.x = 96;
  build.y = 128;
  build.extra = kPylon;
  build.unitType = UT::Protoss_Probe;
  build.selfRace = 2;

  // ---- Move → Build(Pylon) at +1..+10f: always encodes ----
  {
    for (int delay : {1, 2, 4, 6, 8, 10}) {
      CommandDeduper dedup;
      std::vector<uint8_t> out;
      auto rm = encode_batch(&move, 1, out, &dedup, 1000);
      out.clear();
      auto rb = encode_batch(&build, 1, out, &dedup, 1000 + delay);
      char name[96];
      std::snprintf(name, sizeof(name),
                    "Move→Build(Pylon) +%df encodes (not rate_limited/deduped)", delay);
      expect(rm.encoded == 1 && rb.encoded == 1 && rb.rate_limited == 0 && rb.deduped == 0
                 && !out.empty(),
             name);
    }
  }

  // ---- Gather → Build(Pylon) at +1..+10f ----
  {
    for (int delay : {1, 5, 10}) {
      CommandDeduper dedup;
      std::vector<uint8_t> out;
      auto rg = encode_batch(&gather, 1, out, &dedup, 2000);
      out.clear();
      auto rb = encode_batch(&build, 1, out, &dedup, 2000 + delay);
      char name[96];
      std::snprintf(name, sizeof(name),
                    "Gather→Build(Pylon) +%df encodes", delay);
      expect(rg.encoded == 1 && rb.encoded == 1 && rb.rate_limited == 0 && rb.deduped == 0
                 && !out.empty(),
             name);
    }
  }

  // ---- Same-tile same-type Build→Build still short-window throttled ----
  {
    CommandDeduper dedup;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&build, 1, out, &dedup, 3000);
    out.clear();
    auto r2 = encode_batch(&build, 1, out, &dedup, 3001);  // dt=1 < hot=2 / dedup=6
    expect(r1.encoded == 1 && r2.encoded == 0
               && (r2.deduped == 1 || r2.rate_limited == 1),
           "identical Build within short window still dropped");
    out.clear();
    auto r3 = encode_batch(&build, 1, out, &dedup, 3006);  // dt=6 from first
    expect(r3.encoded == 1 && r3.rate_limited == 0 && r3.deduped == 0,
           "identical Build re-admits at short dedup edge");
  }

  // ---- Build tile change passes immediately ----
  {
    CommandDeduper dedup;
    std::vector<uint8_t> out;
    encode_batch(&build, 1, out, &dedup, 4000);
    Cmd moved = build;
    moved.x = 160;  // new tile (≥32px)
    moved.y = 128;
    out.clear();
    auto r = encode_batch(&moved, 1, out, &dedup, 4001);
    expect(r.encoded == 1 && r.rate_limited == 0 && r.deduped == 0,
           "Build tile change passes immediately");
  }

  // ---- Build building-type change passes immediately ----
  {
    CommandDeduper dedup;
    std::vector<uint8_t> out;
    encode_batch(&build, 1, out, &dedup, 5000);
    Cmd forge = build;
    forge.extra = kForge;
    out.clear();
    auto r = encode_batch(&forge, 1, out, &dedup, 5001);
    expect(r.encoded == 1 && r.rate_limited == 0 && r.deduped == 0,
           "Build building-type change passes immediately");
  }

  // ---- Build_Addon after Move within short window ----
  {
    CommandDeduper dedup;
    std::vector<uint8_t> out;
    encode_batch(&move, 1, out, &dedup, 6000);
    Cmd addon;
    addon.type = UCT::Build_Addon;
    addon.unitIndex = kProbe;
    addon.x = 128;
    addon.y = 96;
    addon.extra = UT::Terran_Comsat_Station;
    addon.unitType = 112;  // Command Center-ish
    out.clear();
    auto r = encode_batch(&addon, 1, out, &dedup, 6002);
    expect(r.encoded == 1 && r.rate_limited == 0 && r.deduped == 0,
           "Move→Build_Addon +2f encodes");
  }

  if (failures) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("all move-then-build rate-window tests passed\n");
  return 0;
}
