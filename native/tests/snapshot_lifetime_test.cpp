// Snapshot ownership / lifetime (no SCR). Default Pluto path must get a live
// heap GameData; external buffers must not be freed by Snapshot.
#include "snapshot.h"
#include <BWAPI/Client/GameData.h>
#include <cstdio>
#include <memory>

namespace {
int failures = 0;
void expect(bool ok, const char* name) {
  if (!ok) {
    std::printf("FAIL %s\n", name);
    ++failures;
  } else {
    std::printf("OK %s\n", name);
  }
}
}  // namespace

int main() {
  {
    Snapshot snap;
    expect(snap.data != nullptr, "default ctor data non-null");
    expect(snap.owns_data(), "default ctor owns heap GameData");
    snap.data->client_version = 10003;
    expect(snap.data->client_version == 10003, "default Pluto path GameData writable");
  }
  std::printf("OK default Snapshot destroyed\n");

  auto external = std::make_unique<BWAPI::GameData>();
  BWAPI::GameData* raw = external.get();
  raw->client_version = 42;
  {
    Snapshot snap(raw);
    expect(snap.data == raw, "external ctor binds pointer");
    expect(!snap.owns_data(), "external ctor does not own");
    expect(snap.data->client_version == 42, "external buffer readable");
  }
  // Snapshot destroyed: external must remain valid.
  expect(external != nullptr, "unique_ptr still owns external");
  expect(raw->client_version == 42, "external buffer not freed by Snapshot");
  raw->client_version = 99;
  expect(external->client_version == 99, "external still writable after Snapshot death");

  std::printf("snapshot_lifetime failures=%d\n", failures);
  return failures == 0 ? 0 : 1;
}
