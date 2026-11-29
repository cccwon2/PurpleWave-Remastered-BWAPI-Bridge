#pragma once
// Pure BWAPI 4.4 event emit ordering helpers (GameUnits.cpp + GameUpdate.cpp).
// No SCR — Snapshot::update drives these after Remaster reads.
#include <BWAPI/EventType.h>
#include <cstdint>
#include <functional>
#include <vector>

namespace snapshot_events {

using Emit = std::function<void(BWAPI::EventType::Enum type, int v1, int v2)>;

struct UnitFrameState {
  int id = -1;
  bool alive = false;       // in SCR alive lists this frame (even if fog)
  bool accessible = false;  // canAccess this frame
  bool visible = false;     // isVisible this frame
  bool completed = false;
  int type = -1;
  int player = -1;
};

struct UnitHistory {
  bool was_alive = false;
  bool was_accessible = false;
  bool was_visible = false;
  bool was_completed = false;
  int last_type = -1;
  int last_player = -1;
  bool nuke_detected = false;
};

// BWAPI computePrimaryUnitSets order for one accessible unit:
// Create → Complete → Discover → Show/Hide.
// UnitCreate only when first alive+accessible together; enemies born in fog
// set was_alive while inaccessible and never get Create on later Discover.
inline void emit_accessible_primary(const UnitFrameState& u, UnitHistory& h, const Emit& emit) {
  if (!h.was_alive) emit(BWAPI::EventType::UnitCreate, u.id, 0);
  if (!h.was_completed && u.completed) {
    emit(BWAPI::EventType::UnitComplete, u.id, 0);
    h.was_completed = true;
  }
  if (!h.was_accessible) emit(BWAPI::EventType::UnitDiscover, u.id, 0);
  if (u.visible && !h.was_visible) emit(BWAPI::EventType::UnitShow, u.id, 0);
  if (!u.visible && h.was_visible) emit(BWAPI::EventType::UnitHide, u.id, 0);
}

// BWAPI computeSecondaryUnitSets: Morph then Renegade (accessible units).
inline void emit_morph_renegade(const UnitFrameState& u, UnitHistory& h, const Emit& emit) {
  if (h.last_type >= 0 && u.type >= 0 && h.last_type != u.type &&
      h.last_type != 228 /*Unknown*/ && u.type != 228) {
    h.was_completed = false;
    emit(BWAPI::EventType::UnitMorph, u.id, 0);
  }
  if (h.last_player >= 0 && u.player >= 0 && h.last_player != u.player)
    emit(BWAPI::EventType::UnitRenegade, u.id, 0);
}

// Left accessibility: Hide (if was visible) → Evade; Destroy if no longer alive.
inline void emit_leave(const UnitFrameState& /*prev*/, UnitHistory& h, int id, bool still_alive,
                       const Emit& emit) {
  if (h.was_visible) {
    emit(BWAPI::EventType::UnitHide, id, 0);
    h.was_visible = false;
  }
  emit(BWAPI::EventType::UnitEvade, id, 0);
  if (!still_alive) emit(BWAPI::EventType::UnitDestroy, id, 0);
  h.was_accessible = false;
}

// Ghost NukeTrack → NukeDetect(target) or Unknown (-1,-1) when tile not visible.
inline void emit_nuke_detect(UnitHistory& h, bool nuke_track_order, bool target_visible,
                             int target_x, int target_y, const Emit& emit) {
  if (!nuke_track_order) {
    h.nuke_detected = false;
    return;
  }
  if (h.nuke_detected) return;
  h.nuke_detected = true;
  if (target_visible)
    emit(BWAPI::EventType::NukeDetect, target_x, target_y);
  else
    emit(BWAPI::EventType::NukeDetect, -1, -1);
}

inline bool player_left_type(int player_type) {
  return player_type == 10 /*PlayerLeft*/ || player_type == 11 /*ComputerLeft*/;
}

// Rising edge: !prev_left && now_left → PlayerLeft(playerId).
inline void emit_player_left(int player_id, bool prev_left, bool now_left, const Emit& emit) {
  if (!prev_left && now_left) emit(BWAPI::EventType::PlayerLeft, player_id, 0);
}

// Frame bookends matching GameUpdate + JBWAPI MatchStart-first requirement.
inline void emit_match_start(const Emit& emit) {
  emit(BWAPI::EventType::MatchStart, 0, 0);
}
inline void emit_match_frame(const Emit& emit) {
  emit(BWAPI::EventType::MatchFrame, 0, 0);
}
inline void emit_match_end(bool winner, const Emit& emit) {
  emit(BWAPI::EventType::MatchEnd, winner ? 1 : 0, 0);
}

// Apply end-of-frame history updates after emitting for an accessible unit.
// was_completed is owned by emit_accessible_primary / emit_morph_renegade only
// (morph clears it; do not re-set from current completed here).
inline void commit_accessible(UnitHistory& h, const UnitFrameState& u) {
  h.was_alive = true;
  h.was_accessible = true;
  h.was_visible = u.visible;
  h.last_type = u.type;
  h.last_player = u.player;
}

inline void commit_alive_inaccessible(UnitHistory& h) {
  h.was_alive = true;
  // was_accessible already cleared by emit_leave if needed
}

inline void commit_dead(UnitHistory& h) {
  h.was_alive = false;
  h.was_accessible = false;
  h.was_visible = false;
  h.nuke_detected = false;
}

}  // namespace snapshot_events
