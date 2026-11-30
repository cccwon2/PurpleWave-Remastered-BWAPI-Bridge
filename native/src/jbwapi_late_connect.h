#pragma once
// Pure gate + frame_done wait selection for rematch late-connect MatchStart
// (no Windows / SCR). Bridge: if should_reissue_match_start, reset Snapshot
// unit history and call update(first=true). Server: select_frame_done_wait_ms
// on the MatchStart publish frame.

namespace jbwapi_late_connect {

// Mid-match late connect: client has not received MatchStart and the match
// already advanced (last_frame >= 0). Menu-early connect keeps last_frame < 0
// so the natural first=true path is used unchanged.
inline bool should_reissue_match_start(bool client_needs_match_start, int last_frame) {
  return client_needs_match_start && last_frame >= 0;
}

// True for the in-game frame that (re)issues MatchStart to a late-connected
// client after menu may already have cleared first_frame_done_pending_.
inline bool is_late_connect_match_start_frame(bool client_needs_match_start,
                                              bool frame_has_match_start) {
  return client_needs_match_start && frame_has_match_start;
}

// frame_done deadline. MatchStart (incl. late rematch reissue at frame>0),
// client_needs_match_start until that ACK, and the first ACK after connect use
// first_frame_wait_ms so BWEM onStart can finish; later frames keep client_wait_ms.
inline unsigned select_frame_done_wait_ms(bool first_frame_done_pending,
                                          bool frame_has_match_start,
                                          bool client_needs_match_start,
                                          unsigned client_wait_ms,
                                          unsigned first_frame_wait_ms) {
  if (first_frame_done_pending || frame_has_match_start || client_needs_match_start)
    return first_frame_wait_ms;
  return client_wait_ms;
}

}  // namespace jbwapi_late_connect
