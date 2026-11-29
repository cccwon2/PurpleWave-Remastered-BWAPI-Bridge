// Contract: rematch first-fill must not append start locations onto a stale
// shared GameData (live: BWEM Asserter on 3rd rematch / Graph.computeDistances
// or assignStartingLocations). Mirrors Snapshot::update_map(first) clear+fill
// without linking SCR.
#include <BWAPI/Client/GameData.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static void fill_starts_like_snapshot_first(BWAPI::GameData* data, int n) {
  // Required: zero before append (the rematch_mapclear fix).
  data->startLocationCount = 0;
  data->mapHash[0] = '\0';
  for (int i = 0; i < n; ++i) {
    auto& s = data->startLocations[data->startLocationCount++];
    s.x = 8 + i * 10;
    s.y = 8 + i * 10;
  }
}

static void fill_starts_buggy_append(BWAPI::GameData* data, int n) {
  // Pre-fix behavior: append without clearing → doubles on rematch.
  for (int i = 0; i < n; ++i) {
    auto& s = data->startLocations[data->startLocationCount++];
    s.x = 8 + i * 10;
    s.y = 8 + i * 10;
  }
}

int main() {
  auto* data = new BWAPI::GameData();
  std::memset(data, 0, sizeof(*data));

  fill_starts_like_snapshot_first(data, 4);
  if (data->startLocationCount != 4) {
    std::fprintf(stderr, "FAIL first fill count=%d\n", data->startLocationCount);
    delete data;
    return 1;
  }

  // Simulate rematch: shared GameData survives; first-fill again.
  fill_starts_like_snapshot_first(data, 4);
  if (data->startLocationCount != 4) {
    std::fprintf(stderr, "FAIL rematch clear fill count=%d (want 4)\n",
                 data->startLocationCount);
    delete data;
    return 1;
  }

  // Demonstrate the bug the fix prevents (append without clear).
  fill_starts_buggy_append(data, 4);
  if (data->startLocationCount != 8) {
    std::fprintf(stderr, "FAIL buggy append did not double (count=%d)\n",
                 data->startLocationCount);
    delete data;
    return 1;
  }

  // Full GameData memset (bridge rematch recreate path) restores a clean slate.
  std::memset(data, 0, sizeof(*data));
  fill_starts_like_snapshot_first(data, 2);
  if (data->startLocationCount != 2 || data->mapHash[0] != '\0') {
    std::fprintf(stderr, "FAIL after memset count=%d hash0=%d\n",
                 data->startLocationCount, int(data->mapHash[0]));
    delete data;
    return 1;
  }

  delete data;
  std::printf("PASS rematch_mapclear_contract_test\n");
  return 0;
}