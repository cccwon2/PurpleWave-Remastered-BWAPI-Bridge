// Deterministic fuzz: seed=1337, 10k random UnitCommands through
// encode_legacy / encode_batch → translate_commands. No crash / UB / overflow.
#include "commands.h"
#include "jbwapi_unit_commands.h"

#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace {

// Minimal LCG — fixed sequence across platforms (no <random> variance).
struct Rng {
  uint32_t state;
  explicit Rng(uint32_t seed) : state(seed) {}
  uint32_t next() {
    state = state * 1664525u + 1013904223u;
    return state;
  }
  int bounded(int lo, int hi_exclusive) {
    if (hi_exclusive <= lo) return lo;
    return lo + static_cast<int>(next() % static_cast<uint32_t>(hi_exclusive - lo));
  }
};

int failures = 0;

void expect(bool ok, const char* name) {
  if (!ok) {
    std::printf("FAIL %s\n", name);
    ++failures;
  } else {
    std::printf("OK %s\n", name);
  }
}

uint32_t map_unit(uint16_t id) {
  // Treat 0 as null; everything else resolves (no expired-handle path in fuzz).
  return id ? (0xF0000000u | id) : 0u;
}

const int kUcts[] = {
    jbwapi_cmds::UCT::Attack_Move,       jbwapi_cmds::UCT::Attack_Unit,
    jbwapi_cmds::UCT::Build,             jbwapi_cmds::UCT::Build_Addon,
    jbwapi_cmds::UCT::Train,             jbwapi_cmds::UCT::Morph,
    jbwapi_cmds::UCT::Research,          jbwapi_cmds::UCT::Upgrade,
    jbwapi_cmds::UCT::Set_Rally_Position, jbwapi_cmds::UCT::Set_Rally_Unit,
    jbwapi_cmds::UCT::Move,              jbwapi_cmds::UCT::Patrol,
    jbwapi_cmds::UCT::Hold_Position,     jbwapi_cmds::UCT::Stop,
    jbwapi_cmds::UCT::Follow,            jbwapi_cmds::UCT::Gather,
    jbwapi_cmds::UCT::Return_Cargo,      jbwapi_cmds::UCT::Repair,
    jbwapi_cmds::UCT::Burrow,            jbwapi_cmds::UCT::Unburrow,
    jbwapi_cmds::UCT::Cloak,             jbwapi_cmds::UCT::Decloak,
    jbwapi_cmds::UCT::Siege,             jbwapi_cmds::UCT::Unsiege,
    jbwapi_cmds::UCT::Lift,              jbwapi_cmds::UCT::Land,
    jbwapi_cmds::UCT::Load,              jbwapi_cmds::UCT::Unload,
    jbwapi_cmds::UCT::Unload_All,        jbwapi_cmds::UCT::Unload_All_Position,
    jbwapi_cmds::UCT::Right_Click_Position, jbwapi_cmds::UCT::Right_Click_Unit,
    jbwapi_cmds::UCT::Halt_Construction, jbwapi_cmds::UCT::Cancel_Construction,
    jbwapi_cmds::UCT::Cancel_Addon,      jbwapi_cmds::UCT::Cancel_Train,
    jbwapi_cmds::UCT::Cancel_Train_Slot, jbwapi_cmds::UCT::Cancel_Morph,
    jbwapi_cmds::UCT::Cancel_Research,   jbwapi_cmds::UCT::Cancel_Upgrade,
    jbwapi_cmds::UCT::Use_Tech,          jbwapi_cmds::UCT::Use_Tech_Position,
    jbwapi_cmds::UCT::Use_Tech_Unit,     jbwapi_cmds::UCT::Place_COP,
    jbwapi_cmds::UCT::None,              jbwapi_cmds::UCT::Unknown,
    // Occasionally out-of-range UCT ids
    -1, 99, 1000,
};

jbwapi_cmds::Cmd random_cmd(Rng& rng) {
  using namespace jbwapi_cmds;
  Cmd c;
  c.type = kUcts[static_cast<size_t>(rng.bounded(0, static_cast<int>(sizeof(kUcts) / sizeof(kUcts[0]))))];
  // Mix valid, sentinel, and out-of-range ids/coords.
  switch (rng.bounded(0, 6)) {
    case 0: c.unitIndex = rng.bounded(0, 200); break;
    case 1: c.unitIndex = -1; break;
    case 2: c.unitIndex = 0xffff; break;
    case 3: c.unitIndex = 0xfffe; break;
    case 4: c.unitIndex = rng.bounded(0, 0xffff); break;
    default: c.unitIndex = rng.bounded(-100, 0x20000); break;
  }
  switch (rng.bounded(0, 5)) {
    case 0: c.targetIndex = rng.bounded(0, 200); break;
    case 1: c.targetIndex = -1; break;
    case 2: c.targetIndex = 0xffff; break;
    case 3: c.targetIndex = rng.bounded(-5, 0x10000); break;
    default: c.targetIndex = rng.bounded(0, 50); break;
  }
  switch (rng.bounded(0, 5)) {
    case 0:
      c.x = rng.bounded(0, 4096);
      c.y = rng.bounded(0, 4096);
      break;
    case 1:
      c.x = 32000;
      c.y = 32032;  // Position.None sentinel
      break;
    case 2:
      c.x = -1;
      c.y = 0x7fffffff;
      break;
    case 3:
      c.x = rng.bounded(-1000, 0x20000);
      c.y = rng.bounded(-1000, 0x20000);
      break;
    default:
      c.x = rng.bounded(0, 256);
      c.y = rng.bounded(0, 256);
      break;
  }
  c.extra = rng.bounded(-10, 300);
  // Bias unit/target types toward known special cases.
  static const int kTypes[] = {
      -1, UT::Terran_Marine, UT::Protoss_Carrier, UT::Protoss_Interceptor,
      UT::Protoss_Reaver, UT::Protoss_Scarab, UT::Zerg_Larva, UT::Zerg_Infested_Terran,
      UT::Terran_Bunker, UT::Terran_Refinery, UT::Zerg_Nydus_Canal, UT::Protoss_Probe,
      UT::None, 160, 156, 110, 72, 73, 85, 999,
  };
  c.unitType = kTypes[static_cast<size_t>(rng.bounded(0, static_cast<int>(sizeof(kTypes) / sizeof(kTypes[0]))))];
  c.targetType = kTypes[static_cast<size_t>(rng.bounded(0, static_cast<int>(sizeof(kTypes) / sizeof(kTypes[0]))))];
  c.selfRace = rng.bounded(0, 3);
  return c;
}

bool translate_safe(const std::vector<uint8_t>& legacy) {
  if (legacy.empty()) return true;
  try {
    int skipped = 0;
    auto pkts = translate_commands(legacy.data(), legacy.size(), map_unit, &skipped);
    // Encoded stream from encode_* should always parse; skipped only on null handles.
    (void)pkts;
    (void)skipped;
    return true;
  } catch (const std::runtime_error&) {
    // Should not happen for encode_legacy output — count as failure.
    return false;
  } catch (...) {
    return false;
  }
}

}  // namespace

int main() {
  using namespace jbwapi_cmds;

  constexpr uint32_t kSeed = 1337;
  constexpr int kIters = 10000;

  Rng rng(kSeed);
  int encoded_ok = 0;
  int rejected = 0;
  int translate_fail = 0;
  int batch_translate_fail = 0;

  CommandDeduper dedup;
  std::vector<Cmd> batch;
  batch.reserve(16);

  for (int i = 0; i < kIters; ++i) {
    Cmd c = random_cmd(rng);

    // Single-command encode → translate.
    auto legacy = encode_legacy(c);
    if (legacy.empty()) {
      ++rejected;
    } else {
      ++encoded_ok;
      if (!translate_safe(legacy)) ++translate_fail;
    }

    // Also exercise sentinel filter + batch path periodically.
    batch.push_back(c);
    if (batch.size() >= 8 || i == kIters - 1) {
      std::vector<uint8_t> out;
      (void)encode_batch(batch.data(), static_cast<int>(batch.size()), out, &dedup,
                         /*frame=*/i);
      if (!out.empty() && !translate_safe(out)) ++batch_translate_fail;
      // Occasionally reset deduper mid-fuzz.
      if ((i % 500) == 0) dedup.reset();
      batch.clear();
    }
  }

  expect(encoded_ok + rejected == kIters, "every fuzz iter counted");
  expect(encoded_ok > 1000, "fuzz produced many successful encodes");
  expect(rejected > 100, "fuzz produced many clean rejects");
  expect(translate_fail == 0, "no translate failure on encode_legacy output");
  expect(batch_translate_fail == 0, "no translate failure on encode_batch output");

  // Replay seed must be deterministic: same first encode emptiness pattern.
  {
    Rng a(kSeed), b(kSeed);
    bool match = true;
    for (int i = 0; i < 64; ++i) {
      auto ca = random_cmd(a);
      auto cb = random_cmd(b);
      if (encode_legacy(ca) != encode_legacy(cb)) {
        match = false;
        break;
      }
    }
    expect(match, "seed 1337 deterministic across two RNGs");
  }

  std::printf("fuzz summary: iters=%d encoded=%d rejected=%d translate_fail=%d batch_fail=%d\n",
              kIters, encoded_ok, rejected, translate_fail, batch_translate_fail);

  if (failures) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("all unit-command fuzz tests passed\n");
  return 0;
}
