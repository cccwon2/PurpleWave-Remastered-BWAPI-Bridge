#pragma once
// Pure gates + frame_done wait selection for rematch reconnect / late-connect
// MatchStart (no Windows / SCR).
// Bridge: should_service_menu_on_tick while OOG/post-match; if
// should_reissue_match_start (round 2), reset Snapshot unit history and
// update(first=true). Server: select_frame_done_wait_ms on the MatchStart
// publish frame.
//
// In-game late connect at frame>0 is two rounds:
//   Round 1 (!pipe_code_detected): handshake-only publish — do NOT put
//     MatchStart on the frame. Client::connect() consumes this ACK; keep
//     client_needs_match_start so onStart is not burned at 3s.
//   Round 2 (pipe_code_detected && needs): MatchStart + unit reissue with
//     first_frame_wait_ms, then clear needs on ACK.

namespace jbwapi_late_connect {

// Round 1: mid-match late connect whose pipe wire size is not locked yet.
// Bridge must publish a normal frame (no MatchStart reissue).
inline bool is_late_connect_handshake_round(bool client_needs_match_start,
                                            bool pipe_code_detected,
                                            int last_frame) {
  return client_needs_match_start && !pipe_code_detected && last_frame >= 0;
}

// Round 2: mid-match late connect ready for MatchStart reissue. Requires the
// handshake ACK (pipe_code_detected) so Client::connect() does not consume
// MatchStart. Menu-early connect keeps last_frame < 0 → natural first=true.
inline bool should_reissue_match_start(bool client_needs_match_start,
                                       bool pipe_code_detected,
                                       int last_frame) {
  return client_needs_match_start && pipe_code_detected && last_frame >= 0;
}

// Alias used by Server / bridge callers.
inline bool ready_for_late_match_start(bool client_needs_match_start,
                                       bool pipe_code_detected,
                                       int last_frame) {
  return should_reissue_match_start(client_needs_match_start, pipe_code_detected,
                                    last_frame);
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
// containing frame (incl. late rematch reissue round 2). Independent of pipe
// wire-size autodetection: even if round-1 handshake already set
// pipe_code_detected and burned first_frame_done_pending_, MatchStart /
// onStart still gets first_frame_wait_ms via frame_has_match_start.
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
