// Gameless UnitCommand → legacy packet encoder tests (no SCR / no Windows).
#include "jbwapi_unit_commands.h"
#include <cstdio>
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
bool eq(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
  return a == b;
}
}  // namespace

int main() {
  using namespace jbwapi_cmds;

  // Train Probe (Protoss Gateway): Select + TrainUnit
  {
    Cmd c;
    c.type = UCT::Train;
    c.unitIndex = 5;
    c.extra = UT::Protoss_Probe;
    c.unitType = 160;  // Gateway
    auto b = encode_legacy(c);
    expect(eq(b, {0x09, 1, 6, 0, 0x1f, static_cast<uint8_t>(UT::Protoss_Probe), 0}),
        "train probe select+0x1f");
  }

  // Train Interceptor: Select + TrainFighter 0x27 (NOT 0x1F + type 73).
  // Live bug: Carriers over enemy with zero Interceptors after encoding 1f4900.
  {
    Cmd c;
    c.type = UCT::Train;
    c.unitIndex = 20;
    c.extra = UT::Protoss_Interceptor;  // 73
    c.unitType = UT::Protoss_Carrier;   // 72
    auto b = encode_legacy(c);
    expect(eq(b, {0x09, 1, 21, 0, 0x27}), "train interceptor → 0x27");
    // Even if trainer unitType is missing/wrong, trained type alone decides.
    c.unitType = -1;
    auto b2 = encode_legacy(c);
    expect(eq(b2, {0x09, 1, 21, 0, 0x27}), "train interceptor ignores missing unitType");
  }

  // Train Scarab: same TrainFighter opcode, no type payload.
  {
    Cmd c;
    c.type = UCT::Train;
    c.unitIndex = 7;
    c.extra = UT::Protoss_Scarab;  // 85
    c.unitType = UT::Protoss_Reaver;
    auto b = encode_legacy(c);
    expect(eq(b, {0x09, 1, 8, 0, 0x27}), "train scarab → 0x27");
  }

  // Move: Select + 0x14 ground right-click (matches Pluto opening encode.h).
  // Not 0x15+Orders::Move — that stalled Live C pylon/natural probes.
  {
    Cmd c;
    c.type = UCT::Move;
    c.unitIndex = 10;
    c.x = 100;
    c.y = 200;
    auto b = encode_legacy(c);
    expect(eq(b, {0x09, 1, 11, 0, 0x14, 100, 0, 200, 0, 0, 0, static_cast<uint8_t>(UT::None), 0, 0}),
        "move select+0x14 ground RC");
  }

  // Build Pylon tiles must stay tiles (not pixel-patched); no targetIndex.
  {
    Cmd c;
    c.type = UCT::Build;
    c.unitIndex = 2;
    c.x = 40;
    c.y = 50;
    c.extra = 156;  // Protoss_Pylon
    c.selfRace = 2;
    c.targetIndex = -1;
    expect(!fill_target_position_if_sentinel(c, 999, 999), "build tiles not position-patched");
    auto b = encode_legacy(c);
    expect(b[4] == 0x0c && b[5] == static_cast<uint8_t>(Ord::PlaceProtossBuilding), "build pylon order");
    expect(b[6] == 40 && b[8] == 50 && b[10] == 156, "build pylon tile+type");
  }

  // Attack_Move
  {
    Cmd c;
    c.type = UCT::Attack_Move;
    c.unitIndex = 1;
    c.x = 1;
    c.y = 2;
    auto b = encode_legacy(c);
    expect(b.size() == 4 + 11, "attack_move size");
    expect(b[4] == 0x15 && b[4 + 9] == static_cast<uint8_t>(Ord::AttackMove), "attack_move order");
  }

  // Right_Click_Position
  {
    Cmd c;
    c.type = UCT::Right_Click_Position;
    c.unitIndex = 0;
    c.x = 50;
    c.y = 60;
    auto b = encode_legacy(c);
    expect(eq(b, {0x09, 1, 1, 0, 0x14, 50, 0, 60, 0, 0, 0, static_cast<uint8_t>(UT::None), 0, 0}),
        "right_click_position");
  }

  // Right_Click_Unit
  {
    Cmd c;
    c.type = UCT::Right_Click_Unit;
    c.unitIndex = 2;
    c.targetIndex = 7;
    c.x = 10;
    c.y = 20;
    c.targetType = UT::None;
    auto b = encode_legacy(c);
    expect(eq(b, {0x09, 1, 3, 0, 0x14, 10, 0, 20, 0, 8, 0, static_cast<uint8_t>(UT::None), 0, 0}),
        "right_click_unit");
  }

  // JBWAPI Position.None (32000,32032) on Right_Click_Unit — Live C bridge.log spam.
  // fill_target_position_if_sentinel must rewrite to mineral pixels before encode.
  {
    Cmd c;
    c.type = UCT::Right_Click_Unit;
    c.unitIndex = 0;
    c.targetIndex = 8;
    c.x = 32000;
    c.y = 32032;
    c.targetType = 176;  // Resource_Mineral_Field
    expect(is_bwapi_position_sentinel(c.x, c.y), "none is sentinel");
    expect(fill_target_position_if_sentinel(c, 1500, 1600), "patch none→mineral xy");
    expect(c.x == 1500 && c.y == 1600, "coords patched");
    auto b = encode_legacy(c);
    expect(b.size() >= 14 && b[4] == 0x14, "patched right_click encodes 0x14");
    expect(b[5] == static_cast<uint8_t>(1500 & 0xff) && b[6] == static_cast<uint8_t>(1500 >> 8),
        "patched x");
    expect(b[7] == static_cast<uint8_t>(1600 & 0xff) && b[8] == static_cast<uint8_t>(1600 >> 8),
        "patched y");
  }

  // Build Pylon (Protoss)
  {
    Cmd c;
    c.type = UCT::Build;
    c.unitIndex = 3;
    c.x = 40;
    c.y = 50;
    c.extra = 156;  // Pylon
    c.selfRace = 2;
    auto b = encode_legacy(c);
    expect(b.size() == 4 + 8, "build size");
    expect(b[4] == 0x0c && b[5] == static_cast<uint8_t>(Ord::PlaceProtossBuilding), "build protoss order");
    expect(b[10] == 156 && b[11] == 0, "build pylon type");
  }

  // Gather
  {
    Cmd c;
    c.type = UCT::Gather;
    c.unitIndex = 4;
    c.targetIndex = 9;
    c.x = 1;
    c.y = 2;
    auto b = encode_legacy(c);
    expect(b[4] == 0x15 && b[4 + 9] == static_cast<uint8_t>(Ord::Harvest1), "gather Harvest1");
  }

  // Stop / Hold / Cancel construction
  {
    Cmd stop;
    stop.type = UCT::Stop;
    stop.unitIndex = 0;
    auto s = encode_legacy(stop);
    expect(eq(s, {0x09, 1, 1, 0, 0x1a, 0}), "stop");

    Cmd hold;
    hold.type = UCT::Hold_Position;
    hold.unitIndex = 0;
    auto h = encode_legacy(hold);
    expect(eq(h, {0x09, 1, 1, 0, 0x2b, 0}), "hold");

    Cmd cancel;
    cancel.type = UCT::Cancel_Construction;
    cancel.unitIndex = 0;
    auto cc = encode_legacy(cancel);
    expect(eq(cc, {0x09, 1, 1, 0, 0x18}), "cancel_construction");
  }

  // Carrier stop special-case
  {
    Cmd c;
    c.type = UCT::Stop;
    c.unitIndex = 1;
    c.unitType = UT::Protoss_Carrier;
    auto b = encode_legacy(c);
    expect(eq(b, {0x09, 1, 2, 0, 0x1b}), "carrier stop");
  }

  // Unsupported Use_Tech_Position (toggle / no-order tech) must reject, not fake.
  // EMP_Shockwave (2) IS encodable via CastEMPShockwave after the BWAPI 4.4 audit.
  {
    Cmd c;
    c.type = UCT::Use_Tech_Position;
    c.unitIndex = 0;
    c.extra = 32;  // Lurker_Aspect — TechType::getOrder is None
    c.x = 1;
    c.y = 1;
    expect(encode_legacy(c).empty(), "reject no-order Use_Tech_Position");
  }

  // Bad unit id
  {
    Cmd c;
    c.type = UCT::Move;
    c.unitIndex = -1;
    expect(encode_legacy(c).empty(), "reject bad unitIndex");
  }

  // Batch encode
  {
    Cmd cmds[2];
    cmds[0].type = UCT::Train;
    cmds[0].unitIndex = 1;
    cmds[0].extra = UT::Protoss_Probe;
    cmds[0].unitType = 160;
    cmds[1].type = UCT::Use_Tech_Position;
    cmds[1].unitIndex = 1;
    cmds[1].extra = 99;
    std::vector<uint8_t> out;
    auto r = encode_batch(cmds, 2, out);
    expect(r.encoded == 1 && r.unsupported == 1 && !out.empty(), "batch encode counts");
  }

  // Queued move bit
  {
    Cmd c;
    c.type = UCT::Move;
    c.unitIndex = 0;
    c.x = 0;
    c.y = 0;
    c.extra = 1;  // queued
    auto b = encode_legacy(c);
    expect(b.back() == 1, "queued move flag");
  }

  // Sentinel filter: Attack_Move with Position.None must not reach 0x15/0x61.
  {
    Cmd c;
    c.type = UCT::Attack_Move;
    c.unitIndex = 3;
    c.x = 32000;
    c.y = 32032;
    expect(should_filter_sentinel_xy(c), "attack_move none filtered");
    expect(!command_packet_includes_xy(UCT::Train), "train ignores xy");
    Cmd train;
    train.type = UCT::Train;
    train.unitIndex = 1;
    train.extra = UT::Terran_Marine;
    train.unitType = 111;  // Barracks
    train.x = 32000;
    train.y = 32032;
    expect(!should_filter_sentinel_xy(train), "train none not filtered");
  }

  // Attack_Unit: patchable → keep; unpatchable (fog / missing target pos) → filter.
  {
    Cmd ok;
    ok.type = UCT::Attack_Unit;
    ok.unitIndex = 0;
    ok.targetIndex = 5;
    ok.x = 32000;
    ok.y = 32032;
    expect(fill_target_position_if_sentinel(ok, 400, 500), "attack_unit patch");
    expect(!should_filter_sentinel_xy(ok), "patched attack_unit kept");

    Cmd leak;
    leak.type = UCT::Attack_Unit;
    leak.unitIndex = 0;
    leak.targetIndex = 5;
    leak.x = 32000;
    leak.y = 32032;
    expect(!fill_target_position_if_sentinel(leak, 32000, 32032), "bad target pos no patch");
    expect(should_filter_sentinel_xy(leak), "unpatchable attack_unit filtered");
  }

  // Move / Right_Click_Position sentinel → filter; RC_Unit after patch → encode.
  {
    Cmd move;
    move.type = UCT::Move;
    move.unitIndex = 0;
    move.x = 32000;
    move.y = 32064;  // Positions::Unknown
    expect(should_filter_sentinel_xy(move), "move unknown filtered");

    Cmd rc;
    rc.type = UCT::Right_Click_Unit;
    rc.unitIndex = 0;
    rc.targetIndex = 2;
    rc.x = 32000;
    rc.y = 32032;
    rc.targetType = 176;
    expect(fill_target_position_if_sentinel(rc, 100, 200), "rc_unit patch");
    expect(!should_filter_sentinel_xy(rc), "patched rc_unit kept");
  }

  // encode_batch counts sentinel_filtered separately from rejected.
  {
    Cmd cmds[3];
    cmds[0].type = UCT::Attack_Move;
    cmds[0].unitIndex = 1;
    cmds[0].x = 32000;
    cmds[0].y = 32032;
    cmds[1].type = UCT::Train;
    cmds[1].unitIndex = 2;
    cmds[1].extra = UT::Terran_Marine;
    cmds[1].unitType = 111;
    cmds[1].x = 32000;
    cmds[1].y = 32032;
    cmds[2].type = UCT::Move;
    cmds[2].unitIndex = 3;
    cmds[2].x = 10;
    cmds[2].y = 20;
    std::vector<uint8_t> out;
    auto r = encode_batch(cmds, 3, out);
    expect(r.sentinel_filtered == 1 && r.encoded == 2 && r.rejected == 0,
        "batch sentinel_filtered vs train+move");
  }

  // Bunker Unload_All encodes without xy — do not filter on Position.None.
  {
    Cmd c;
    c.type = UCT::Unload_All;
    c.unitIndex = 0;
    c.unitType = UT::Terran_Bunker;
    c.x = 32000;
    c.y = 32032;
    expect(!should_filter_sentinel_xy(c), "bunker unload_all not filtered");
  }

  // Batch: three Moves to the same tile → one Select(3)+0x14 (not 3×Select(1)).
  {
    Cmd cmds[3];
    for (int i = 0; i < 3; ++i) {
      cmds[i].type = UCT::Move;
      cmds[i].unitIndex = 10 + i;
      cmds[i].x = 100;
      cmds[i].y = 200;
    }
    std::vector<uint8_t> out;
    auto r = encode_batch(cmds, 3, out);
    expect(r.encoded == 3 && r.select_groups == 1 && r.deduped == 0, "batch 3 moves counts");
    expect(out.size() >= 2 && out[0] == 0x09 && out[1] == 3, "batch select count 3");
    expect(out[2] == 11 && out[3] == 0 && out[4] == 12 && out[5] == 0 && out[6] == 13 && out[7] == 0,
        "batch select unit ids");
    expect(out[8] == 0x14, "batch shared 0x14 action");
    // No second select in stream.
    int selects = 0;
    for (size_t i = 0; i < out.size();) {
      if (out[i] == 0x09) {
        ++selects;
        if (i + 1 >= out.size()) break;
        i += 2 + static_cast<size_t>(out[i + 1]) * 2;
      } else {
        ++i;
      }
    }
    expect(selects == 1, "batch only one select packet");
  }

  // Batch cap: 13 identical Attack_Moves → Select(12)+action then Select(1)+action.
  {
    Cmd cmds[13];
    for (int i = 0; i < 13; ++i) {
      cmds[i].type = UCT::Attack_Move;
      cmds[i].unitIndex = i;
      cmds[i].x = 50;
      cmds[i].y = 60;
    }
    std::vector<uint8_t> out;
    auto r = encode_batch(cmds, 13, out);
    expect(r.encoded == 13 && r.select_groups == 2, "batch 13 → 2 select groups");
    expect(out[0] == 0x09 && out[1] == 12, "first select 12");
  }

  // Mixed Right_Click_Unit same target → batch; Train stays solo.
  {
    Cmd cmds[4];
    for (int i = 0; i < 3; ++i) {
      cmds[i].type = UCT::Right_Click_Unit;
      cmds[i].unitIndex = i;
      cmds[i].targetIndex = 20;
      cmds[i].x = 1500;
      cmds[i].y = 1600;
      cmds[i].targetType = 176;
    }
    cmds[3].type = UCT::Train;
    cmds[3].unitIndex = 99;
    cmds[3].extra = UT::Protoss_Probe;
    cmds[3].unitType = 160;
    std::vector<uint8_t> out;
    auto r = encode_batch(cmds, 4, out);
    expect(r.encoded == 4 && r.select_groups == 2, "rc batch + train solo groups");
    expect(out[0] == 0x09 && out[1] == 3, "rc select 3 first");
  }

  // Different destinations must not merge.
  {
    Cmd cmds[2];
    cmds[0].type = UCT::Move;
    cmds[0].unitIndex = 1;
    cmds[0].x = 10;
    cmds[0].y = 10;
    cmds[1].type = UCT::Move;
    cmds[1].unitIndex = 2;
    cmds[1].x = 20;
    cmds[1].y = 20;
    std::vector<uint8_t> out;
    auto r = encode_batch(cmds, 2, out);
    expect(r.encoded == 2 && r.select_groups == 2, "different move tiles not batched");
  }

  // Dedup: identical Move for same unit within window is dropped.
  {
    CommandDeduper dedup;
    dedup.window_frames = 12;
    dedup.combat_window_frames = 12;  // Move uses combat dedup window
    dedup.hot_rate_limit_frames = 0;  // isolate dedup window behavior
    dedup.combat_hot_rate_limit_frames = 0;  // combat UCTs use separate hot knob
    Cmd c;
    c.type = UCT::Move;
    c.unitIndex = 5;
    c.x = 100;
    c.y = 200;
    std::vector<uint8_t> out1, out2, out3;
    auto r1 = encode_batch(&c, 1, out1, &dedup, 100);
    auto r2 = encode_batch(&c, 1, out2, &dedup, 105);
    auto r3 = encode_batch(&c, 1, out3, &dedup, 112);  // dt=12 → allow
    expect(r1.encoded == 1 && r1.deduped == 0 && !out1.empty(), "dedup first submit");
    expect(r2.encoded == 0 && r2.deduped == 1 && out2.empty(), "dedup within window");
    expect(r3.encoded == 1 && r3.deduped == 0 && !out3.empty(), "dedup after window");
  }

  // Dedup: retarget across the 32px grid always passes (sub-tile = same intent).
  {
    CommandDeduper dedup;
    dedup.hot_rate_limit_frames = 0;  // isolate fingerprint retarget
    dedup.combat_hot_rate_limit_frames = 0;  // combat UCTs use separate hot knob
    Cmd a, b;
    a.type = UCT::Move;
    a.unitIndex = 1;
    a.x = 1;
    a.y = 1;
    b = a;
    b.x = 64;  // next 32px tile — must not be treated as identical intent
    b.y = 1;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&a, 1, out, &dedup, 10);
    auto r2 = encode_batch(&b, 1, out, &dedup, 11);
    expect(r1.encoded == 1 && r2.encoded == 1 && r2.deduped == 0, "dedup allows retarget");
  }

  // Dedup reset clears memory.
  {
    CommandDeduper dedup;
    dedup.hot_rate_limit_frames = 0;
    dedup.combat_hot_rate_limit_frames = 0;  // combat UCTs use separate hot knob
    Cmd c;
    c.type = UCT::Attack_Unit;
    c.unitIndex = 0;
    c.targetIndex = 7;
    c.x = 10;
    c.y = 20;
    std::vector<uint8_t> out;
    encode_batch(&c, 1, out, &dedup, 1);
    out.clear();
    auto mid = encode_batch(&c, 1, out, &dedup, 2);
    expect(mid.deduped == 1, "dedup before reset");
    dedup.reset();
    out.clear();
    auto after = encode_batch(&c, 1, out, &dedup, 3);
    expect(after.encoded == 1 && after.deduped == 0, "dedup after reset");
  }

  // Same-frame duplicate unit+action in one ingress → second dropped.
  {
    CommandDeduper dedup;
    dedup.hot_rate_limit_frames = 0;
    dedup.combat_hot_rate_limit_frames = 0;  // combat UCTs use separate hot knob
    Cmd cmds[2];
    cmds[0].type = UCT::Right_Click_Position;
    cmds[0].unitIndex = 3;
    cmds[0].x = 9;
    cmds[0].y = 9;
    cmds[1] = cmds[0];
    std::vector<uint8_t> out;
    auto r1 = encode_batch(cmds, 2, out, &dedup, 50);
    expect(r1.encoded == 1 && r1.deduped == 1 && r1.select_groups == 1,
        "same-frame duplicate unit deduped");
    out.clear();
    auto r2 = encode_batch(&cmds[0], 1, out, &dedup, 50);
    expect(r2.deduped == 1 && r2.encoded == 0, "same-frame cross-call dedup");
  }

  // Two distinct units, same Right_Click → Select(2) when deduper set.
  {
    CommandDeduper dedup;
    dedup.hot_rate_limit_frames = 0;
    dedup.combat_hot_rate_limit_frames = 0;  // combat UCTs use separate hot knob
    Cmd cmds[2];
    cmds[0].type = UCT::Right_Click_Position;
    cmds[0].unitIndex = 3;
    cmds[0].x = 9;
    cmds[0].y = 9;
    cmds[1] = cmds[0];
    cmds[1].unitIndex = 4;
    std::vector<uint8_t> out;
    auto r = encode_batch(cmds, 2, out, &dedup, 60);
    expect(r.encoded == 2 && r.deduped == 0 && r.select_groups == 1 && out[1] == 2,
        "two units same RC batched with deduper");
  }

  // Attack_Unit on Terran_Refinery → 0x14 RightClick with target type 110
  // (not 0x15+Attack1). Live endgame: armies circled Refinery without killing.
  {
    expect(is_refinery_type(UT::Terran_Refinery), "refinery type 110");
    expect(is_refinery_type(UT::Zerg_Extractor), "extractor type 149");
    expect(is_refinery_type(UT::Protoss_Assimilator), "assimilator type 157");
    expect(!is_refinery_type(111), "barracks not refinery");

    Cmd c;
    c.type = UCT::Attack_Unit;
    c.unitIndex = 2;
    c.targetIndex = 9;
    c.x = 1200;
    c.y = 1400;
    c.unitType = UT::Terran_Marine;
    c.targetType = UT::Terran_Refinery;
    auto b = encode_legacy(c);
    expect(b.size() == 4 + 10, "refinery attack → select+0x14 size");
    expect(b[4] == 0x14, "refinery attack encodes RightClick not Attack1");
    expect(b[5] == static_cast<uint8_t>(1200 & 0xff) && b[6] == static_cast<uint8_t>(1200 >> 8),
        "refinery attack x");
    expect(b[9] == 10 && b[10] == 0, "refinery attack target id+1");
    expect(b[11] == static_cast<uint8_t>(UT::Terran_Refinery) && b[12] == 0,
        "refinery attack target type 110");
  }

  // Non-refinery Attack_Unit still uses 0x15+Attack1.
  {
    Cmd c;
    c.type = UCT::Attack_Unit;
    c.unitIndex = 1;
    c.targetIndex = 4;
    c.x = 10;
    c.y = 20;
    c.unitType = UT::Terran_Marine;
    c.targetType = 111;  // Barracks
    auto b = encode_legacy(c);
    expect(b[4] == 0x15 && b[4 + 9] == static_cast<uint8_t>(Ord::Attack1),
        "barracks attack stays Attack1");
  }

  // Extractor / Assimilator same RightClick path.
  {
    Cmd z;
    z.type = UCT::Attack_Unit;
    z.unitIndex = 0;
    z.targetIndex = 3;
    z.x = 1;
    z.y = 2;
    z.targetType = UT::Zerg_Extractor;
    auto zb = encode_legacy(z);
    expect(zb[4] == 0x14 && zb[11] == static_cast<uint8_t>(UT::Zerg_Extractor),
        "extractor attack RightClick");

    Cmd p;
    p.type = UCT::Attack_Unit;
    p.unitIndex = 0;
    p.targetIndex = 3;
    p.x = 1;
    p.y = 2;
    p.targetType = UT::Protoss_Assimilator;
    auto pb = encode_legacy(p);
    expect(pb[4] == 0x14 && pb[11] == static_cast<uint8_t>(UT::Protoss_Assimilator),
        "assimilator attack RightClick");
  }

  // Unit-targeted: live-patched xy that moves every frame must still dedupe
  // (fingerprint zeros xy; target id remains authoritative).
  {
    CommandDeduper dedup;
    dedup.hot_rate_limit_frames = 0;
    dedup.combat_hot_rate_limit_frames = 0;  // combat UCTs use separate hot knob
    Cmd a, b;
    a.type = UCT::Attack_Unit;
    a.unitIndex = 2;
    a.targetIndex = 40;
    a.x = 100;
    a.y = 200;
    b = a;
    b.x = 108;  // target walked 8px
    b.y = 204;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&a, 1, out, &dedup, 200);
    out.clear();
    auto r2 = encode_batch(&b, 1, out, &dedup, 205);
    expect(r1.encoded == 1 && r1.deduped == 0, "attack_unit first submit");
    expect(r2.encoded == 0 && r2.deduped == 1, "attack_unit xy jitter deduped");
    // Retarget to a different unit must pass (rate-limit disabled here).
    Cmd c = a;
    c.targetIndex = 41;
    c.x = 100;
    c.y = 200;
    out.clear();
    auto r3 = encode_batch(&c, 1, out, &dedup, 206);
    expect(r3.encoded == 1 && r3.deduped == 0, "attack_unit retarget allowed");
  }

  // Right_Click_Unit / Gather-style: mineral pos patch jitter still dedupes.
  {
    CommandDeduper dedup;
    dedup.hot_rate_limit_frames = 0;
    dedup.combat_hot_rate_limit_frames = 0;  // combat UCTs use separate hot knob
    Cmd a, b;
    a.type = UCT::Right_Click_Unit;
    a.unitIndex = 0;
    a.targetIndex = 50;
    a.targetType = 176;
    a.x = 1500;
    a.y = 1600;
    b = a;
    b.x = 1501;
    b.y = 1599;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&a, 1, out, &dedup, 10);
    out.clear();
    auto r2 = encode_batch(&b, 1, out, &dedup, 15);
    expect(r1.encoded == 1 && r2.deduped == 1, "rc_unit xy jitter deduped");
  }

  // Ground Move: sub-tile micro within 32px grid dedupes; cross-tile retarget passes.
  {
    CommandDeduper dedup;
    dedup.hot_rate_limit_frames = 0;
    dedup.combat_hot_rate_limit_frames = 0;  // combat UCTs use separate hot knob
    Cmd a, near, far;
    a.type = UCT::Move;
    a.unitIndex = 7;
    a.x = 64;
    a.y = 96;
    near = a;
    near.x = 64 + 16;  // same 32px tile
    near.y = 96 + 8;
    far = a;
    far.x = 64 + 32;  // next tile
    far.y = 96;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&a, 1, out, &dedup, 1);
    out.clear();
    auto r2 = encode_batch(&near, 1, out, &dedup, 2);
    out.clear();
    auto r3 = encode_batch(&far, 1, out, &dedup, 3);
    expect(r1.encoded == 1 && r2.deduped == 1, "move sub-tile jitter deduped");
    expect(r3.encoded == 1 && r3.deduped == 0, "move cross-tile retarget allowed");
    // Exact submitted packet for first Move keeps unquantized coords.
    expect(out.size() >= 10 && out[out.size() - 10] == 0x14, "move action is 0x14");
    // r3 wrote far's exact x=96 into the stream (last action).
    const size_t ax = out.size() - 9;
    expect(out[ax] == 96 && out[ax + 1] == 0, "submitted move keeps exact x");
  }

  // Refinery Attack_Unit (RightClick path) still dedupes under xy jitter.
  {
    CommandDeduper dedup;
    dedup.hot_rate_limit_frames = 0;
    dedup.combat_hot_rate_limit_frames = 0;  // combat UCTs use separate hot knob
    Cmd a, b;
    a.type = UCT::Attack_Unit;
    a.unitIndex = 2;
    a.targetIndex = 9;
    a.x = 1200;
    a.y = 1400;
    a.unitType = UT::Terran_Marine;
    a.targetType = UT::Terran_Refinery;
    b = a;
    b.x = 1208;
    b.y = 1404;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&a, 1, out, &dedup, 300);
    out.clear();
    auto r2 = encode_batch(&b, 1, out, &dedup, 305);
    expect(r1.encoded == 1 && r1.deduped == 0, "refinery attack first submit");
    expect(r2.encoded == 0 && r2.deduped == 1, "refinery attack xy jitter deduped");
  }

  // Combat hot rate-limit: cross-tile Move thrash within combat_hot=2 is dropped;
  // type change Move→Attack_Unit passes; Train is never rate-limited.
  {
    CommandDeduper dedup;
    dedup.window_frames = 48;
    dedup.hot_rate_limit_frames = 24;
    dedup.combat_hot_rate_limit_frames = 2;
    Cmd move;
    move.type = UCT::Move;
    move.unitIndex = 9;
    move.x = 0;
    move.y = 0;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&move, 1, out, &dedup, 1000);
    expect(r1.encoded == 1 && r1.rate_limited == 0, "combat rate-limit first move");
    Cmd move2 = move;
    move2.x = 64;  // different fingerprint tile
    out.clear();
    auto r2 = encode_batch(&move2, 1, out, &dedup, 1001);
    expect(r2.encoded == 0 && r2.rate_limited == 1 && r2.deduped == 0,
        "combat rate-limit blocks same-type retarget inside window");
    out.clear();
    auto r3 = encode_batch(&move2, 1, out, &dedup, 1002);
    expect(r3.encoded == 1 && r3.rate_limited == 0, "combat rate-limit allows after 2f");

    Cmd attack;
    attack.type = UCT::Attack_Unit;
    attack.unitIndex = 9;
    attack.targetIndex = 55;
    attack.x = 10;
    attack.y = 10;
    out.clear();
    auto ra = encode_batch(&attack, 1, out, &dedup, 1003);  // type change, dt=1
    expect(ra.encoded == 1 && ra.rate_limited == 0,
        "Move→Attack_Unit type change bypasses combat hot");

    Cmd train;
    train.type = UCT::Train;
    train.unitIndex = 9;  // same unit index as the Move unit (e.g. building id space)
    train.extra = UT::Protoss_Probe;
    train.unitType = 160;
    out.clear();
    // Immediately after a hot submit on another logical unit id is fine; use a
    // fresh unit and fire Train twice in one frame gap to prove exemption.
    train.unitIndex = 20;
    auto t1 = encode_batch(&train, 1, out, &dedup, 2000);
    out.clear();
    auto t2 = encode_batch(&train, 1, out, &dedup, 2001);
    // Identical Train may dedupe by fingerprint, but must NOT rate_limit.
    expect(t1.encoded == 1 && t1.rate_limited == 0, "train first not rate-limited");
    expect(t2.rate_limited == 0, "train never rate-limited");
    expect(t2.deduped == 1 || t2.encoded == 1, "train second is dedup or encode");
  }

  // Build tile change bypasses short hot; Upgrade stays fully exempt.
  {
    CommandDeduper dedup;
    Cmd build;
    build.type = UCT::Build;
    build.unitIndex = 2;
    build.x = 40;
    build.y = 50;
    build.extra = 156;
    build.selfRace = 2;
    Cmd build2 = build;
    build2.x = 80;  // different 32px dedup tile → new fingerprint + hot bypass
    std::vector<uint8_t> out;
    auto b1 = encode_batch(&build, 1, out, &dedup, 10);
    out.clear();
    auto b2 = encode_batch(&build2, 1, out, &dedup, 11);
    expect(b1.encoded == 1 && b2.encoded == 1 && b2.rate_limited == 0 && b2.deduped == 0,
        "build retarget not rate-limited");

    Cmd up;
    up.type = UCT::Upgrade;
    up.unitIndex = 3;
    up.extra = 1;
    out.clear();
    auto u1 = encode_batch(&up, 1, out, &dedup, 20);
    out.clear();
    Cmd up2 = up;
    up2.extra = 2;
    auto u2 = encode_batch(&up2, 1, out, &dedup, 21);
    expect(u1.encoded == 1 && u2.encoded == 1 && u2.rate_limited == 0,
        "upgrade not rate-limited");
  }

  // Defaults match rc6 macro knobs + combat micro short windows.
  {
    expect(kDefaultDedupFrames == 48, "default dedup window 48");
    expect(kDefaultHotRateLimitFrames == 24, "default hot rate-limit 24");
    expect(kDefaultCombatDedupFrames == 6, "default combat dedup 6");
    expect(kDefaultCombatHotRateLimitFrames == 2, "default combat hot 2");
    expect(is_rate_limited_uct(UCT::Move) && is_rate_limited_uct(UCT::Attack_Unit),
        "move/attack are hot");
    expect(is_combat_micro_uct(UCT::Move) && is_combat_micro_uct(UCT::Attack_Unit)
            && is_combat_micro_uct(UCT::Stop),
        "move/attack/stop are combat micro");
    expect(is_rate_limited_uct(UCT::Set_Rally_Position) && is_rate_limited_uct(UCT::Right_Click_Unit),
        "rally/rc_unit are hot");
    expect(is_combat_micro_uct(UCT::Gather) && is_combat_micro_uct(UCT::Return_Cargo)
            && is_combat_micro_uct(UCT::Build) && is_combat_micro_uct(UCT::Build_Addon),
        "gather/return_cargo/build use short combat windows");
    expect(!is_combat_micro_uct(UCT::Set_Rally_Position) && !is_combat_micro_uct(UCT::Follow),
        "rally/follow stay macro");
    expect(!is_rate_limited_uct(UCT::Train) && !is_rate_limited_uct(UCT::Build)
            && !is_rate_limited_uct(UCT::Upgrade) && !is_rate_limited_uct(UCT::Research),
        "Train/Build/Upgrade/Research not on macro hot=24 path");
  }

  // ---- BWAPI 4.4 encode audit: one packet shape check per UnitCommandType ----
  auto action_at = [](const std::vector<uint8_t>& b) -> uint8_t {
    return b.size() > 4 ? b[4] : 0;
  };
  auto order_at = [](const std::vector<uint8_t>& b) -> uint8_t {
    // 0x15 targeted order: select(4) + [0x15][x:2][y:2][tid:2][ttype:2][order][q]
    return b.size() >= 4 + 11 ? b[4 + 9] : 0;
  };

  // Patrol / Hold / Follow / Return_Cargo / Repair
  {
    Cmd patrol{UCT::Patrol, 0, -1, 10, 20};
    auto b = encode_legacy(patrol);
    expect(action_at(b) == 0x15 && order_at(b) == Ord::Patrol, "patrol→0x15 Patrol");

    Cmd follow{UCT::Follow, 0, 3, 10, 20};
    expect(action_at(encode_legacy(follow)) == 0x15
            && order_at(encode_legacy(follow)) == Ord::Follow, "follow→Follow");

    Cmd ret{UCT::Return_Cargo, 1};
    expect(eq(encode_legacy(ret), {0x09, 1, 2, 0, 0x1e, 0}), "return_cargo 0x1e");

    Cmd repair{UCT::Repair, 0, 4, 1, 2};
    expect(order_at(encode_legacy(repair)) == Ord::Repair, "repair→Repair");
  }

  // Burrow / Unburrow / Cloak / Decloak / Siege / Unsiege / Lift / Land
  {
    expect(eq(encode_legacy(Cmd{UCT::Burrow, 0}), {0x09, 1, 1, 0, 0x2c, 0}), "burrow");
    expect(eq(encode_legacy(Cmd{UCT::Unburrow, 0}), {0x09, 1, 1, 0, 0x2d, 0}), "unburrow");
    expect(eq(encode_legacy(Cmd{UCT::Cloak, 0}), {0x09, 1, 1, 0, 0x21, 0}), "cloak");
    expect(eq(encode_legacy(Cmd{UCT::Decloak, 0}), {0x09, 1, 1, 0, 0x22, 0}), "decloak");
    expect(eq(encode_legacy(Cmd{UCT::Siege, 0}), {0x09, 1, 1, 0, 0x26, 0}), "siege");
    expect(eq(encode_legacy(Cmd{UCT::Unsiege, 0}), {0x09, 1, 1, 0, 0x25, 0}), "unsiege");
    auto lift = encode_legacy(Cmd{UCT::Lift, 0});
    expect(lift.size() == 4 + 5 && lift[4] == 0x2f, "lift 0x2f");
    Cmd land{UCT::Land, 0, -1, 8, 9};
    land.unitType = 106;  // Command Center
    auto lb = encode_legacy(land);
    expect(lb[4] == 0x0c && lb[5] == Ord::BuildingLand, "land BuildingLand");
  }

  // Load / Unload / Unload_All / Unload_All_Position
  {
    Cmd bunker_load{UCT::Load, 0, 5, 1, 2};
    bunker_load.unitType = UT::Terran_Bunker;
    expect(order_at(encode_legacy(bunker_load)) == Ord::PickupBunker, "bunker load");
    Cmd drop_load{UCT::Load, 0, 5, 1, 2};
    drop_load.unitType = UT::Terran_Dropship;
    expect(order_at(encode_legacy(drop_load)) == Ord::PickupTransport, "dropship load");

    Cmd unload{UCT::Unload, 0, 7};
    expect(eq(encode_legacy(unload), {0x09, 1, 1, 0, 0x29, 8, 0}), "unload 0x29");

    Cmd bunker_all{UCT::Unload_All, 0};
    bunker_all.unitType = UT::Terran_Bunker;
    expect(eq(encode_legacy(bunker_all), {0x09, 1, 1, 0, 0x28, 0}), "bunker unload_all");

    Cmd drop_all{UCT::Unload_All_Position, 0, -1, 30, 40};
    drop_all.unitType = UT::Terran_Dropship;
    expect(order_at(encode_legacy(drop_all)) == Ord::MoveUnload, "unload_all_pos MoveUnload");
  }

  // Research / Upgrade / Morph / Build_Addon / Rally / Cancels / Halt
  {
    Cmd research{UCT::Research, 0};
    research.extra = Tech::Stim_Packs;
    expect(eq(encode_legacy(research), {0x09, 1, 1, 0, 0x30, 0}), "research 0x30");
    Cmd upgrade{UCT::Upgrade, 0};
    upgrade.extra = 16;  // U_238_Shells
    expect(eq(encode_legacy(upgrade), {0x09, 1, 1, 0, 0x32, 16}), "upgrade 0x32");

    Cmd morph{UCT::Morph, 0};
    morph.extra = UT::Zerg_Zergling;
    morph.unitType = UT::Zerg_Larva;
    expect(encode_legacy(morph)[4] == 0x23, "unit morph 0x23");
    Cmd bmorph{UCT::Morph, 0};
    bmorph.extra = UT::Zerg_Lair;
    bmorph.unitType = UT::Zerg_Hatchery;
    expect(encode_legacy(bmorph)[4] == 0x35, "building morph 0x35");

    Cmd addon{UCT::Build_Addon, 0, -1, 40, 50};
    addon.extra = UT::Terran_Machine_Shop;
    auto ab = encode_legacy(addon);
    expect(ab[4] == 0x0c && ab[5] == Ord::PlaceAddon && ab[10] == UT::Terran_Machine_Shop,
        "build_addon PlaceAddon");

    // Build addon-type via Build UCT also uses PlaceAddon (Physics Lab was missing).
    Cmd build_lab{UCT::Build, 0, -1, 10, 10};
    build_lab.extra = UT::Terran_Physics_Lab;
    build_lab.selfRace = 1;
    expect(encode_legacy(build_lab)[5] == Ord::PlaceAddon, "build Physics Lab → PlaceAddon");
    Cmd build_bay{UCT::Build, 0, -1, 10, 10};
    build_bay.extra = 122;  // Engineering Bay — NOT addon
    build_bay.selfRace = 1;
    expect(encode_legacy(build_bay)[5] == Ord::PlaceBuilding, "build Eng Bay → PlaceBuilding");

    // Nydus exit uses corrected canal id 134.
    Cmd nydus{UCT::Build, 0, -1, 12, 14};
    nydus.unitType = UT::Zerg_Nydus_Canal;
    nydus.extra = UT::Zerg_Nydus_Canal;
    expect(encode_legacy(nydus)[5] == Ord::BuildNydusExit, "nydus exit order");
    expect(UT::Zerg_Nydus_Canal == 134, "nydus id 134");

    Cmd rally_pos{UCT::Set_Rally_Position, 0, -1, 100, 200};
    expect(order_at(encode_legacy(rally_pos)) == Ord::RallyPointTile, "rally tile");
    Cmd rally_unit{UCT::Set_Rally_Unit, 0, 9, 1, 2};
    expect(order_at(encode_legacy(rally_unit)) == Ord::RallyPointUnit, "rally unit");

    expect(eq(encode_legacy(Cmd{UCT::Halt_Construction, 0}), {0x09, 1, 1, 0, 0x1a, 0}),
        "halt_construction");
    expect(eq(encode_legacy(Cmd{UCT::Cancel_Addon, 0}), {0x09, 1, 1, 0, 0x34}), "cancel_addon");
    expect(eq(encode_legacy(Cmd{UCT::Cancel_Research, 0}), {0x09, 1, 1, 0, 0x31}), "cancel_research");
    expect(eq(encode_legacy(Cmd{UCT::Cancel_Upgrade, 0}), {0x09, 1, 1, 0, 0x33}), "cancel_upgrade");
    Cmd cts{UCT::Cancel_Train_Slot, 0};
    cts.extra = 2;
    expect(eq(encode_legacy(cts), {0x09, 1, 1, 0, 0x20, 2, 0}), "cancel_train_slot");
    Cmd cmorph{UCT::Cancel_Morph, 0};
    cmorph.unitType = UT::Zerg_Zergling;
    expect(encode_legacy(cmorph)[4] == 0x19, "cancel unit morph 0x19");
    cmorph.unitType = UT::Zerg_Hatchery;
    expect(encode_legacy(cmorph)[4] == 0x18, "cancel building morph 0x18");
  }

  // Attack_Move Infested Terran uses corrected id 50 → Attack1.
  {
    Cmd c{UCT::Attack_Move, 0, -1, 5, 6};
    c.unitType = UT::Zerg_Infested_Terran;
    expect(UT::Zerg_Infested_Terran == 50, "infested terran id 50");
    expect(order_at(encode_legacy(c)) == Ord::Attack1, "infested attack_move Attack1");
  }

  // Carrier / Reaver Attack_Unit special orders (Carrier id 72 already fixed).
  {
    Cmd car{UCT::Attack_Unit, 0, 3, 1, 2};
    car.unitType = UT::Protoss_Carrier;
    expect(order_at(encode_legacy(car)) == Ord::CarrierAttack, "carrier attack");
    Cmd rev{UCT::Attack_Unit, 0, 3, 1, 2};
    rev.unitType = UT::Protoss_Reaver;
    expect(order_at(encode_legacy(rev)) == Ord::ReaverAttack, "reaver attack");
  }

  // Use_Tech toggles + Archon merge with corrected tech ids 23/28.
  {
    Cmd stim{UCT::Use_Tech, 0};
    stim.extra = Tech::Stim_Packs;
    expect(eq(encode_legacy(stim), {0x09, 1, 1, 0, 0x36}), "use_tech stim");

    expect(Tech::Archon_Warp == 23 && Tech::Dark_Archon_Meld == 28, "archon tech ids");
    Cmd archon{UCT::Use_Tech_Unit, 1, 2};
    archon.extra = Tech::Archon_Warp;
    expect(eq(encode_legacy(archon), {0x09, 2, 2, 0, 3, 0, 0x2a}), "archon warp 0x2a");
    Cmd dark{UCT::Use_Tech_Unit, 1, 2};
    dark.extra = Tech::Dark_Archon_Meld;
    expect(eq(encode_legacy(dark), {0x09, 2, 2, 0, 3, 0, 0x5a}), "dark archon 0x5a");

    // Wrong legacy ids 14/15 must NOT take the merge path.
    Cmd wrong{UCT::Use_Tech_Unit, 1, 2, 10, 20};
    wrong.extra = 14;  // Dark_Swarm — has CastDarkSwarm order, not merge
    auto wb = encode_legacy(wrong);
    expect(!wb.empty() && wb[0] == 0x09 && wb[1] == 1, "tech 14 is not archon select-2");
    expect(order_at(wb) == Ord::CastDarkSwarm, "tech 14 → CastDarkSwarm");
  }

  // Use_Tech_Position / Use_Tech_Unit via tech→order table.
  {
    Cmd mines{UCT::Use_Tech_Position, 0, -1, 50, 60};
    mines.extra = Tech::Spider_Mines;
    expect(order_at(encode_legacy(mines)) == Ord::PlaceMine, "spider mines PlaceMine");

    Cmd storm{UCT::Use_Tech_Position, 0, -1, 50, 60};
    storm.extra = Tech::Psionic_Storm;
    expect(order_at(encode_legacy(storm)) == Ord::CastPsionicStorm, "psi storm");

    Cmd heal{UCT::Use_Tech_Position, 0, -1, 50, 60};
    heal.extra = Tech::Healing;
    expect(order_at(encode_legacy(heal)) == Ord::HealMove, "heal position HealMove");

    Cmd yamato{UCT::Use_Tech_Unit, 0, 4, 10, 20};
    yamato.extra = Tech::Yamato_Gun;
    expect(order_at(encode_legacy(yamato)) == Ord::FireYamatoGun, "yamato unit");

    Cmd lock{UCT::Use_Tech_Unit, 0, 4, 10, 20};
    lock.extra = Tech::Lockdown;
    expect(order_at(encode_legacy(lock)) == Ord::CastLockdown, "lockdown unit");

    Cmd place_cop{UCT::Place_COP, 0, -1, 8, 9};
    place_cop.unitType = UT::Terran_Marine;
    expect(encode_legacy(place_cop)[5] == Ord::CTFCOP2, "place_cop");
  }

  // Cloaking tech ids not swapped.
  {
    expect(Tech::Cloaking_Field == 9 && Tech::Personnel_Cloaking == 10, "cloak tech ids");
    Cmd c{UCT::Use_Tech, 0};
    c.extra = Tech::Cloaking_Field;
    expect(encode_legacy(c)[4] == 0x21, "cloaking_field→cloak opcode");
  }

  // Addon helper regressions.
  {
    expect(is_addon_type(UT::Terran_Physics_Lab), "physics lab addon");
    expect(is_addon_type(UT::Terran_Reactor), "reactor addon");
    expect(!is_addon_type(114) && !is_addon_type(116) && !is_addon_type(122),
        "starport/sci/engbay not addon");
  }

  if (failures) {
    std::printf("%d failures\n", failures);
    return 1;
  }
  std::puts("jbwapi_unit_commands_test PASS");
  return 0;
}
