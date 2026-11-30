#pragma once
#include <BWAPI/Client/GameData.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Work in progress: translates SCR's simulation state to BWAPI's client layout.
class Snapshot {
  // `owned` must appear before `data` in declaration order: C++ initializes
  // members in that order. Default ctor also assigns in the body so
  // `data = owned.get()` runs only after `owned` exists.
  std::unique_ptr<BWAPI::GameData> owned;
public:
  // Points at owned heap storage, or at an external buffer (shared-memory
  // GameData in jbwapi_server mode). External buffers are not freed here.
  BWAPI::GameData* data = nullptr;

  Snapshot();
  // Binds an external GameData (shared-memory). Never freed by Snapshot.
  explicit Snapshot(BWAPI::GameData* external);
  bool update(bool first);
  // Mid-match late connect: clear per-unit history so the next update(first=true)
  // re-emits MatchStart birth events (UnitCreate/Discover/…) for current units.
  // Keeps identity slots (pointer/ids) stable for shared-memory unit indices.
  // Inline so offline contract tests can call it without linking snapshot.cpp.
  void reset_unit_history_for_match_start();
  uint32_t raw_unit(int id) const;
  uint32_t unit_handle(int id) const;
  // Team mode: present allied units as neutral (team_view.h). Off in 1v1.
  bool ally_as_neutral = false;
  const std::array<bool,12>& allies() const { return ally_slots; }
  // True when this Snapshot heap-owns data (default Pluto path).
  bool owns_data() const { return static_cast<bool>(owned); }
  // handoff_probe_v1 (read-only): identity bookkeeping of every unit this
  // snapshot has ever made accessible. pointer/generation are as last seen.
  struct EntryInfo { uint32_t pointer = 0; uint8_t generation = 0; bool accessible = false; bool seen = false; };
  size_t entry_count() const { return entries.size(); }
  EntryInfo entry_info(int id) const {
    if (id < 0 || size_t(id) >= entries.size()) return {};
    const auto& e = entries[size_t(id)]; return {e.pointer, e.generation, e.accessible, e.seen};
  }
private:
  std::array<bool,12> ally_slots{};
  std::array<bool,12> player_left_prev{};
  struct Entry {
    uint32_t pointer;
    uint8_t generation;
    bool accessible = false;
    bool seen = false;   // accessible this frame
    bool alive = false;  // in SCR lists this frame (incl. fog)
    bool was_alive = false;
    bool was_visible = false;
    bool was_completed = false;
    int last_type = -1;
    int last_player = -1;
    bool nuke_detected = false;
    // Frame of last HP/shield drop for isUnderAttack window; -1 = none / rematch.
    int last_damage_frame = -1;
  };
  std::vector<Entry> entries;
  std::unordered_map<uint64_t,int> ids;
  // Reused across frames to avoid per-list heap churn in Snapshot::update().
  std::unordered_set<uint32_t> traversed;
  int id_for(uint32_t pointer);
  int known_id(uint32_t pointer) const;
  void event(BWAPI::EventType::Enum type, int v1, int v2 = 0);
  void update_players(uint32_t game);
  void update_map(uint32_t game, bool first);
  void update_unit(int id);
  void update_bullets();
};

inline Snapshot::Snapshot() {
  owned = std::make_unique<BWAPI::GameData>();
  data = owned.get();
}

inline Snapshot::Snapshot(BWAPI::GameData* external) : data(external) {
  if (!data) throw std::runtime_error("Snapshot external GameData is null");
}

inline void Snapshot::reset_unit_history_for_match_start() {
  // New JBWAPI client never saw prior Discover/Create. Treat every unit as
  // never-accessible so emit_accessible_primary fires the full birth sequence.
  for (auto& e : entries) {
    e.accessible = false;
    e.seen = false;
    e.alive = false;
    e.was_alive = false;
    e.was_visible = false;
    e.was_completed = false;
    e.last_type = -1;
    e.last_player = -1;
    e.nuke_detected = false;
    e.last_damage_frame = -1;
  }
  player_left_prev = {};
}
