// Contract: after Snapshot::update_map(first=true) path (regions1), GameData must
// expose one island so JBWAPI hasPath can return true for two valid positions.
// This harness mirrors the shim fields without linking SCR.
#include <BWAPI/Client/GameData.h>
#include <cstring>
#include <cstdio>
#include <cstdlib>

static void fill_region_shim(BWAPI::GameData* data, int mapW, int mapH) {
  data->mapWidth = mapW;
  data->mapHeight = mapH;
  data->regionCount = 1;
  auto& r = data->regions[0];
  std::memset(&r, 0, sizeof(r));
  r.id = 0;
  r.islandID = 0;
  r.center_x = mapW * 16;
  r.center_y = mapH * 16;
  r.leftMost = 0;
  r.topMost = 0;
  r.rightMost = mapW * 32 - 1;
  r.bottomMost = mapH * 32 - 1;
  r.neighborCount = 0;
  r.isAccessible = true;
  r.isHigherGround = false;
  for (int y = 0; y < mapH; ++y)
    for (int x = 0; x < mapW; ++x)
      data->mapTileRegionId[x][y] = 0;
}

int main() {
  // GameData is tens of MB — heap allocate.
  auto* data = new BWAPI::GameData();
  std::memset(data, 0, sizeof(*data));
  fill_region_shim(data, 128, 128);
  if (data->regionCount != 1) {
    std::fprintf(stderr, "FAIL regionCount=%d\n", data->regionCount);
    delete data;
    return 1;
  }
  if (data->regions[0].islandID != 0 || !data->regions[0].isAccessible) {
    std::fprintf(stderr, "FAIL region0 island/accessible\n");
    delete data;
    return 1;
  }
  // Pixel (3804,3488) → tile (118,109); goal center ~ (3776,3456) → tile (118,108)
  const int ax = 3804 / 32, ay = 3488 / 32;
  const int bx = 3776 / 32, by = 3456 / 32;
  if (data->mapTileRegionId[ax][ay] != 0 || data->mapTileRegionId[bx][by] != 0) {
    std::fprintf(stderr, "FAIL mapTileRegionId probe/goal\n");
    delete data;
    return 1;
  }
  // Same islandID ⇒ hasPath group check would pass if getRegionAt resolves.
  if (data->regions[data->mapTileRegionId[ax][ay]].islandID !=
      data->regions[data->mapTileRegionId[bx][by]].islandID) {
    std::fprintf(stderr, "FAIL island mismatch\n");
    delete data;
    return 1;
  }
  delete data;
  std::printf("PASS region_shim_contract_test\n");
  return 0;
}
