#pragma once
// Pure gates + frame_done wait selection for rematch reconnect / late-connect
// MatchStart (no Windows / SCR).
// Bridge: should_service_menu_on_tick while OOG/post-match; if
// should_reissue_match_start, reset Snapshot unit history and update(first=true).
// Server: select_frame_done_wait_ms on the MatchStart publish frame.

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

// Post-match / pre-game menu ticks often arrive with is_frame_tick=false (SCR
// stops calling the in-game frame sites). Still run service_menu while
// !connected so accept + menu_frame_done complete before rematch_prepare.
// Once connected, only frame ticks exchange menu frames (avoid flooding).
inline bool should_service_menu_on_tick(bool is_frame_tick, bool connected,
                                       bool out_of_game_or_match_ended) {
  if (!out_of_game_or_match_ended) return false;
  return is_frame_tick || !connected;
}

// frame_done deadline. Extend for first-frame pending or any MatchStart-
// containing frame (incl. late rematch reissue). Independent of pipe wire-size
// autodetection: even if a prior ACK already set pipe_code_detected and burned
// first_frame_done_pending_, MatchStart / onStart still gets first_frame_wait_ms.
// Do NOT extend on client_needs_match_start alone — that would force 30s on
// ordinary / bad-ACK frames until MatchStart is delivered.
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
