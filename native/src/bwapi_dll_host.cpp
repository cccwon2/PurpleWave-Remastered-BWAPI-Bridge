// Shared BWAPI 4.4.0 AIModule DLL client host.
// Loads a classic AIModule DLL (gameInit + newAIModule) and runs it over the
// BWAPI client shared-memory/pipe connection (same model as BWAPI AIModuleLoader).
// Exits 0 after MatchEnd or disconnect so Start-RemasterBot rematch can restart.

#include <BWAPI.h>
#include <BWAPI/Client/Client.h>

#include <Windows.h>

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

namespace {

using GameInitFn = void (*)(BWAPI::Game*);
using NewAIModuleFn = BWAPI::AIModule* (*)();

void print_usage() {
  std::fwprintf(stderr,
                L"Usage: bwapi-dll-host --dll <path_to_bot_dll> [--cwd <working_dir>]\n");
}

bool parse_args(int argc, wchar_t** argv, std::wstring* dll_path, std::wstring* cwd) {
  dll_path->clear();
  cwd->clear();
  for (int i = 1; i < argc; ++i) {
    const std::wstring arg = argv[i];
    if (arg == L"--dll") {
      if (i + 1 >= argc) {
        return false;
      }
      *dll_path = argv[++i];
    } else if (arg == L"--cwd") {
      if (i + 1 >= argc) {
        return false;
      }
      *cwd = argv[++i];
    } else if (arg == L"--help" || arg == L"-h" || arg == L"/?") {
      return false;
    } else {
      std::fwprintf(stderr, L"Unknown argument: %ls\n", arg.c_str());
      return false;
    }
  }
  return !dll_path->empty();
}

void dispatch_events(BWAPI::AIModule* module, bool* match_ended,
                     bool* on_start_called) {
  for (const BWAPI::Event& e : BWAPI::Broodwar->getEvents()) {
    switch (e.getType()) {
      case BWAPI::EventType::MatchStart: {
        if (!*on_start_called) {
          const auto t0 = std::chrono::steady_clock::now();
          module->onStart();
          *on_start_called = true;
          const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - t0)
                              .count();
          std::wprintf(L"bwapi-dll-host: onStart() took %lld ms\n",
                       static_cast<long long>(ms));
        }
        break;
      }
      case BWAPI::EventType::MatchEnd:
        module->onEnd(e.isWinner());
        *match_ended = true;
        break;
      case BWAPI::EventType::MatchFrame:
        // Late connect can miss MatchStart; still run onStart once before onFrame.
        if (!*on_start_called) {
          const auto t0 = std::chrono::steady_clock::now();
          module->onStart();
          *on_start_called = true;
          const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - t0)
                              .count();
          std::wprintf(L"bwapi-dll-host: onStart() took %lld ms (late-join)\n",
                       static_cast<long long>(ms));
        }
        module->onFrame();
        break;
      case BWAPI::EventType::MenuFrame:
        // No AIModule callback; GameImpl still advances via Client::update().
        break;
      case BWAPI::EventType::SendText:
        module->onSendText(e.getText());
        break;
      case BWAPI::EventType::ReceiveText:
        module->onReceiveText(e.getPlayer(), e.getText());
        break;
      case BWAPI::EventType::PlayerLeft:
        module->onPlayerLeft(e.getPlayer());
        break;
      case BWAPI::EventType::NukeDetect:
        module->onNukeDetect(e.getPosition());
        break;
      case BWAPI::EventType::UnitDiscover:
        module->onUnitDiscover(e.getUnit());
        break;
      case BWAPI::EventType::UnitEvade:
        module->onUnitEvade(e.getUnit());
        break;
      case BWAPI::EventType::UnitShow:
        module->onUnitShow(e.getUnit());
        break;
      case BWAPI::EventType::UnitHide:
        module->onUnitHide(e.getUnit());
        break;
      case BWAPI::EventType::UnitCreate:
        module->onUnitCreate(e.getUnit());
        break;
      case BWAPI::EventType::UnitDestroy:
        module->onUnitDestroy(e.getUnit());
        break;
      case BWAPI::EventType::UnitMorph:
        module->onUnitMorph(e.getUnit());
        break;
      case BWAPI::EventType::UnitRenegade:
        module->onUnitRenegade(e.getUnit());
        break;
      case BWAPI::EventType::SaveGame:
        module->onSaveGame(e.getText());
        break;
      case BWAPI::EventType::UnitComplete:
        module->onUnitComplete(e.getUnit());
        break;
      default:
        break;
    }
  }
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  // Unbuffered so onStart timing and connect lines appear immediately in
  // Start-ExternalBot / rematch console captures (BWEM init can take >3s).
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  std::setvbuf(stderr, nullptr, _IONBF, 0);

  std::wstring dll_path;
  std::wstring cwd;
  if (!parse_args(argc, argv, &dll_path, &cwd)) {
    print_usage();
    return 2;
  }

  if (!cwd.empty()) {
    if (!SetCurrentDirectoryW(cwd.c_str())) {
      std::fwprintf(stderr, L"SetCurrentDirectoryW failed for --cwd %ls (win32=%lu)\n",
                    cwd.c_str(), GetLastError());
      return 2;
    }
  }

  HMODULE bot_dll = LoadLibraryW(dll_path.c_str());
  if (!bot_dll) {
    std::fwprintf(stderr, L"LoadLibraryW failed for %ls (win32=%lu)\n", dll_path.c_str(),
                  GetLastError());
    return 2;
  }

  auto game_init = reinterpret_cast<GameInitFn>(GetProcAddress(bot_dll, "gameInit"));
  auto new_ai_module =
      reinterpret_cast<NewAIModuleFn>(GetProcAddress(bot_dll, "newAIModule"));
  if (!game_init || !new_ai_module) {
    std::fwprintf(stderr,
                  L"DLL missing required exports gameInit and/or newAIModule: %ls\n",
                  dll_path.c_str());
    FreeLibrary(bot_dll);
    return 2;
  }

  std::wprintf(L"bwapi-dll-host: connecting (dll=%ls)\n", dll_path.c_str());
  while (!BWAPI::BWAPIClient.connect()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
  }

  std::wprintf(L"bwapi-dll-host: connected; waiting for match\n");
  while (BWAPI::BWAPIClient.isConnected() && !BWAPI::Broodwar->isInGame()) {
    BWAPI::BWAPIClient.update();
  }

  if (!BWAPI::BWAPIClient.isConnected() || BWAPI::BroodwarPtr == nullptr) {
    std::wprintf(L"bwapi-dll-host: disconnected before match start\n");
    FreeLibrary(bot_dll);
    return 0;
  }

  game_init(BWAPI::BroodwarPtr);
  BWAPI::AIModule* module = new_ai_module();
  if (!module) {
    std::fwprintf(stderr, L"newAIModule returned null\n");
    FreeLibrary(bot_dll);
    return 2;
  }

  std::wprintf(L"bwapi-dll-host: match started\n");
  bool match_ended = false;
  bool on_start_called = false;
  while (BWAPI::BWAPIClient.isConnected() && BWAPI::Broodwar->isInGame()) {
    dispatch_events(module, &match_ended, &on_start_called);
    BWAPI::BWAPIClient.update();
    if (match_ended || !BWAPI::BWAPIClient.isConnected()) {
      break;
    }
  }

  delete module;
  FreeLibrary(bot_dll);
  if (BWAPI::BWAPIClient.isConnected()) {
    BWAPI::BWAPIClient.disconnect();
  }
  std::wprintf(L"bwapi-dll-host: exit 0 (rematch-compatible)\n");
  return 0;
}
