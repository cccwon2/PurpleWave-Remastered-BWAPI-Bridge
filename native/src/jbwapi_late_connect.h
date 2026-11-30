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
// client. Menu must not burn first_frame_done_pending_ before this frame.
inline bool is_late_connect_match_start_frame(bool client_needs_match_start,
                                              bool frame_has_match_start) {
  return client_needs_match_start && frame_has_match_start;
}

// frame_done deadline. Extend only for first-frame pending or a MatchStart-
// containing frame (incl. late rematch reissue). Do NOT extend on
// client_needs_match_start alone — that would force 30s on ordinary / bad-ACK
// frames until MatchStart is delivered.
inline unsigned select_frame_done_wait_ms(bool first_frame_done_pending,
                                          bool frame_has_match_start,
                                          bool client_needs_match_start,
                                          unsigned client_wait_ms,
                                          unsigned first_frame_wait_ms) {
  const bool late_match_start =
      is_late_connect_match_start_frame(client_needs_match_start, frame_has_match_start);
  if (first_frame_done_pending || frame_has_match_start || late_match_start)
    return first_frame_wait_ms;
  return client_wait_ms;
}

}  // namespace jbwapi_late_connect
