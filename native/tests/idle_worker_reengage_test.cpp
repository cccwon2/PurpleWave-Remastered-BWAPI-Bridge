// Idle worker Gather / Return_Cargo / Right_Click retries must encode even
// inside the 48-frame macro (and 6-frame combat) dedup window. After
// CreateProtossBuilding / ResetCollision, SC:R may ignore the first packet;
// while the unit stays idle the bridge must resend, not drop as deduped=1.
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

  expect(is_idle_worker_reengage_uct(UCT::Gather)
             && is_idle_worker_reengage_uct(UCT::Return_Cargo)
             && is_idle_worker_reengage_uct(UCT::Right_Click_Unit)
             && is_idle_worker_reengage_uct(UCT::Right_Click_Position),
         "idle reengage UCT set");
  expect(!is_idle_worker_reengage_uct(UCT::Move) && !is_idle_worker_reengage_uct(UCT::Attack_Unit)
             && !is_idle_worker_reengage_uct(UCT::Build),
         "Move/Attack/Build not idle-reengage UCTs");
  expect(Ord::Stop == 1 && Ord::Guard == 2 && Ord::PlayerGuard == 3,
         "Stop/Guard/PlayerGuard order ids");

  constexpr int kProbe = 11;
  constexpr int kMineral = 200;

  Cmd gather;
  gather.type = UCT::Gather;
  gather.unitIndex = kProbe;
  gather.targetIndex = kMineral;
  gather.x = 320;
  gather.y = 240;
  gather.unitType = UT::Protoss_Probe;
  gather.targetType = 176;

  Cmd ret;
  ret.type = UCT::Return_Cargo;
  ret.unitIndex = kProbe;
  ret.unitType = UT::Protoss_Probe;

  Cmd rc_unit;
  rc_unit.type = UCT::Right_Click_Unit;
  rc_unit.unitIndex = kProbe;
  rc_unit.targetIndex = kMineral;
  rc_unit.x = 320;
  rc_unit.y = 240;
  rc_unit.unitType = UT::Protoss_Probe;
  rc_unit.targetType = 176;

  Cmd rc_pos;
  rc_pos.type = UCT::Right_Click_Position;
  rc_pos.unitIndex = kProbe;
  rc_pos.x = 400;
  rc_pos.y = 300;
  rc_pos.unitType = UT::Protoss_Probe;

  // ---- Busy worker: identical Gather still deduped under macro 48f ----
  {
    CommandDeduper dedup;
    dedup.window_frames = 48;
    dedup.combat_window_frames = 48;  // force long window; isolate idle bypass
    dedup.hot_rate_limit_frames = 0;
    dedup.combat_hot_rate_limit_frames = 0;
    Cmd busy = gather;
    busy.unitIdle = false;
    busy.unitOrder = Ord::Harvest1;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&busy, 1, out, &dedup, 1000);
    out.clear();
    auto r2 = encode_batch(&busy, 1, out, &dedup, 1005);  // dt=5 << 48
    expect(r1.encoded == 1 && r2.encoded == 0 && r2.deduped == 1,
           "busy Gather identical intent still deduped");
  }

  // ---- Idle (isIdle=true): Gather retry encodes despite 48f dedup ----
  {
    CommandDeduper dedup;
    dedup.window_frames = 48;
    dedup.combat_window_frames = 48;
    dedup.hot_rate_limit_frames = 24;
    dedup.combat_hot_rate_limit_frames = 24;
    Cmd idle = gather;
    idle.unitIdle = true;
    idle.unitOrder = Ord::PlayerGuard;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&idle, 1, out, &dedup, 2000);
    expect(r1.encoded == 1 && r1.deduped == 0 && r1.rate_limited == 0 && !out.empty(),
           "idle Gather first submit");
    out.clear();
    auto r2 = encode_batch(&idle, 1, out, &dedup, 2001);  // next frame
    expect(r2.encoded == 1 && r2.deduped == 0 && r2.rate_limited == 0 && !out.empty(),
           "idle Gather +1f retry encodes (bypass 48f dedup)");
    out.clear();
    auto r3 = encode_batch(&idle, 1, out, &dedup, 2010);  // still inside 48f
    expect(r3.encoded == 1 && r3.deduped == 0 && r3.rate_limited == 0 && !out.empty(),
           "idle Gather +10f retry still encodes");
  }

  // ---- Idle via order only (isIdle unset): PlayerGuard / Stop / Guard ----
  {
    for (int order : {Ord::PlayerGuard, Ord::Stop, Ord::Guard}) {
      CommandDeduper dedup;
      dedup.window_frames = 48;
      dedup.combat_window_frames = 48;
      dedup.hot_rate_limit_frames = 24;
      dedup.combat_hot_rate_limit_frames = 24;
      Cmd idle = gather;
      idle.unitIdle = false;
      idle.unitOrder = order;
      expect(unit_appears_idle(idle) && should_bypass_filters_for_idle_reengage(idle),
             "order-only idle appears idle for reengage");
      std::vector<uint8_t> out;
      encode_batch(&idle, 1, out, &dedup, 3000);
      out.clear();
      auto r = encode_batch(&idle, 1, out, &dedup, 3002);
      char name[96];
      std::snprintf(name, sizeof(name), "order=%d Gather retry encodes", order);
      expect(r.encoded == 1 && r.deduped == 0 && r.rate_limited == 0, name);
    }
  }

  // ---- Idle Return_Cargo retry ----
  {
    CommandDeduper dedup;
    dedup.window_frames = 48;
    dedup.combat_window_frames = 48;
    dedup.hot_rate_limit_frames = 24;
    dedup.combat_hot_rate_limit_frames = 24;
    Cmd idle = ret;
    idle.unitIdle = true;
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&idle, 1, out, &dedup, 4000);
    out.clear();
    auto r2 = encode_batch(&idle, 1, out, &dedup, 4001);
    expect(r1.encoded == 1 && r2.encoded == 1 && r2.deduped == 0 && r2.rate_limited == 0,
           "idle Return_Cargo +1f retry encodes");
  }

  // ---- Idle Right_Click_Unit / Right_Click_Position ----
  {
    CommandDeduper dedup;
    dedup.window_frames = 48;
    dedup.combat_window_frames = 48;
    dedup.hot_rate_limit_frames = 24;
    dedup.combat_hot_rate_limit_frames = 24;
    Cmd idle = rc_unit;
    idle.unitIdle = true;
    std::vector<uint8_t> out;
    encode_batch(&idle, 1, out, &dedup, 5000);
    out.clear();
    auto r = encode_batch(&idle, 1, out, &dedup, 5003);
    expect(r.encoded == 1 && r.deduped == 0 && r.rate_limited == 0,
           "idle Right_Click_Unit retry encodes");

    CommandDeduper dedup2;
    dedup2.window_frames = 48;
    dedup2.combat_window_frames = 48;
    dedup2.hot_rate_limit_frames = 24;
    dedup2.combat_hot_rate_limit_frames = 24;
    Cmd idle_pos = rc_pos;
    idle_pos.unitIdle = true;
    out.clear();
    encode_batch(&idle_pos, 1, out, &dedup2, 5100);
    out.clear();
    auto rp = encode_batch(&idle_pos, 1, out, &dedup2, 5101);
    expect(rp.encoded == 1 && rp.deduped == 0 && rp.rate_limited == 0,
           "idle Right_Click_Position retry encodes");
  }

  // ---- Defaults (no idle flags): Gather still subject to combat dedup ----
  {
    CommandDeduper dedup;  // defaults combat 6/2
    Cmd plain = gather;    // unitIdle=false, unitOrder=-1
    expect(!should_bypass_filters_for_idle_reengage(plain),
           "default Cmd does not bypass");
    std::vector<uint8_t> out;
    auto r1 = encode_batch(&plain, 1, out, &dedup, 6000);
    out.clear();
    auto r2 = encode_batch(&plain, 1, out, &dedup, 6001);
    expect(r1.encoded == 1 && r2.encoded == 0 && (r2.deduped == 1 || r2.rate_limited == 1),
           "non-idle default Gather still filtered within short window");
  }

  if (failures) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("all idle-worker reengage tests passed\n");
  return 0;
}
