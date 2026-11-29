#pragma once
// Pure Remaster map-tile / start-location helpers vs BWAPI 4.4 Map.cpp + GameEvents.
// SCR packs BW::activeTile into a little-endian uint32 (see Structures.h).
#include <cstdint>

namespace snapshot_map {

// activeTile bit layout as uint32 (byte0=visibility, byte1=explored, …).
constexpr std::uint32_t k_has_creep = 1u << 22;          // bHasCreep
constexpr std::uint32_t k_always_unbuildable = 1u << 23; // bAlwaysUnbuildable
constexpr std::uint32_t k_unwalkable = 1u << 18;         // bUnwalkable
constexpr std::uint32_t k_occupied = 1u << 27;           // bCurrentlyOccupied
constexpr std::uint32_t k_temporary_creep = 1u << 30;    // bTemporaryCreep
constexpr std::uint32_t k_creep_mask = k_has_creep | k_temporary_creep;
constexpr std::uint32_t k_unbuildable_mask = k_always_unbuildable | k_unwalkable;

inline bool is_visible(std::uint32_t flags, int self) {
  if (self < 0 || self > 7) return false;
  return (flags & (1u << self)) == 0;
}

inline bool is_explored(std::uint32_t flags, int self) {
  if (self < 0 || self > 7) return false;
  return (flags & (1u << (self + 8))) == 0;
}

// BWAPI Map::copyToSharedMemory (no CMI): creep/occupied only when visible.
inline bool has_creep(std::uint32_t flags, int self, bool complete_map_info = false) {
  const bool vis = is_visible(flags, self);
  if (!vis && !complete_map_info) return false;
  return (flags & k_creep_mask) != 0;
}

inline bool is_occupied(std::uint32_t flags, int self, bool complete_map_info = false) {
  const bool vis = is_visible(flags, self);
  if (!vis && !complete_map_info) return false;
  return (flags & k_occupied) != 0;
}

// BWAPI Map::buildable: !(alwaysUnbuildable | unwalkable).
inline bool is_buildable(std::uint32_t flags) {
  return (flags & k_unbuildable_mask) == 0;
}

inline int ground_height(std::uint32_t flags) {
  return static_cast<int>((flags >> 24) & 7u);
}

// BWAPI Map::walkable edge rule (walk-tile coords).
inline bool walk_edge_blocked(int wx, int wy, int map_w_tiles, int map_h_tiles) {
  const int wh = map_h_tiles * 4;
  const int ww = map_w_tiles * 4;
  if (wy >= wh - 4) return true;
  if (wy >= wh - 8 && (wx < 20 || wx >= ww - 20)) return true;
  return false;
}

inline bool is_walkable(int wx, int wy, int map_w_tiles, int map_h_tiles,
                        bool minitile_walkable) {
  if (walk_edge_blocked(wx, wy, map_w_tiles, map_h_tiles)) return false;
  return minitile_walkable;
}

// BWAPI GameEvents: TilePosition(startPixel - Position(64, 48)).
inline void start_tile_from_pixel(int pixel_x, int pixel_y, int& tile_x, int& tile_y) {
  tile_x = (pixel_x - 64) / 32;
  tile_y = (pixel_y - 48) / 32;
}

// regions1 shim: one accessible island covering the whole map (not SAIPathing).
struct RegionShim {
  int id = 0;
  int island_id = 0;
  int center_x = 0;
  int center_y = 0;
  int left = 0;
  int top = 0;
  int right = 0;
  int bottom = 0;
  int neighbor_count = 0;
  bool accessible = true;
  bool higher_ground = false;
};

inline RegionShim one_island_shim(int map_w_tiles, int map_h_tiles) {
  RegionShim r;
  r.center_x = map_w_tiles * 16;
  r.center_y = map_h_tiles * 16;
  r.right = map_w_tiles * 32 - 1;
  r.bottom = map_h_tiles * 32 - 1;
  return r;
}

}  // namespace snapshot_map
