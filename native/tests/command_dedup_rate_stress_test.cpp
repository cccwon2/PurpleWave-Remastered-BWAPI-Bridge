// Dedup / hot rate-limit stress: hundreds of identical cmds, window edge
// re-admit, hot_command_rate_limit_frames counting, distinct units/cmds pass.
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

  // ---- Hundreds of identical Move/frame: first encodes, rest dedupe ----
  {
    CommandDeduper dedup;
    dedup.window_frames = 48;
    dedup.hot_rate_limit_frames = 0;  // isolate fingerprint dedup
    constexpr int kN = 500;
    std::vector<Cmd> cmds(static_cast<size_t>(kN));
    for (int i = 0; i < kN; ++i) {
      cmds[static_cast<size_t>(i)].type = UCT::Move;
      cmds[static_cast<size_t>(i)].unitIndex = 7;
      cmds[static_cast<size_t>(i)].x = 100;
      cmds[static_cast<size_t>(i)].y = 200;
    }
    std::vector<uint8_t> out;
    auto r = encode_batch(cmds.data(), kN, out, &dedup, 1000);
    expect(r.encoded == 1 && r.deduped == kN - 1 && r.rate_limited == 0,
           "500 identical same-frame → 1 encode + 499 dedup");
    expect(r.select_groups == 1 && !out.empty(), "one select group emitted");
  }

  // ---- Cross-frame identical spam within window ----
  {
    CommandDeduper dedup;
    dedup.window_frames = 48;
    dedup.hot_rate_limit_frames = 0;
    Cmd c;
    c.type = UCT::Right_Click_Position;
    c.unitIndex = 3;
    c.x = 32;
    c.y = 64;
    int encoded = 0;
    int deduped = 0;
    for (int f = 0; f < 40; ++f) {
      std::vector<uint8_t> out;
      auto r = encode_batch(&c, 1, out, &dedup, 2000 + f);
      encoded += r.encoded;
      deduped += r.deduped;
    }
    expect(encoded == 1 && deduped == 39, "40-frame identical spam: 1 admit + 39 dedup");
  }

  // ---- Window edge: dt == window_frames re-admits ----
  {
    CommandDeduper dedup;
    dedup.window_frames = 12;
    dedup.hot_rate_limit_frames = 0;
    Cmd c;
    c.type = UCT::Move;
    c.unitIndex = 1;
    c.x = 10;
    c.y = 10;
    std::vector<uint8_t> out;
    auto r0 = encode_batch(&c, 1, out, &dedup, 100);
    out.clear();
    auto mid = encode_batch(&c, 1, out, &dedup, 111);  // dt=11 < 12
    out.clear();
    auto edge = encode_batch(&c, 1, out, &dedup, 112);  // dt=12 → allow
    expect(r0.encoded == 1 && mid.deduped == 1 && edge.encoded == 1 && edge.deduped == 0,
           "dedup window edge re-admit at dt==window");
  }

  // ---- hot_rate_limit_frames: retarget still blocked until interval elapses ----
  {
    CommandDeduper dedup;
    dedup.window_frames = 48;
    dedup.hot_rate_limit_frames = 24;
    Cmd a;
    a.type = UCT::Move;
    a.unitIndex = 5;
    a.x = 0;
    a.y = 0;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&a, 1, out, &dedup, 5000);
    expect(r1.encoded == 1 && r1.rate_limited == 0, "rate-limit first admit");

    int blocked = 0;
    int leaked = 0;
    for (int dt = 1; dt < 24; ++dt) {
      Cmd b = a;
      b.x = dt * 64;  // new tile → new fingerprint (bypasses dedup)
      b.y = 0;
      out.clear();
      auto r = encode_batch(&b, 1, out, &dedup, 5000 + dt);
      blocked += r.rate_limited;
      if (!(r.encoded == 0 && r.rate_limited == 1 && r.deduped == 0)) ++leaked;
    }
    expect(blocked == 23 && leaked == 0, "23 frames rate-limited before edge");

    Cmd edge = a;
    edge.x = 64 * 30;
    edge.y = 0;
    out.clear();
    auto r_edge = encode_batch(&edge, 1, out, &dedup, 5000 + 24);
    expect(r_edge.encoded == 1 && r_edge.rate_limited == 0,
           "hot rate-limit edge re-admit at dt==24");
  }

  // ---- Count rate_limited across a burst of hot cmds (different tiles) ----
  {
    CommandDeduper dedup;
    dedup.window_frames = 48;
    dedup.hot_rate_limit_frames = 24;
    Cmd base;
    base.type = UCT::Attack_Move;
    base.unitIndex = 11;
    base.x = 0;
    base.y = 0;
    std::vector<uint8_t> out;
    encode_batch(&base, 1, out, &dedup, 100);
    int rate_limited = 0;
    int encoded = 0;
    for (int i = 0; i < 200; ++i) {
      Cmd c = base;
      c.x = (i + 1) * 64;
      c.y = (i + 1) * 32;
      out.clear();
      auto r = encode_batch(&c, 1, out, &dedup, 101 + i);
      rate_limited += r.rate_limited;
      encoded += r.encoded;
    }
    // First already at 100; frames 101.. until 100+24=124 blocked → 23, then
    // admits every 24 frames among remaining. Exact: from frame 101 to 300
    // (200 iters), admits when dt from last_hot >= 24.
    expect(rate_limited > 150 && encoded >= 7 && encoded <= 10,
           "200 hot retargets: most rate_limited, few admits");
    expect(rate_limited + encoded == 200, "every hot cmd counted encoded or rate_limited");
  }

  // ---- Different units are not blocked by each other's hot window ----
  {
    CommandDeduper dedup;
    dedup.window_frames = 48;
    dedup.hot_rate_limit_frames = 24;
    Cmd a, b;
    a.type = UCT::Move;
    a.unitIndex = 1;
    a.x = 10;
    a.y = 10;
    b.type = UCT::Move;
    b.unitIndex = 2;
    b.x = 10;
    b.y = 10;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&a, 1, out, &dedup, 10);
    out.clear();
    auto r2 = encode_batch(&b, 1, out, &dedup, 11);
    expect(r1.encoded == 1 && r2.encoded == 1 && r2.rate_limited == 0 && r2.deduped == 0,
           "different units not blocked by peer hot/dedup");
  }

  // ---- Different cmds (Train after Move) not blocked by hot rate-limit ----
  {
    CommandDeduper dedup;
    dedup.window_frames = 48;
    dedup.hot_rate_limit_frames = 24;
    Cmd move;
    move.type = UCT::Move;
    move.unitIndex = 9;
    move.x = 1;
    move.y = 1;
    Cmd train;
    train.type = UCT::Train;
    train.unitIndex = 9;
    train.extra = UT::Protoss_Probe;
    train.unitType = 160;
    std::vector<uint8_t> out;
    auto rm = encode_batch(&move, 1, out, &dedup, 50);
    out.clear();
    auto rt = encode_batch(&train, 1, out, &dedup, 51);
    expect(rm.encoded == 1 && rt.encoded == 1 && rt.rate_limited == 0,
           "Train after Move not rate-limited");

    // Same Train again: may dedupe, must not rate_limit.
    out.clear();
    auto rt2 = encode_batch(&train, 1, out, &dedup, 52);
    expect(rt2.rate_limited == 0 && (rt2.deduped == 1 || rt2.encoded == 1),
           "Train never rate-limited on repeat");
  }

  // ---- Mixed batch: many units same Move + one unique → batch select, no false drops ----
  {
    CommandDeduper dedup;
    dedup.window_frames = 48;
    dedup.hot_rate_limit_frames = 24;
    constexpr int kUnits = 30;
    std::vector<Cmd> cmds(static_cast<size_t>(kUnits));
    for (int i = 0; i < kUnits; ++i) {
      cmds[static_cast<size_t>(i)].type = UCT::Move;
      cmds[static_cast<size_t>(i)].unitIndex = i;
      cmds[static_cast<size_t>(i)].x = 128;
      cmds[static_cast<size_t>(i)].y = 256;
    }
    std::vector<uint8_t> out;
    auto r = encode_batch(cmds.data(), kUnits, out, &dedup, 1);
    expect(r.encoded == kUnits && r.deduped == 0 && r.rate_limited == 0,
           "30 distinct units same Move all encode");
    expect(r.select_groups == 3, "30 units → Select(12)+Select(12)+Select(6)");
  }

  // ---- Defaults match documented knobs ----
  {
    expect(kDefaultDedupFrames == 48, "default dedup window 48");
    expect(kDefaultHotRateLimitFrames == 24, "default hot_rate_limit_frames 24");
    CommandDeduper d;
    expect(d.window_frames == 48 && d.hot_rate_limit_frames == 24,
           "CommandDeduper defaults 48/24");
  }

  if (failures) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("all dedup/rate-limit stress tests passed\n");
  return 0;
}
