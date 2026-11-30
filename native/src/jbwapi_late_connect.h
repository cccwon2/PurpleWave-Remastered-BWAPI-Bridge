#pragma once
// Pure gate for rematch late-connect MatchStart reissue (no Windows / SCR).
// Bridge: if true, reset Snapshot unit history and call update(first=true).

namespace jbwapi_late_connect {

// Mid-match late connect: client has not received MatchStart and the match
// already advanced (last_frame >= 0). Menu-early connect keeps last_frame < 0
// so the natural first=true path is used unchanged.
inline bool should_reissue_match_start(bool client_needs_match_start, int last_frame) {
  return client_needs_match_start && last_frame >= 0;
}

}  // namespace jbwapi_late_connect
