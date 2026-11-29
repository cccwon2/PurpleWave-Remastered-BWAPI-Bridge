// Header-only session admission tests (no SCR / no Windows).
#include "session.h"
#include <cstdio>
#include <cstring>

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
void expect_null(const char* reason, const char* name) {
  expect(reason == nullptr, name);
  if (reason) std::printf("  got reason=%s\n", reason);
}
void expect_reason(const char* reason, const char* expected, const char* name) {
  const bool ok = reason && std::strcmp(reason, expected) == 0;
  expect(ok, name);
  if (!ok) std::printf("  got reason=%s expected=%s\n",
      reason ? reason : "(null)", expected);
}

Session base_1v1(uint16_t game_type) {
  Session s;
  s.game_type = game_type;
  s.self = 0;
  s.players[0] = 2;  // local human
  s.players[1] = 2;  // opponent human (LAN)
  s.multiplayer = true;
  return s;
}

Session tvb_2v2() {
  Session s;
  s.game_type = 15;
  s.self = 0;
  s.players[0] = 2;
  s.players[1] = 2;  // ally
  s.players[2] = 2;
  s.players[3] = 2;  // opponents
  s.alliances[0][1] = 1;
  s.alliances[1][0] = 1;
  s.alliances[2][3] = 1;
  s.alliances[3][2] = 1;
  s.multiplayer = true;
  return s;
}
}  // namespace

int main() {
  // One on One (4): admitted like Melee when multiplayer is enabled.
  {
    const auto s = base_1v1(4);
    expect_null(session_rejection(s, true, false, false), "one_on_one_lan_1v1");
    expect(supported_session(s, true), "one_on_one_supported");
    expect(std::strcmp(session_game_type(4), "One on One") == 0, "one_on_one_name");
  }

  // Top vs Bottom (15) 1v1: allowed by default without team=true.
  {
    const auto s = base_1v1(15);
    expect_null(session_rejection(s, true, false, false), "tvb_1v1_default");
    expect(supported_session(s, true, false, false), "tvb_1v1_supported");
    expect(std::strcmp(session_game_type(15), "Top vs Bottom") == 0, "tvb_name");
  }

  // Top vs Bottom 2v2: without team, pinned 1v1 path requires exactly two
  // participants; with team=true, allied multi-side lobbies are admitted.
  {
    const auto s = tvb_2v2();
    expect_reason(session_rejection(s, true, false, false),
        "requires_two_players", "tvb_2v2_rejects_without_team");
    expect_null(session_rejection(s, true, false, true), "tvb_2v2_with_team");
    expect(supported_session(s, true, false, true), "tvb_2v2_supported_with_team");
  }

  // Two participants with a local ally still rejected when team=false.
  {
    Session s = base_1v1(15);
    s.alliances[0][1] = 1;
    s.alliances[1][0] = 1;
    expect_reason(session_rejection(s, true, false, false),
        "local_allies_not_supported", "tvb_1v1_ally_rejected");
    expect_null(session_rejection(s, true, false, true), "tvb_1v1_ally_ok_with_team");
  }

  // multiplayer=true sessions need allow_multiplayer; default path rejects otherwise.
  {
    const auto s = base_1v1(2);
    expect_reason(session_rejection(s, false, false, false),
        "multiplayer_not_enabled", "multiplayer_requires_flag");
    expect_null(session_rejection(s, true, false, false), "multiplayer_enabled_accepts");
  }

  // Melee still admitted; unsupported types still rejected.
  {
    expect_null(session_rejection(base_1v1(2), true), "melee_still_ok");
    expect_reason(session_rejection(base_1v1(10), true),
        "unsupported_game_type", "ums_still_rejected");
  }

  // Offline custom 1v1 One on One / TvB still work without multiplayer.
  {
    Session s = base_1v1(4);
    s.multiplayer = false;
    s.custom_singleplayer = true;
    s.players[1] = 1;  // one computer
    expect_null(session_rejection(s, false, false, false), "offline_one_on_one");

    s.game_type = 15;
    expect_null(session_rejection(s, false, false, false), "offline_tvb_1v1");
  }

  if (failures) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("all session admission tests passed\n");
  return 0;
}
