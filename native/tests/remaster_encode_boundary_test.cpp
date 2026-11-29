// Remaster encode/translate boundary cases: extreme coords, bad IDs,
// empty/overflow select, unsupported opcodes → safe encode or clean reject.
#include "commands.h"
#include "jbwapi_unit_commands.h"

#include <climits>
#include <cstdio>
#include <cstdint>
#include <stdexcept>
#include <string>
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

// Identity-ish remaster handle map (legacy 1-based id → opaque 32-bit).
uint32_t map_unit(uint16_t id) { return id ? (0xABC00000u | id) : 0u; }

std::vector<Packet> translate_ok(const std::vector<uint8_t>& legacy, int* skipped = nullptr) {
  return translate_commands(legacy.data(), legacy.size(), map_unit, skipped);
}

bool throws_runtime(const std::vector<uint8_t>& legacy) {
  try {
    (void)translate_commands(legacy.data(), legacy.size(), map_unit, nullptr);
    return false;
  } catch (const std::runtime_error&) {
    return true;
  } catch (...) {
    return false;
  }
}

bool action_opcode(const std::vector<uint8_t>& legacy, uint8_t* out) {
  std::vector<uint8_t> action;
  int n = 0;
  if (!jbwapi_cmds::split_select_action(legacy, action, n) || action.empty()) return false;
  *out = action[0];
  return true;
}

}  // namespace

int main() {
  using namespace jbwapi_cmds;

  // ---- 0x0c Build / Land: extreme tile coords truncate via put16, still translate ----
  {
    Cmd c;
    c.type = UCT::Build;
    c.unitIndex = 1;
    c.x = INT_MAX;
    c.y = INT_MIN;
    c.extra = 156;  // Pylon
    c.selfRace = 2;
    auto b = encode_legacy(c);
    expect(!b.empty() && b[4] == 0x0c, "build extreme coords encodes 0x0c");
    expect(b[6] == 0xff && b[7] == 0xff, "build x truncates to u16");
    expect(b[8] == 0x00 && b[9] == 0x00, "build y INT_MIN truncates to 0");
    auto pkts = translate_ok(b);
    expect(pkts.size() == 2 && pkts[0][0] == 0x63 && pkts[1][0] == 0x0c,
           "build → remaster select 0x63 + passthrough 0x0c");
  }

  // ---- 0x1f Train / 0x27 TrainFighter ----
  {
    Cmd train;
    train.type = UCT::Train;
    train.unitIndex = 0;
    train.extra = UT::Protoss_Probe;
    train.unitType = 160;
    auto t = encode_legacy(train);
    uint8_t op = 0;
    expect(action_opcode(t, &op) && op == 0x1f, "train probe action 0x1f");
    auto tp = translate_ok(t);
    expect(tp.size() == 2 && tp[1][0] == 0x1f, "train 0x1f passthrough remaster");

    Cmd fighter;
    fighter.type = UCT::Train;
    fighter.unitIndex = 9;
    fighter.extra = UT::Protoss_Interceptor;
    fighter.unitType = UT::Protoss_Carrier;
    auto f = encode_legacy(fighter);
    expect(action_opcode(f, &op) && op == 0x27, "train fighter action 0x27");
    auto fp = translate_ok(f);
    expect(fp.size() == 2 && fp[1].size() == 1 && fp[1][0] == 0x27,
           "train fighter 0x27 passthrough");
  }

  // ---- 0x60 / 0x61 / 0x63: Move + Attack_Move remaster map ----
  {
    Cmd move;
    move.type = UCT::Move;
    move.unitIndex = 3;
    move.x = 0;
    move.y = 0;
    auto m = encode_legacy(move);
    auto mp = translate_ok(m);
    expect(mp.size() == 2 && mp[0][0] == 0x63 && mp[1][0] == 0x60,
           "move → remaster 0x63 + 0x60");

    Cmd am;
    am.type = UCT::Attack_Move;
    am.unitIndex = 4;
    am.x = 65535;
    am.y = 65535;
    auto a = encode_legacy(am);
    auto ap = translate_ok(a);
    expect(ap.size() == 2 && ap[1][0] == 0x61, "attack_move → remaster 0x61");
    expect(ap[1][1] == 0xff && ap[1][2] == 0xff, "attack_move keeps extreme x bytes");
  }

  // ---- 0x32 Upgrade / 0x33 Cancel_Upgrade ----
  {
    Cmd up;
    up.type = UCT::Upgrade;
    up.unitIndex = 2;
    up.extra = 255;  // truncates to u8 in packet
    auto u = encode_legacy(up);
    uint8_t op = 0;
    expect(action_opcode(u, &op) && op == 0x32 && u.back() == 0xff, "upgrade 0x32 extreme id");
    auto upk = translate_ok(u);
    expect(upk.size() == 2 && upk[1][0] == 0x32, "upgrade passthrough");

    Cmd cu;
    cu.type = UCT::Cancel_Upgrade;
    cu.unitIndex = 2;
    auto c = encode_legacy(cu);
    expect(action_opcode(c, &op) && op == 0x33, "cancel_upgrade 0x33");
    auto cpk = translate_ok(c);
    expect(cpk.size() == 2 && cpk[1][0] == 0x33, "cancel_upgrade passthrough");
  }

  // ---- Bad unit / target IDs → empty encode (clean reject) ----
  {
    Cmd bad;
    bad.type = UCT::Move;
    bad.unitIndex = -1;
    bad.x = 1;
    bad.y = 1;
    expect(encode_legacy(bad).empty(), "reject unitIndex -1");

    bad.unitIndex = 0xffff;
    expect(encode_legacy(bad).empty(), "reject unitIndex 0xffff");

    Cmd atk;
    atk.type = UCT::Attack_Unit;
    atk.unitIndex = 1;
    atk.targetIndex = -1;
    atk.x = 10;
    atk.y = 10;
    expect(encode_legacy(atk).empty(), "reject Attack_Unit bad target");

    Cmd follow;
    follow.type = UCT::Follow;
    follow.unitIndex = 1;
    follow.targetIndex = 0x10000;
    follow.x = 1;
    follow.y = 1;
    expect(encode_legacy(follow).empty(), "reject Follow oversized target");
  }

  // ---- Unsupported UCT / tech → empty ----
  {
    Cmd unk;
    unk.type = UCT::Unknown;
    unk.unitIndex = 0;
    expect(encode_legacy(unk).empty(), "reject Unknown UCT");

    Cmd none;
    none.type = UCT::None;
    none.unitIndex = 0;
    expect(encode_legacy(none).empty(), "reject None UCT");

    Cmd tech;
    tech.type = UCT::Use_Tech_Position;
    tech.unitIndex = 0;
    tech.extra = Tech::Stim_Packs;  // no position order
    tech.x = 1;
    tech.y = 1;
    expect(encode_legacy(tech).empty(), "reject Use_Tech_Position without order");
  }

  // ---- Empty / overflow / truncated select → safe no-op or clean reject ----
  {
    // Empty input: translate loop is a no-op (no throw / no crash).
    auto empty_pkts = translate_ok({});
    expect(empty_pkts.empty(), "empty stream → empty output (safe)");

    expect(throws_runtime({0x09}), "truncated select header throws");
    // Count 0 is within the parser's ≤12 check; emits Remaster select(0).
    {
      auto z = translate_ok({0x09, 0});
      expect(z.size() == 1 && z[0].size() == 2 && z[0][0] == 0x63 && z[0][1] == 0,
             "select count 0 → remaster 0x63/0 (safe encode)");
    }
    expect(throws_runtime({0x09, 13, 1, 0}), "select count 13 overflow throws");
    // count=1 but missing unit words
    expect(throws_runtime({0x09, 1}), "truncated select body throws");
  }

  // ---- Unsupported legacy opcode → clean reject ----
  {
    expect(throws_runtime({0x00}), "opcode 0x00 unsupported throws");
    expect(throws_runtime({0xfe}), "opcode 0xfe unsupported throws");
    // Valid select then truncated action
    expect(throws_runtime({0x09, 1, 1, 0, 0x1f}), "truncated train payload throws");
  }

  // ---- Expired unit handle: skip, no abort of following cmds ----
  {
    std::vector<uint8_t> stream = {
        0x09, 1, 1, 0,              // select unit 1
        0x1a, 0,                    // stop
        0x09, 1, 2, 0,              // select unit 2
        0x1a, 0,
    };
    int skipped = 0;
    auto resolver = [](uint16_t id) -> uint32_t {
      // Expire handle 1; keep 2.
      if (id == 1) return 0;
      return id ? (0x10000u | id) : 0u;
    };
    auto pkts = translate_commands(stream.data(), stream.size(), resolver, &skipped);
    expect(skipped == 1, "expired select skipped once");
    // Stop after the expired select still translates (no unit handles).
    expect(pkts.size() == 3 && pkts[0][0] == 0x1a && pkts[1][0] == 0x63 && pkts[2][0] == 0x1a,
           "stop + remaining select+stop still translated");
  }

  // ---- encode_batch: empty / null / overflow select grouping stays ≤12 ----
  {
    std::vector<uint8_t> out;
    expect(encode_batch(nullptr, 5, out).encoded == 0 && out.empty(), "null batch no-op");
    Cmd dummy;
    dummy.type = UCT::Move;
    dummy.unitIndex = 0;
    expect(encode_batch(&dummy, 0, out).encoded == 0, "zero-count batch no-op");

    Cmd cmds[25];
    for (int i = 0; i < 25; ++i) {
      cmds[i].type = UCT::Move;
      cmds[i].unitIndex = i;
      cmds[i].x = 64;
      cmds[i].y = 64;
    }
    auto r = encode_batch(cmds, 25, out);
    expect(r.encoded == 25 && r.select_groups == 3, "25 moves → 12+12+1 groups");
    // Every select count byte must be ≤ 12.
    bool ok_counts = true;
    for (size_t i = 0; i + 1 < out.size();) {
      if (out[i] == 0x09) {
        if (out[i + 1] == 0 || out[i + 1] > 12) ok_counts = false;
        i += 2 + static_cast<size_t>(out[i + 1]) * 2;
        continue;
      }
      break;  // action follows; re-scan via translate
    }
    expect(ok_counts, "select counts never overflow 12");
    int skipped = 0;
    auto pkts = translate_ok(out, &skipped);
    expect(skipped == 0 && !pkts.empty() && pkts[0][0] == 0x63, "batched moves translate");
  }

  // ---- Null-target Move (0x60) with huge coords still remaps ----
  {
    Cmd c;
    c.type = UCT::Right_Click_Position;
    c.unitIndex = 8;
    c.x = -1;
    c.y = 0x1ffff;
    // Sentinel xy would be filtered by encode_batch; encode_legacy alone truncates.
    auto b = encode_legacy(c);
    expect(!b.empty() && b[4] == 0x14, "RC_Position extreme still encodes");
    auto pkts = translate_ok(b);
    expect(pkts.size() == 2 && pkts[1][0] == 0x60, "RC_Position → 0x60");
  }

  if (failures) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("all remaster encode boundary tests passed\n");
  return 0;
}
