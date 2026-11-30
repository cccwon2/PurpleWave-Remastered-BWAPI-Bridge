// After Build, the same worker's Gather / Return_Cargo within 2–10 frames must
// encode (not rate_limited / deduped). Probes previously idled because macro
// hot=24 / dedup=48 blocked re-engage after the prior Move/Gather.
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

  expect(is_combat_micro_uct(UCT::Gather) && is_combat_micro_uct(UCT::Return_Cargo),
         "Gather/Return_Cargo use short windows");
  expect(kDefaultCombatDedupFrames == 6 && kDefaultCombatHotRateLimitFrames == 2,
         "short windows are hot=2 / dedup=6");
  expect(is_combat_micro_uct(UCT::Build) && is_build_uct(UCT::Build)
             && !is_rate_limited_uct(UCT::Build),
         "Build uses short windows (not macro hot=24)");

  constexpr int kProbe = 11;
  constexpr int kMineral = 200;

  Cmd move_to_site;
  move_to_site.type = UCT::Move;
  move_to_site.unitIndex = kProbe;
  move_to_site.x = 64;
  move_to_site.y = 64;
  move_to_site.unitType = UT::Protoss_Probe;

  Cmd build;
  build.type = UCT::Build;
  build.unitIndex = kProbe;
  build.x = 64;
  build.y = 64;
  build.extra = 156;  // Protoss_Pylon
  build.unitType = UT::Protoss_Probe;
  build.selfRace = 2;

  Cmd gather;
  gather.type = UCT::Gather;
  gather.unitIndex = kProbe;
  gather.targetIndex = kMineral;
  gather.x = 320;
  gather.y = 240;
  gather.unitType = UT::Protoss_Probe;
  gather.targetType = 176;  // Resource_Mineral_Field-ish stand-in

  Cmd ret;
  ret.type = UCT::Return_Cargo;
  ret.unitIndex = kProbe;
  ret.unitType = UT::Protoss_Probe;

  // ---- Move → Build → Gather at +2..+10f: always encodes ----
  {
    for (int delay : {2, 4, 6, 8, 10}) {
      CommandDeduper dedup;
      std::vector<uint8_t> out;
      auto rm = encode_batch(&move_to_site, 1, out, &dedup, 1000);
      out.clear();
      auto rb = encode_batch(&build, 1, out, &dedup, 1001);
      out.clear();
      auto rg = encode_batch(&gather, 1, out, &dedup, 1001 + delay);
      char name[96];
      std::snprintf(name, sizeof(name),
                    "Move→Build→Gather +%df encodes (not rate_limited/deduped)", delay);
      expect(rm.encoded == 1 && rb.encoded == 1 && rg.encoded == 1 && rg.rate_limited == 0
                 && rg.deduped == 0 && !out.empty(),
             name);
    }
  }

  // ---- Move → Build → Return_Cargo at +2..+10f ----
  {
    for (int delay : {2, 5, 10}) {
      CommandDeduper dedup;
      std::vector<uint8_t> out;
      encode_batch(&move_to_site, 1, out, &dedup, 2000);
      out.clear();
      encode_batch(&build, 1, out, &dedup, 2001);
      out.clear();
      auto rr = encode_batch(&ret, 1, out, &dedup, 2001 + delay);
      char name[96];
      std::snprintf(name, sizeof(name),
                    "Move→Build→Return_Cargo +%df encodes", delay);
      expect(rr.encoded == 1 && rr.rate_limited == 0 && rr.deduped == 0 && !out.empty(),
             name);
    }
  }

  // ---- Prior Gather → Build → Gather (same mineral) within few frames ----
  // Build replaces the dedup fingerprint; type was Gather→Build→Gather so hot
  // last_uct stays Gather, but Build's remember() clears identical-intent block.
  {
    CommandDeduper dedup;
    std::vector<uint8_t> out;
    auto g0 = encode_batch(&gather, 1, out, &dedup, 3000);
    out.clear();
    auto rb = encode_batch(&build, 1, out, &dedup, 3002);
    out.clear();
    auto g1 = encode_batch(&gather, 1, out, &dedup, 3004);  // dt=4 from prior Gather
    expect(g0.encoded == 1 && rb.encoded == 1 && g1.encoded == 1 && g1.rate_limited == 0
               && g1.deduped == 0,
           "Gather→Build→Gather +4f encodes (Build clears dedup fp)");
  }

  // ---- Same-type same-target Gather spam still short-hot throttled ----
  {
    CommandDeduper dedup;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&gather, 1, out, &dedup, 4000);
    Cmd g2 = gather;
    g2.x = 400;  // xy zeroed in fingerprint for unit-targeted → still same fp
    out.clear();
    auto r2 = encode_batch(&g2, 1, out, &dedup, 4001);  // identical intent
    expect(r1.encoded == 1 && r2.encoded == 0 && (r2.deduped == 1 || r2.rate_limited == 1),
           "identical Gather within short window still dropped");
  }

  // ---- Gather target change still passes immediately ----
  {
    CommandDeduper dedup;
    std::vector<uint8_t> out;
    encode_batch(&gather, 1, out, &dedup, 5000);
    Cmd other = gather;
    other.targetIndex = kMineral + 1;
    out.clear();
    auto r = encode_batch(&other, 1, out, &dedup, 5001);
    expect(r.encoded == 1 && r.rate_limited == 0 && r.deduped == 0,
           "Gather target change passes immediately");
  }

  if (failures) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("all build-then-gather rate-window tests passed\n");
  return 0;
}
