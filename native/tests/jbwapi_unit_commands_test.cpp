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

  // Unsupported Use_Tech_Position (non-Healing) must reject, not fake
  {
    Cmd c;
    c.type = UCT::Use_Tech_Position;
    c.unitIndex = 0;
    c.extra = 2;  // not Healing
    c.x = 1;
    c.y = 1;
    expect(encode_legacy(c).empty(), "reject unknown Use_Tech_Position");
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

  if (failures) {
    std::printf("%d failures\n", failures);
    return 1;
  }
  std::puts("jbwapi_unit_commands_test PASS");
  return 0;
}
