// MOCK IPC tests without StarCraft / real Probe. Never claim real-game success.
#include "jbwapi_late_connect.h"
#include "jbwapi_server.h"
#include <BWAPI.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

namespace {
int failures = 0;
void expect(bool ok, const char* name) {
  if (!ok) {
    std::printf("FAIL MOCK %s\n", name);
    ++failures;
  } else {
    std::printf("OK MOCK %s\n", name);
  }
}

HANDLE open_pipe(DWORD pid) {
  const std::string name = "\\\\.\\pipe\\bwapi_pipe_" + std::to_string(pid);
  for (int i = 0; i < 100; ++i) {
    HANDLE h = CreateFileA(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) return h;
    Sleep(10);
  }
  return INVALID_HANDLE_VALUE;
}

// JBWAPI d6003b0: RandomAccessFile readByte/writeByte => 1 wire byte.
bool read_u8(HANDLE pipe, unsigned char* out) {
  DWORD n = 0;
  return ReadFile(pipe, out, 1, &n, nullptr) && n == 1;
}
bool write_u8(HANDLE pipe, unsigned char b) {
  DWORD n = 0;
  return WriteFile(pipe, &b, 1, &n, nullptr) && n == 1;
}

// C++ BWAPI 4.4.0 Client.cpp: ReadFile/WriteFile sizeof(int)==4.
// Connect tolerates a short first frame-ready message (server still 1-byte
// pre-detect); subsequent frames use full 4-byte codes after auto-detect.
bool read_i32_code(HANDLE pipe, int* out) {
  int code = 0;
  DWORD n = 0;
  if (!ReadFile(pipe, &code, sizeof(code), &n, nullptr) || n == 0) return false;
  *out = code;
  return true;
}
bool write_i32_code(HANDLE pipe, int code) {
  DWORD n = 0;
  return WriteFile(pipe, &code, sizeof(code), &n, nullptr) && n == sizeof(code);
}
bool wait_i32_code(HANDLE pipe, int want, DWORD timeout_ms) {
  const DWORD t0 = GetTickCount();
  while (jbwapi_server::elapsed_ms(t0) < timeout_ms) {
    int code = 0;
    if (read_i32_code(pipe, &code) && code == want) return true;
    Sleep(1);
  }
  return false;
}
}  // namespace

int main() {
  std::printf("MOCK jbwapi_server tests revision=%s default_pipe_code_bytes=%lu cpp=%lu\n",
      jbwapi_server::revision,
      static_cast<unsigned long>(jbwapi_server::default_pipe_code_bytes),
      static_cast<unsigned long>(jbwapi_server::cpp_pipe_code_bytes));
  expect(jbwapi_server::default_pipe_code_bytes == 1, "JBWAPI default wire is 1-byte");
  expect(jbwapi_server::cpp_pipe_code_bytes == 4, "C++ BWAPIClient wire is 4-byte");
  expect(jbwapi_server::pipe_code_bytes == 1, "back-compat alias stays 1-byte default");
  expect(sizeof(BWAPI::GameData) == 33017048ull, "ABI sizeof(GameData)==33017048");
  expect(BWAPI::CLIENT_VERSION == 10003, "CLIENT_VERSION 10003");

  FILE* log = tmpfile();
  jbwapi_server::Server server;
  jbwapi_server::Config cfg;
  cfg.enabled = true;
  cfg.client_wait_ms = 350;
  expect(server.start(cfg, log), "server.start");
  expect(server.running(), "server.running");
  expect(server.game_data() != nullptr, "GameData mapping live");
  expect(server.game_table_index() >= 0 && server.game_table_index() < 8, "slot claimed");

  // Discoverability only after ready: game list row shows our PID.
  HANDLE table = OpenFileMappingA(FILE_MAP_READ, FALSE, "Local\\bwapi_shared_memory_game_list");
  expect(table != nullptr, "OpenFileMapping game_list");
  if (table) {
    auto* view = static_cast<BWAPI::GameTable*>(
        MapViewOfFile(table, FILE_MAP_READ, 0, 0, sizeof(BWAPI::GameTable)));
    expect(view != nullptr, "MapView game_list");
    if (view) {
      expect(view->gameInstances[server.game_table_index()].serverProcessID == server.server_pid(),
          "published pid matches");
      UnmapViewOfFile(view);
    }
    CloseHandle(table);
  }

  // Fake match fields (MOCK — not a real SCR observation).
  server.game_data()->client_version = BWAPI::CLIENT_VERSION;
  server.game_data()->isInGame = false;
  server.game_data()->frameCount = 0;
  server.game_data()->self = 0;

  HANDLE client = open_pipe(server.server_pid());
  expect(client != INVALID_HANDLE_VALUE, "client CreateFile pipe");

  // --- MOCK JBWAPI handshake + frame round-trip (1-byte) ---
  std::atomic<bool> client_acked{false};
  std::thread handshake([&]() {
    if (client == INVALID_HANDLE_VALUE) return;
    unsigned char code = 0;
    const DWORD t0 = GetTickCount();
    while (jbwapi_server::elapsed_ms(t0) < 2000) {
      if (read_u8(client, &code) && code == 2) break;
      Sleep(1);
    }
    // Simulate client writing commands into shared GameData before ACK.
    if (server.game_data()) {
      server.game_data()->commandCount = 2;
      server.game_data()->unitCommandCount = 1;
    }
    if (write_u8(client, 1)) client_acked = true;
  });
  server.service_menu(log);  // accept + write 2 + wait 1
  handshake.join();
  expect(client_acked.load(), "MOCK JBWAPI 1-byte ACK received by server");
  expect(server.pipe_code_detected(), "1-byte ACK locked pipe wire size");
  expect(server.pipe_code_bytes() == 1, "detected JBWAPI 1-byte wire");
  expect(server.game_data()->commandCount == 0 && server.game_data()->unitCommandCount == 0,
      "menu path: commands ignored/cleared after ACK (out-of-game never applies)");

  // In-match publish_frame: with handler, apply runs then ingress clears.
  int apply_state[3] = {0, 0, 0};  // calls, commandCount, unitCommandCount
  server.set_client_ingress_handler(
      [](BWAPI::GameData* data, FILE*, void* user) {
        auto* state = static_cast<int*>(user);
        state[0] += 1;
        state[1] = data ? data->commandCount : -1;
        state[2] = data ? data->unitCommandCount : -1;
      },
      apply_state);

  server.game_data()->isInGame = true;
  server.game_data()->frameCount = 42;
  server.game_data()->commandCount = 0;
  std::atomic<bool> match_ok{false};
  std::thread match_client([&]() {
    if (client == INVALID_HANDLE_VALUE) return;
    unsigned char code = 0;
    if (!read_u8(client, &code) || code != 2) return;
    if (server.game_data()) {
      server.game_data()->commandCount = 4;
      server.game_data()->unitCommandCount = 2;
      server.game_data()->shapeCount = 1;
    }
    if (write_u8(client, 1)) match_ok = true;
  });
  const bool published = server.publish_frame(log);
  match_client.join();
  expect(published, "MOCK publish_frame success");
  expect(match_ok.load(), "MOCK client completed 1-byte frame sync");
  expect(apply_state[0] == 1, "match path invoked ingress handler once");
  expect(apply_state[1] == 4, "handler saw commandCount before clear");
  expect(apply_state[2] == 2, "handler saw unitCommandCount before clear");
  expect(server.game_data()->commandCount == 0, "ingress cleared after ACK+apply");
  expect(server.game_data()->unitCommandCount == 0, "unit commands cleared after apply");
  expect(server.game_data()->shapeCount == 0, "shapes cleared after ACK+apply");

  // --- Continuous bad ACKs: must exit within deadline ---
  std::atomic<bool> stop_bad{false};
  std::thread bad_client([&]() {
    if (client == INVALID_HANDLE_VALUE) return;
    unsigned char code = 0;
    read_u8(client, &code);  // consume frame-ready 2
    while (!stop_bad.load()) {
      write_u8(client, 99);
      Sleep(1);
    }
  });
  const DWORD t0 = GetTickCount();
  const bool timed_out_ok = !server.publish_frame(log);
  const DWORD took = jbwapi_server::elapsed_ms(t0);
  stop_bad = true;
  bad_client.join();
  expect(timed_out_ok, "bad ACK causes publish failure/disconnect");
  expect(took >= cfg.client_wait_ms && took < cfg.client_wait_ms + 1500,
      "bad-input wait respects overall deadline");
  std::printf("OK MOCK bad-input took_ms=%lu wait_ms=%lu\n",
      static_cast<unsigned long>(took), static_cast<unsigned long>(cfg.client_wait_ms));
  expect(!server.connected(), "server disconnected after bad ACK");

  if (client != INVALID_HANDLE_VALUE) CloseHandle(client);
  client = INVALID_HANDLE_VALUE;

  // --- Rematch reconnect: PIPE_NOWAIT must not fake-connect after disconnect ---
  // After DisconnectNamedPipe, first ConnectNamedPipe returns TRUE ("available").
  // That must leave connected_=false and game-table isConnected=false so a new
  // JBWAPI client can discover this server (!isConnected filter).
  server.prepare_rematch(log);
  expect(!server.connected(), "prepare_rematch does not phantom-connect");
  {
    HANDLE table = OpenFileMappingA(FILE_MAP_READ, FALSE, "Local\\bwapi_shared_memory_game_list");
    expect(table != nullptr, "rematch OpenFileMapping game_list");
    if (table) {
      auto* view = static_cast<BWAPI::GameTable*>(
          MapViewOfFile(table, FILE_MAP_READ, 0, 0, sizeof(BWAPI::GameTable)));
      expect(view != nullptr, "rematch MapView game_list");
      if (view) {
        expect(!view->gameInstances[server.game_table_index()].isConnected,
            "game table isConnected=false after disconnect (discoverable)");
        UnmapViewOfFile(view);
      }
      CloseHandle(table);
    }
  }

  // Simulate MatchEnd leaving out-of-game, then a second client attaching.
  server.game_data()->isInGame = true;
  server.game_data()->frameCount = 100;
  server.note_match_end(true, log);
  expect(!server.game_data()->isInGame, "note_match_end leaves isInGame=false");
  expect(!server.connected(), "still disconnected after note_match_end with no client");

  client = open_pipe(server.server_pid());
  expect(client != INVALID_HANDLE_VALUE, "rematch client CreateFile pipe");
  std::atomic<bool> rematch_menu_acked{false};
  std::atomic<bool> rematch_match_acked{false};
  int rematch_apply = 0;
  server.set_client_ingress_handler(
      [](BWAPI::GameData*, FILE*, void* user) {
        *static_cast<int*>(user) += 1;
      },
      &rematch_apply);
  std::thread rematch_client([&]() {
    if (client == INVALID_HANDLE_VALUE) return;
    unsigned char code = 0;
    // Menu frame (service_menu): ACK only — out-of-game never applies ingress.
    const DWORD t_menu = GetTickCount();
    while (jbwapi_server::elapsed_ms(t_menu) < 2000) {
      if (read_u8(client, &code) && code == 2) break;
      Sleep(1);
    }
    rematch_menu_acked = write_u8(client, 1);
    // Second-match frame (publish_frame): write commands then ACK.
    const DWORD t_match = GetTickCount();
    while (jbwapi_server::elapsed_ms(t_match) < 2000) {
      if (read_u8(client, &code) && code == 2) break;
      Sleep(1);
    }
    if (server.game_data()) {
      server.game_data()->unitCommandCount = 3;
      server.game_data()->commandCount = 1;
    }
    rematch_match_acked = write_u8(client, 1);
  });
  // Menu path before rematch_prepare: accept + handshake while OOG.
  expect(jbwapi_late_connect::should_service_menu_on_tick(
             /*is_frame_tick=*/false, /*connected=*/false, /*oog_or_ended=*/true),
         "disconnected OOG non-frame tick should service menu");
  server.service_menu(log);  // accept while out of game + menu frame
  expect(server.connected(), "rematch client accepted on service_menu");
  expect(server.pipe_code_detected(), "menu ACK detects pipe wire size");
  expect(server.client_needs_match_start(), "new rematch client needs MatchStart");
  // prepare_rematch after menu handshake must report connected=true.
  server.prepare_rematch(log);
  expect(server.connected(), "rematch_prepare keeps connected after menu handshake");
  expect(server.client_needs_match_start(), "needs MatchStart survives rematch_prepare");
  // Menu already detected pipe → round-2 gate (ready_for) is true mid-match.
  expect(server.ready_for_late_match_start(50),
      "menu-detected client ready_for late MatchStart when last_frame>=0");
  expect(!server.ready_for_late_match_start(-1),
      "early-connect ready_for false when last_frame<0");
  expect(jbwapi_late_connect::should_reissue_match_start(
             server.client_needs_match_start(), server.pipe_code_detected(), 50),
      "late-connect gate true when detected + last_frame>=0");
  expect(!jbwapi_late_connect::should_reissue_match_start(
             server.client_needs_match_start(), server.pipe_code_detected(), -1),
      "early-connect gate false when last_frame<0");
  // Menu must not burn first_frame pending while MatchStart is still owed;
  // even after pipe_code_detected consumed the menu ACK, MatchStart keeps 30s.
  expect(jbwapi_late_connect::select_frame_done_wait_ms(
             /*first_pending=*/false, /*has_ms=*/true, /*needs=*/true,
             jbwapi_server::default_client_wait_ms, jbwapi_server::first_frame_wait_ms) ==
             jbwapi_server::first_frame_wait_ms,
         "late MatchStart frame selects first_frame_wait_ms after detect");
  server.game_data()->isInGame = true;
  server.game_data()->frameCount = 1;
  server.game_data()->eventCount = 1;
  server.game_data()->events[0].type = BWAPI::EventType::MatchStart;
  server.game_data()->events[0].v1 = 0;
  server.game_data()->events[0].v2 = 0;
  server.game_data()->unitCommandCount = 0;
  server.game_data()->commandCount = 0;
  const bool rematch_pub = server.publish_frame(log);
  rematch_client.join();
  expect(rematch_menu_acked.load(), "rematch menu frame ACK");
  expect(rematch_match_acked.load(), "rematch match frame ACK");
  expect(rematch_pub, "rematch publish_frame success");
  expect(rematch_apply == 1, "rematch ingress applied (commands would flow)");
  expect(server.game_data()->unitCommandCount == 0, "rematch ingress cleared");
  expect(!server.client_needs_match_start(), "MatchStart publish clears needs flag");
  std::printf("OK MOCK rematch reconnect + second-match publish\n");

  if (client != INVALID_HANDLE_VALUE) CloseHandle(client);
  server.disconnect_client(log, "mock_done");
  expect(!server.pipe_code_detected(), "disconnect resets pipe_code_detected");
  expect(server.pipe_code_bytes() == jbwapi_server::default_pipe_code_bytes,
      "disconnect resets pipe_code_bytes to JBWAPI default");

  // --- In-game late connect two-round: handshake then MatchStart ---
  // Mid-match attach must NOT put MatchStart on the first publish (Client::connect
  // would consume it and clear needs → next frame at 3s without onStart).
  // After DisconnectNamedPipe, arm PIPE_NOWAIT accept (first ConnectNamedPipe =
  // "available") before CreateFile — same as rematch path above.
  server.prepare_rematch(log);
  expect(!server.connected(), "late-connect prepare_rematch does not phantom-connect");
  client = open_pipe(server.server_pid());
  expect(client != INVALID_HANDLE_VALUE, "late-connect client CreateFile pipe");
  std::atomic<bool> late_r1_acked{false};
  std::atomic<bool> late_r2_acked{false};
  std::thread late_client([&]() {
    if (client == INVALID_HANDLE_VALUE) return;
    unsigned char code = 0;
    const DWORD t1 = GetTickCount();
    while (jbwapi_server::elapsed_ms(t1) < 2000) {
      if (read_u8(client, &code) && code == 2) break;
      Sleep(1);
    }
    late_r1_acked = write_u8(client, 1);
    const DWORD t2 = GetTickCount();
    while (jbwapi_server::elapsed_ms(t2) < 2000) {
      if (read_u8(client, &code) && code == 2) break;
      Sleep(1);
    }
    late_r2_acked = write_u8(client, 1);
  });

  // Accept only (publish early-return path when !connected).
  expect(!server.connected(), "pre-late-connect disconnected");
  expect(server.publish_frame(log), "accept-only publish returns true");
  expect(server.connected(), "late client accepted inside publish");
  expect(server.client_needs_match_start(), "needs MatchStart after accept");
  expect(!server.pipe_code_detected(), "round1: pipe not detected yet");
  expect(jbwapi_late_connect::is_late_connect_handshake_round(
             server.client_needs_match_start(), server.pipe_code_detected(), 80),
         "round1 handshake gate");
  expect(!server.ready_for_late_match_start(80), "round1 not ready_for MatchStart");

  // Mid-match state for round 1/2 publishes (prepare_rematch left isInGame=false).
  server.game_data()->isInGame = true;
  server.game_data()->frameCount = 80;
  // Round 1 publish: no MatchStart events — handshake only; needs stays true.
  server.game_data()->eventCount = 0;
  server.game_data()->unitCommandCount = 0;
  server.game_data()->commandCount = 0;
  const bool late_r1 = server.publish_frame(log);
  expect(late_r1, "round1 handshake publish success");
  expect(server.pipe_code_detected(), "round1 ACK detects pipe wire size");
  expect(server.client_needs_match_start(),
         "round1 must keep client_needs_match_start (no MatchStart on frame)");
  expect(server.ready_for_late_match_start(80), "round2 ready after handshake");
  expect(jbwapi_late_connect::select_frame_done_wait_ms(
             /*first_pending=*/false, /*has_ms=*/true, /*needs=*/true,
             jbwapi_server::default_client_wait_ms, jbwapi_server::first_frame_wait_ms) ==
             jbwapi_server::first_frame_wait_ms,
         "round2 MatchStart selects first_frame_wait_ms");

  // Round 2: MatchStart + 30s budget semantics; clears needs on ACK.
  server.game_data()->eventCount = 1;
  server.game_data()->events[0].type = BWAPI::EventType::MatchStart;
  server.game_data()->events[0].v1 = 0;
  server.game_data()->events[0].v2 = 0;
  const bool late_r2 = server.publish_frame(log);
  late_client.join();
  expect(late_r1_acked.load(), "late-connect round1 ACK");
  expect(late_r2_acked.load(), "late-connect round2 ACK");
  expect(late_r2, "round2 MatchStart publish success");
  expect(!server.client_needs_match_start(), "round2 MatchStart ACK clears needs");
  expect(!server.ready_for_late_match_start(80), "post-MatchStart not ready_for");
  std::printf("OK MOCK in-game late-connect two-round handshake then MatchStart\n");

  if (client != INVALID_HANDLE_VALUE) CloseHandle(client);
  server.disconnect_client(log, "late_connect_done");
  server.stop();
  expect(!server.running(), "server.stop");
  expect(server.game_data() == nullptr, "unmapped after stop");

  // Second start should work (no leaked published row blocking us exclusively).
  jbwapi_server::Server server2;
  expect(server2.start(cfg, log), "restart after clean stop");
  server2.stop();

  // --- MOCK C++ BWAPIClient / bwapi-dll-host handshake (4-byte) ---
  // Mirrors Client.cpp: first frame-ready may be 1-byte (short read into int);
  // client ACK is always sizeof(int)==4; after detect, server speaks 4-byte.
  jbwapi_server::Server cpp_server;
  expect(cpp_server.start(cfg, log), "cpp server.start");
  cpp_server.game_data()->client_version = BWAPI::CLIENT_VERSION;
  cpp_server.game_data()->isInGame = false;
  cpp_server.game_data()->frameCount = 0;
  expect(cpp_server.pipe_code_bytes() == 1, "cpp session starts at 1-byte default");
  expect(!cpp_server.pipe_code_detected(), "cpp session undetected before ACK");

  HANDLE cpp_client = open_pipe(cpp_server.server_pid());
  expect(cpp_client != INVALID_HANDLE_VALUE, "cpp client CreateFile pipe");

  std::atomic<bool> cpp_menu_acked{false};
  std::atomic<bool> cpp_match_acked{false};
  std::atomic<bool> cpp_second_ready_was_4{false};
  int cpp_apply = 0;
  cpp_server.set_client_ingress_handler(
      [](BWAPI::GameData*, FILE*, void* user) { *static_cast<int*>(user) += 1; }, &cpp_apply);

  std::thread cpp_thread([&]() {
    if (cpp_client == INVALID_HANDLE_VALUE) return;
    // Connect/menu: Client.cpp reads sizeof(int) until code==2 (short 1-byte OK).
    if (!wait_i32_code(cpp_client, 2, 2000)) return;
    cpp_menu_acked = write_i32_code(cpp_client, 1);

    // Match frame: after detect, server must write a full 4-byte frame-ready.
    int ready = 0;
    DWORD n = 0;
    const DWORD t_match = GetTickCount();
    while (jbwapi_server::elapsed_ms(t_match) < 2000) {
      ready = 0;
      n = 0;
      if (ReadFile(cpp_client, &ready, sizeof(ready), &n, nullptr) && n > 0 && ready == 2) {
        cpp_second_ready_was_4 = (n == sizeof(int));
        break;
      }
      Sleep(1);
    }
    if (cpp_server.game_data()) {
      cpp_server.game_data()->commandCount = 2;
      cpp_server.game_data()->unitCommandCount = 1;
    }
    cpp_match_acked = write_i32_code(cpp_client, 1);
  });

  cpp_server.service_menu(log);  // accept + 1-byte ready + detect 4-byte ACK
  expect(cpp_server.connected(), "cpp client accepted");
  expect(cpp_server.pipe_code_detected(), "4-byte ACK locked pipe wire size");
  expect(cpp_server.pipe_code_bytes() == 4, "detected C++ BWAPIClient 4-byte wire");

  cpp_server.game_data()->isInGame = true;
  cpp_server.game_data()->frameCount = 7;
  cpp_server.game_data()->commandCount = 0;
  cpp_server.game_data()->unitCommandCount = 0;
  const bool cpp_published = cpp_server.publish_frame(log);
  cpp_thread.join();
  expect(cpp_menu_acked.load(), "MOCK C++ 4-byte menu ACK");
  expect(cpp_match_acked.load(), "MOCK C++ 4-byte match ACK");
  expect(cpp_second_ready_was_4.load(), "post-detect frame-ready is 4-byte message");
  expect(cpp_published, "MOCK publish_frame success with 4-byte client");
  expect(cpp_apply == 1, "4-byte match path invoked ingress handler");
  expect(cpp_server.game_data()->commandCount == 0, "4-byte path cleared ingress");
  std::printf("OK MOCK C++ BWAPIClient 4-byte handshake + frame sync\n");

  if (cpp_client != INVALID_HANDLE_VALUE) CloseHandle(cpp_client);
  cpp_server.disconnect_client(log, "cpp_mock_done");
  expect(!cpp_server.pipe_code_detected(), "cpp disconnect resets detection");
  cpp_server.stop();

  if (log) fclose(log);
  std::printf("MOCK summary failures=%d\n", failures);
  return failures == 0 ? 0 : 1;
}
