// Real MSVC Win32 ABI proof vs JBWAPI d6003b0 ClientData.GameData.
// GameData is ~33MB — always heap-allocate; never a stack local.
#include <BWAPI/Client/GameData.h>
#include <BWAPI/Client/GameTable.h>
#include <BWAPI.h>
#include <cstddef>
#include <cstdio>
#include <memory>

namespace {
constexpr std::size_t kJbwapiGameDataSize = 33017048;
constexpr int kJbwapiClientVersion = 10003;

#define CHECK_EQ(name, actual, expected) do { \
  if ((actual) != (expected)) { \
    std::printf("FAIL ABI %s: actual=%zu expected=%zu\n", (name), \
      static_cast<std::size_t>(actual), static_cast<std::size_t>(expected)); \
    return 1; \
  } \
  std::printf("OK ABI %s=%zu\n", (name), static_cast<std::size_t>(actual)); \
} while (0)
}  // namespace

int main() {
  static_assert(sizeof(BWAPI::GameInstance) == 12, "GameInstance must be 12 bytes for JBWAPI GameTable");
  static_assert(sizeof(BWAPI::GameTable) == 96, "GameTable must be 8*12");
  static_assert(offsetof(BWAPI::GameInstance, serverProcessID) == 0, "pid offset");
  static_assert(offsetof(BWAPI::GameInstance, isConnected) == 4, "isConnected offset");
  static_assert(offsetof(BWAPI::GameInstance, lastKeepAliveTime) == 8, "keepalive offset");

  CHECK_EQ("sizeof(GameData)", sizeof(BWAPI::GameData), kJbwapiGameDataSize);
  CHECK_EQ("CLIENT_VERSION", BWAPI::CLIENT_VERSION, kJbwapiClientVersion);
  CHECK_EQ("offset client_version", offsetof(BWAPI::GameData, client_version), 0u);
  CHECK_EQ("offset revision", offsetof(BWAPI::GameData, revision), 4u);
  CHECK_EQ("offset isDebug", offsetof(BWAPI::GameData, isDebug), 8u);
  CHECK_EQ("offset instanceID", offsetof(BWAPI::GameData, instanceID), 12u);
  CHECK_EQ("offset forceCount", offsetof(BWAPI::GameData, forceCount), 24u);
  CHECK_EQ("offset playerCount", offsetof(BWAPI::GameData, playerCount), 188u);
  CHECK_EQ("offset initialUnitCount", offsetof(BWAPI::GameData, initialUnitCount), 69648u);
  CHECK_EQ("offset gameType", offsetof(BWAPI::GameData, gameType), 3446060u);
  CHECK_EQ("offset frameCount", offsetof(BWAPI::GameData, frameCount), 3446096u);
  CHECK_EQ("offset mapWidth", offsetof(BWAPI::GameData, mapWidth), 3446400u);
  CHECK_EQ("offset isInGame", offsetof(BWAPI::GameData, isInGame), 10586548u);
  CHECK_EQ("offset self", offsetof(BWAPI::GameData, self), 10586608u);
  CHECK_EQ("offset eventCount", offsetof(BWAPI::GameData, eventCount), 10586620u);
  CHECK_EQ("offset stringCount", offsetof(BWAPI::GameData, stringCount), 10962628u);
  CHECK_EQ("offset shapeCount", offsetof(BWAPI::GameData, shapeCount), 31442632u);
  CHECK_EQ("offset commandCount", offsetof(BWAPI::GameData, commandCount), 32242636u);
  CHECK_EQ("offset unitCommandCount", offsetof(BWAPI::GameData, unitCommandCount), 32482640u);

  // Heap only — stack GameData would blow the default thread stack.
  auto probe = std::make_unique<BWAPI::GameData>();
  probe->client_version = BWAPI::CLIENT_VERSION;
  if (probe->client_version != kJbwapiClientVersion) return 2;
  std::printf("OK ABI heap GameData probe client_version=%d sizeof=%zu\n",
      probe->client_version, sizeof(BWAPI::GameData));
  return 0;
}
