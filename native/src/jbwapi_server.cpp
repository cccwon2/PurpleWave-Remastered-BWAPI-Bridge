#include "jbwapi_late_connect.h"
#include "jbwapi_server.h"
#include <BWAPI.h>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace jbwapi_server {
namespace {
const BWAPI::GameInstance kEmptyInstance(0, false, 0);

void log_json(FILE* log, const char* stage, const char* detail) {
  if (!log) return;
  std::fprintf(log, "{\"stage\":\"%s\",\"revision\":\"%s\",\"detail\":\"%s\"}\n", stage, revision, detail);
  std::fflush(log);
}

// Building type ranges mirror jbwapi_unit_commands.h is_building_type (observe-only).
bool is_building_type_id(int type) {
  return (type >= 106 && type <= 152) || (type >= 154 && type <= 175);
}

// Rate-limited endgame observation. Does not mutate GameData or control flow.
void log_endgame_stall_diag(BWAPI::GameData* data, FILE* log) {
  if (!log || !data || !data->isInGame) return;
  // ~4s at 24 fps; also emit once early so analyzers see the stage name.
  if (data->frameCount > 0 && (data->frameCount % 96) != 0) return;

  int attack_move = 0, attack_unit = 0, move_n = 0, rc_pos = 0, rc_unit = 0;
  int sentinel_xy = 0;
  struct CoordHit {
    int x, y, n;
  };
  CoordHit tops[8]{};
  int top_used = 0;
  int unit_command_n = data->unitCommandCount;
  if (unit_command_n < 0) unit_command_n = 0;
  if (unit_command_n > BWAPI::GameData::MAX_UNIT_COMMANDS) {
    unit_command_n = BWAPI::GameData::MAX_UNIT_COMMANDS;
  }
  for (int i = 0; i < unit_command_n; ++i) {
    const auto& c = data->unitCommands[i];
    // UnitCommandTypes::Enum ids (Attack_Move=0 … Right_Click_Unit=31). Use
    // plain ints — MSVC rejects `using Alias = …::Enum` because Enum is a
    // nested namespace, not a type.
    const int tid = c.type.getID();
    if (tid == 0) ++attack_move;       // Attack_Move
    else if (tid == 1) ++attack_unit;  // Attack_Unit
    else if (tid == 10) ++move_n;      // Move
    else if (tid == 30) ++rc_pos;      // Right_Click_Position
    else if (tid == 31) ++rc_unit;     // Right_Click_Unit
    if (c.x >= 32000 || c.y >= 32000 || c.x < 0 || c.y < 0) ++sentinel_xy;
    if (tid == 0 || tid == 1 || tid == 10 || tid == 30 || tid == 31) {
      bool placed = false;
      for (int t = 0; t < top_used; ++t) {
        if (tops[t].x == c.x && tops[t].y == c.y) {
          ++tops[t].n;
          placed = true;
          break;
        }
      }
      if (!placed && top_used < 8) {
        tops[top_used++] = {c.x, c.y, 1};
      }
    }
  }

  int enemy_buildings = 0;
  int sample_n = 0;
  char samples[1024];
  samples[0] = '[';
  samples[1] = 0;
  size_t sample_len = 1;
  const int self = data->self;
  for (int id = 0; id < 10000; ++id) {
    const auto& u = data->units[id];
    if (!u.exists) continue;
    if (u.player == self || u.player == 11 || u.player < 0) continue;
    if (!is_building_type_id(u.type)) continue;
    ++enemy_buildings;
    if (sample_n >= 4) continue;
    const bool vis = (self >= 0 && self < 8) ? u.isVisible[self] : false;
    char one[220];
    const int wrote = std::snprintf(one, sizeof(one),
        "%s{\"id\":%d,\"type\":%d,\"player\":%d,\"x\":%d,\"y\":%d,\"hp\":%d,"
        "\"exists\":true,\"isVisible\":%s,\"isCompleted\":%s,\"isInvincible\":%s}",
        sample_n ? "," : "", id, u.type, u.player, u.positionX, u.positionY, u.hitPoints,
        vis ? "true" : "false", u.isCompleted ? "true" : "false",
        u.isInvincible ? "true" : "false");
    if (wrote > 0 && sample_len + static_cast<size_t>(wrote) + 1 < sizeof(samples)) {
      std::memcpy(samples + sample_len, one, static_cast<size_t>(wrote));
      sample_len += static_cast<size_t>(wrote);
      samples[sample_len] = 0;
      ++sample_n;
    }
  }
  if (sample_len + 1 < sizeof(samples)) {
    samples[sample_len++] = ']';
    samples[sample_len] = 0;
  }

  char repeated[256];
  repeated[0] = '[';
  repeated[1] = 0;
  size_t rep_len = 1;
  int rep_n = 0;
  for (int t = 0; t < top_used && rep_n < 4; ++t) {
    if (tops[t].n < 2) continue;
    char one[64];
    const int wrote = std::snprintf(one, sizeof(one), "%s{\"x\":%d,\"y\":%d,\"n\":%d}",
        rep_n ? "," : "", tops[t].x, tops[t].y, tops[t].n);
    if (wrote > 0 && rep_len + static_cast<size_t>(wrote) + 1 < sizeof(repeated)) {
      std::memcpy(repeated + rep_len, one, static_cast<size_t>(wrote));
      rep_len += static_cast<size_t>(wrote);
      repeated[rep_len] = 0;
      ++rep_n;
    }
  }
  if (rep_len + 1 < sizeof(repeated)) {
    repeated[rep_len++] = ']';
    repeated[rep_len] = 0;
  }

  int match_end_events = 0;
  int event_n = data->eventCount;
  if (event_n < 0) event_n = 0;
  if (event_n > BWAPI::GameData::MAX_EVENTS) event_n = BWAPI::GameData::MAX_EVENTS;
  for (int i = 0; i < event_n; ++i) {
    if (data->events[i].type == BWAPI::EventType::MatchEnd) ++match_end_events;
  }

  std::fprintf(log,
      "{\"stage\":\"jbwapi_endgame_diag\",\"revision\":\"%s\",\"frame\":%d,"
      "\"attack_move\":%d,\"attack_unit\":%d,\"move\":%d,\"right_click_pos\":%d,"
      "\"right_click_unit\":%d,\"sentinel_xy\":%d,\"enemy_buildings\":%d,"
      "\"enemy_building_samples\":%s,\"repeated_target_coords\":%s,"
      "\"match_end_events\":%d,\"unit_commands\":%d}\n",
      revision, data->frameCount, attack_move, attack_unit, move_n, rc_pos, rc_unit,
      sentinel_xy, enemy_buildings, samples, repeated, match_end_events,
      data->unitCommandCount);
  std::fflush(log);
}
}  // namespace

Server::~Server() { stop(); }

bool Server::process_alive(DWORD pid) {
  if (pid == 0) return false;
  HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!proc) return false;
  DWORD code = 0;
  const bool alive = GetExitCodeProcess(proc, &code) && code == STILL_ACTIVE;
  CloseHandle(proc);
  return alive;
}

int Server::find_table_slot(FILE* log) {
  if (!game_table_) return -1;
  // 1) Reclaim our own PID row if present.
  for (int i = 0; i < BWAPI::GameTable::MAX_GAME_INSTANCES; ++i) {
    if (game_table_->gameInstances[i].serverProcessID == server_pid_) return i;
  }
  // 2) Empty slot.
  for (int i = 0; i < BWAPI::GameTable::MAX_GAME_INSTANCES; ++i) {
    if (game_table_->gameInstances[i].serverProcessID == 0) return i;
  }
  // 3) Stale slot: PID no longer alive. Never overwrite a live foreign server.
  for (int i = 0; i < BWAPI::GameTable::MAX_GAME_INSTANCES; ++i) {
    const DWORD other = game_table_->gameInstances[i].serverProcessID;
    if (other != 0 && other != server_pid_ && !process_alive(other)) {
      if (log) {
        std::fprintf(log,
            "{\"stage\":\"jbwapi_server_reclaim_stale_slot\",\"revision\":\"%s\",\"index\":%d,\"stale_pid\":%lu}\n",
            revision, i, static_cast<unsigned long>(other));
        std::fflush(log);
      }
      return i;
    }
  }
  return -1;
}

bool Server::start(const Config& config, FILE* log) {
  stop();
  config_ = config;
  if (!config_.enabled) return true;
  if (config_.client_wait_ms < 100) config_.client_wait_ms = 100;
  if (config_.client_wait_ms > 60000) config_.client_wait_ms = 60000;

  server_pid_ = GetCurrentProcessId();
  game_table_index_ = -1;
  connected_ = false;
  table_slot_published_ = false;

  game_table_mapping_ = CreateFileMappingA(
      INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(BWAPI::GameTable),
      "Local\\bwapi_shared_memory_game_list");
  const DWORD table_err = GetLastError();
  if (!game_table_mapping_) {
    log_json(log, "jbwapi_server_start_failed", "game_table_mapping");
    stop();
    return false;
  }
  game_table_ = static_cast<BWAPI::GameTable*>(
      MapViewOfFile(game_table_mapping_, FILE_MAP_WRITE | FILE_MAP_READ, 0, 0, sizeof(BWAPI::GameTable)));
  if (!game_table_) {
    log_json(log, "jbwapi_server_start_failed", "game_table_view");
    stop();
    return false;
  }
  if (table_err != ERROR_ALREADY_EXISTS) {
    for (int i = 0; i < BWAPI::GameTable::MAX_GAME_INSTANCES; ++i)
      game_table_->gameInstances[i] = kEmptyInstance;
  }

  // Reserve a slot index without publishing yet (no discoverable row until
  // mapping + pipe succeed).
  game_table_index_ = find_table_slot(log);
  if (game_table_index_ < 0) {
    log_json(log, "jbwapi_server_start_failed", "game_table_full_no_slot");
    stop();
    return false;
  }

  std::ostringstream share;
  share << "Local\\bwapi_shared_memory_" << server_pid_;
  game_data_mapping_ = CreateFileMappingA(
      INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(BWAPI::GameData), share.str().c_str());
  if (!game_data_mapping_) {
    log_json(log, "jbwapi_server_start_failed", "game_data_mapping");
    stop();
    return false;
  }
  data_ = static_cast<BWAPI::GameData*>(
      MapViewOfFile(game_data_mapping_, FILE_MAP_WRITE | FILE_MAP_READ, 0, 0, sizeof(BWAPI::GameData)));
  if (!data_) {
    log_json(log, "jbwapi_server_start_failed", "game_data_view");
    stop();
    return false;
  }
  std::memset(data_, 0, sizeof(BWAPI::GameData));
  data_->client_version = BWAPI::CLIENT_VERSION;
  data_->revision = 0;
  data_->isDebug = false;
  data_->instanceID = static_cast<int>(server_pid_ & 0x7fffffff);
  data_->hasGUI = true;
  data_->hasLatCom = false;

  std::ostringstream pipe_name;
  pipe_name << "\\\\.\\pipe\\bwapi_pipe_" << server_pid_;
  pipe_ = CreateNamedPipeA(
      pipe_name.str().c_str(), PIPE_ACCESS_DUPLEX,
      PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_NOWAIT, PIPE_UNLIMITED_INSTANCES,
      4096, 4096, 3000, nullptr);
  if (!pipe_ || pipe_ == INVALID_HANDLE_VALUE) {
    log_json(log, "jbwapi_server_start_failed", "named_pipe");
    stop();
    return false;
  }

  // Publish discoverability only after mapping + pipe are ready.
  game_table_->gameInstances[game_table_index_].serverProcessID = server_pid_;
  game_table_->gameInstances[game_table_index_].isConnected = false;
  game_table_->gameInstances[game_table_index_].lastKeepAliveTime = GetTickCount();
  table_slot_published_ = true;

  running_ = true;
  if (log) {
    std::fprintf(log,
        "{\"stage\":\"jbwapi_server_started\",\"revision\":\"%s\",\"pid\":%lu,\"game_table_index\":%d,"
        "\"client_wait_ms\":%lu,\"client_version\":%d,\"game_data_bytes\":%zu,"
        "\"pipe_code_bytes_default\":%lu,\"pipe_code_bytes_cpp\":%lu,"
        "\"game_list\":\"Local\\\\bwapi_shared_memory_game_list\","
        "\"game_mapping\":\"Local\\\\bwapi_shared_memory_%lu\","
        "\"pipe\":\"\\\\\\\\.\\\\pipe\\\\bwapi_pipe_%lu\"}\n",
        revision, static_cast<unsigned long>(server_pid_), game_table_index_,
        static_cast<unsigned long>(config_.client_wait_ms), BWAPI::CLIENT_VERSION,
        sizeof(BWAPI::GameData), static_cast<unsigned long>(default_pipe_code_bytes),
        static_cast<unsigned long>(cpp_pipe_code_bytes),
        static_cast<unsigned long>(server_pid_), static_cast<unsigned long>(server_pid_));
    std::fflush(log);
  }
  return true;
}

void Server::clear_game_table_row() {
  if (!table_slot_published_) return;
  if (game_table_ && game_table_index_ >= 0 && game_table_index_ < BWAPI::GameTable::MAX_GAME_INSTANCES) {
    if (game_table_->gameInstances[game_table_index_].serverProcessID == server_pid_)
      game_table_->gameInstances[game_table_index_] = kEmptyInstance;
  }
  table_slot_published_ = false;
}

void Server::stop() {
  if (connected_) disconnect_client(nullptr, "server_stop");
  if (pipe_ && pipe_ != INVALID_HANDLE_VALUE) {
    DisconnectNamedPipe(pipe_);
    CloseHandle(pipe_);
    pipe_ = INVALID_HANDLE_VALUE;
  }
  clear_game_table_row();
  if (data_) {
    if (game_data_mapping_) UnmapViewOfFile(data_);
    data_ = nullptr;
  }
  if (game_data_mapping_) {
    CloseHandle(game_data_mapping_);
    game_data_mapping_ = nullptr;
  }
  if (game_table_) {
    UnmapViewOfFile(game_table_);
    game_table_ = nullptr;
  }
  if (game_table_mapping_) {
    CloseHandle(game_table_mapping_);
    game_table_mapping_ = nullptr;
  }
  running_ = false;
  connected_ = false;
  first_frame_done_pending_ = false;
  pipe_code_bytes_ = default_pipe_code_bytes;
  pipe_code_detected_ = false;
  game_table_index_ = -1;
  server_pid_ = 0;
}

void Server::update_keepalive() {
  if (!table_slot_published_ || !game_table_ || game_table_index_ < 0) return;
  game_table_->gameInstances[game_table_index_].lastKeepAliveTime = GetTickCount();
  game_table_->gameInstances[game_table_index_].isConnected = connected_;
  game_table_->gameInstances[game_table_index_].serverProcessID = server_pid_;
}

void Server::set_pipe_wait(bool wait) {
  if (!pipe_ || pipe_ == INVALID_HANDLE_VALUE) return;
  DWORD mode = PIPE_READMODE_MESSAGE | (wait ? PIPE_WAIT : PIPE_NOWAIT);
  SetNamedPipeHandleState(pipe_, &mode, nullptr, nullptr);
}

void Server::check_for_connections(FILE* log) {
  if (connected_ || !running_ || !pipe_ || pipe_ == INVALID_HANDLE_VALUE) return;
  const BOOL success = ConnectNamedPipe(pipe_, nullptr);
  const DWORD err = GetLastError();
  // PIPE_NOWAIT (MSDN): after DisconnectNamedPipe, the *first* ConnectNamedPipe
  // returns TRUE meaning the instance is available again — not that a client
  // attached. Treating TRUE as connected published isConnected=true and made
  // JBWAPI/PurpleWave skip this server on rematch (Client.connect requires
  // !isConnected). Classic BWAPI Server::checkForConnections only arms on
  // ERROR_PIPE_CONNECTED.
  if (success) return;
  if (err == ERROR_NO_DATA) {
    // Prior client closed its handle; must DisconnectNamedPipe before accept.
    DisconnectNamedPipe(pipe_);
    set_pipe_wait(false);
    update_keepalive();
    if (log) {
      std::fprintf(log,
          "{\"stage\":\"jbwapi_pipe_reset\",\"revision\":\"%s\",\"reason\":\"ERROR_NO_DATA\","
          "\"pid\":%lu,\"game_table_index\":%d}\n",
          revision, static_cast<unsigned long>(server_pid_), game_table_index_);
      std::fflush(log);
    }
    return;
  }
  if (err != ERROR_PIPE_CONNECTED) return;

  connected_ = true;
  first_frame_done_pending_ = true;
  // New client has not seen MatchStart yet (may attach mid-match after rematch).
  client_needs_match_start_ = true;
  // New client: start with JBWAPI-safe 1-byte writes until first ACK size locks.
  pipe_code_bytes_ = default_pipe_code_bytes;
  pipe_code_detected_ = false;
  // Keep PIPE_NOWAIT so read_frame_code can enforce client_wait_ms.
  set_pipe_wait(false);
  update_keepalive();
  if (log) {
    std::fprintf(log,
        "{\"stage\":\"jbwapi_client_connected\",\"revision\":\"%s\",\"pid\":%lu,\"game_table_index\":%d,"
        "\"first_frame_wait_ms\":%lu,\"pipe_code_bytes\":%lu,\"pipe_code_detected\":false,"
        "\"client_needs_match_start\":true}\n",
        revision, static_cast<unsigned long>(server_pid_), game_table_index_,
        static_cast<unsigned long>(first_frame_client_wait_ms),
        static_cast<unsigned long>(pipe_code_bytes_));
    std::fflush(log);
  }
}

void Server::disconnect_client(FILE* log, const char* reason) {
  if (!connected_ && (!pipe_ || pipe_ == INVALID_HANDLE_VALUE)) {
    update_keepalive();
    return;
  }
  if (pipe_ && pipe_ != INVALID_HANDLE_VALUE) {
    DisconnectNamedPipe(pipe_);
    set_pipe_wait(false);
  }
  connected_ = false;
  first_frame_done_pending_ = false;
  client_needs_match_start_ = false;
  pipe_code_bytes_ = default_pipe_code_bytes;
  pipe_code_detected_ = false;
  update_keepalive();
  if (log) {
    std::fprintf(log,
        "{\"stage\":\"jbwapi_client_disconnected\",\"revision\":\"%s\",\"reason\":\"%s\",\"pid\":%lu}\n",
        revision, reason ? reason : "unspecified", static_cast<unsigned long>(server_pid_));
    std::fflush(log);
  }
}

void Server::set_client_ingress_handler(ClientIngressHandler handler, void* user) {
  ingress_handler_ = handler;
  ingress_user_ = user;
}

bool Server::frame_has_match_start() const {
  if (!data_) return false;
  int event_n = data_->eventCount;
  if (event_n < 0) event_n = 0;
  if (event_n > BWAPI::GameData::MAX_EVENTS) event_n = BWAPI::GameData::MAX_EVENTS;
  for (int i = 0; i < event_n; ++i) {
    if (data_->events[i].type == BWAPI::EventType::MatchStart) return true;
  }
  return false;
}

DWORD Server::frame_done_wait_ms(bool first_frame_done_pending, bool has_match_start,
                                 bool client_needs_match_start) const {
  return static_cast<DWORD>(jbwapi_late_connect::select_frame_done_wait_ms(
      first_frame_done_pending, has_match_start, client_needs_match_start,
      static_cast<unsigned>(config_.client_wait_ms),
      static_cast<unsigned>(first_frame_client_wait_ms)));
}

void Server::service_menu(FILE* log) {
  if (!running_) return;
  update_keepalive();
  if (!connected_) check_for_connections(log);
  if (!connected_ || !data_) return;
  if (data_->isInGame) return;
  if (!write_frame_code(2)) {
    disconnect_client(log, "menu_frame_ready_write_failed");
    return;
  }
  // Menu ACK is fast; if the client still needs MatchStart, keep
  // first_frame_done_pending_ so the late/first MatchStart publish retains
  // the long BWEM budget (do not burn it on an out-of-game handshake).
  const bool extend_first = first_frame_done_pending_ && !client_needs_match_start_;
  const DWORD wait_ms = frame_done_wait_ms(extend_first, false, false);
  if (!client_needs_match_start_) first_frame_done_pending_ = false;
  if (!read_frame_code(1, wait_ms, log, "menu_frame_done")) {
    disconnect_client(log, "menu_frame_done_timeout_or_drop");
    return;
  }
  // Out of match: never execute client commands (exclusive match-only apply).
  log_ignored_client_commands(log, data_->frameCount);
  clear_client_ingress();
}

bool Server::write_frame_code(int code) {
  if (!pipe_ || pipe_ == INVALID_HANDLE_VALUE) return false;
  // Little-endian: writing 1 byte of an int emits the low byte (JBWAPI code).
  // Writing 4 bytes matches classic BWAPI Server.cpp / C++ BWAPIClient.
  int value = code;
  DWORD written = 0;
  return WriteFile(pipe_, &value, pipe_code_bytes_, &written, nullptr) && written == pipe_code_bytes_;
}

bool Server::read_frame_code(int expected, DWORD timeout_ms, FILE* log, const char* stage) {
  if (!pipe_ || pipe_ == INVALID_HANDLE_VALUE) return false;
  const DWORD start = GetTickCount();
  for (;;) {
    // Every retry path checks the overall deadline (wraparound-safe).
    if (elapsed_ms(start) >= timeout_ms) {
      if (log) {
        std::fprintf(log,
            "{\"stage\":\"jbwapi_client_wait_timeout\",\"revision\":\"%s\",\"wait_stage\":\"%s\","
            "\"timeout_ms\":%lu,\"expected\":%d,\"pipe_code_bytes\":%lu,\"pipe_code_detected\":%s}\n",
            revision, stage ? stage : "unknown", static_cast<unsigned long>(timeout_ms), expected,
            static_cast<unsigned long>(pipe_code_bytes_), pipe_code_detected_ ? "true" : "false");
        std::fflush(log);
      }
      return false;
    }

    // Pre-detect: request up to 4 bytes so a C++ BWAPIClient 4-byte ACK is
    // consumed in one ReadFile (avoids ERROR_MORE_DATA + drain that never
    // accepts). JBWAPI's 1-byte message returns success with read==1.
    // Post-detect: require the locked wire size exactly.
    int value = 0;
    DWORD read = 0;
    const DWORD request = pipe_code_detected_ ? pipe_code_bytes_ : cpp_pipe_code_bytes;
    const BOOL ok = ReadFile(pipe_, &value, request, &read, nullptr);
    if (ok && read == 0) {
      Sleep(1);
      continue;
    }
    if (ok && read > 0) {
      if (!pipe_code_detected_) {
        if (read == default_pipe_code_bytes || read == cpp_pipe_code_bytes) {
          if (value == expected) {
            pipe_code_bytes_ = read;
            pipe_code_detected_ = true;
            if (log) {
              std::fprintf(log,
                  "{\"stage\":\"jbwapi_pipe_code_detected\",\"revision\":\"%s\",\"wait_stage\":\"%s\","
                  "\"pipe_code_bytes\":%lu,\"expected\":%d}\n",
                  revision, stage ? stage : "unknown",
                  static_cast<unsigned long>(pipe_code_bytes_), expected);
              std::fflush(log);
            }
            return true;
          }
          // Wrong code at a valid wire size — keep waiting within deadline.
          Sleep(1);
          continue;
        }
        // Unexpected length (2 or 3): message already consumed; retry.
        Sleep(1);
        continue;
      }
      if (read == pipe_code_bytes_ && value == expected) return true;
      if (read == pipe_code_bytes_ && value != expected) {
        Sleep(1);
        continue;
      }
      // Short/long vs locked size: treat as noise and keep waiting.
      Sleep(1);
      continue;
    }

    const DWORD err = GetLastError();
    if (!ok && (err == ERROR_NO_DATA || err == ERROR_PIPE_LISTENING || err == ERROR_IO_PENDING)) {
      Sleep(1);
      continue;
    }
    if (!ok && err == ERROR_MORE_DATA) {
      // Message longer than request. If pre-detect and the leading int-sized
      // fragment matches expected with a classic 4-byte prefix, lock to 4 and
      // drain the remainder. Otherwise drain and keep waiting.
      if (!pipe_code_detected_ && read >= default_pipe_code_bytes) {
        // value holds the bytes already copied (little-endian partial int).
        // For a normal 4-byte code request this path is rare (message > 4).
      }
      // PIPE_READMODE_MESSAGE: ReadFile of 1 byte with more left returns
      // FALSE + ERROR_MORE_DATA and drained==1. Keep draining until the
      // final TRUE (end of message), timeout, or a hard failure.
      unsigned char drain = 0;
      DWORD drained = 0;
      DWORD total = read;
      for (;;) {
        if (elapsed_ms(start) >= timeout_ms) break;
        const BOOL drain_ok = ReadFile(pipe_, &drain, 1, &drained, nullptr);
        const DWORD drain_err = drain_ok ? ERROR_SUCCESS : GetLastError();
        if (!(drain_ok || drain_err == ERROR_MORE_DATA) || drained == 0) break;
        ++total;
        if (drain_ok) break;  // last byte of the message
      }
      if (!pipe_code_detected_ && value == expected &&
          (total == default_pipe_code_bytes || total == cpp_pipe_code_bytes)) {
        pipe_code_bytes_ = total;
        pipe_code_detected_ = true;
        if (log) {
          std::fprintf(log,
              "{\"stage\":\"jbwapi_pipe_code_detected\",\"revision\":\"%s\",\"wait_stage\":\"%s\","
              "\"pipe_code_bytes\":%lu,\"expected\":%d,\"via\":\"ERROR_MORE_DATA\"}\n",
              revision, stage ? stage : "unknown",
              static_cast<unsigned long>(pipe_code_bytes_), expected);
          std::fflush(log);
        }
        return true;
      }
      continue;
    }
    if (log) {
      std::fprintf(log,
          "{\"stage\":\"jbwapi_client_read_failed\",\"revision\":\"%s\",\"wait_stage\":\"%s\","
          "\"winerr\":%lu,\"bytes_read\":%lu}\n",
          revision, stage ? stage : "unknown", static_cast<unsigned long>(err),
          static_cast<unsigned long>(read));
      std::fflush(log);
    }
    return false;
  }
}

bool Server::publish_frame(FILE* log) {
  if (!running_ || !data_) return false;
  update_keepalive();
  if (!connected_) {
    check_for_connections(log);
    return true;
  }
  // Signal frame ready, then wait for client ACK. Only after ACK are client
  // ingress writes complete — apply (if handler) then clear.
  if (!write_frame_code(2)) {
    disconnect_client(log, "frame_ready_write_failed");
    return false;
  }
  // BWEM / onStart can exceed default_client_wait_ms on MatchStart (including
  // late rematch reissue round 2) or the first ACK after connect; later frames
  // keep the configured (default 3s) deadline. Round-1 late-connect handshake
  // must not carry MatchStart — clearing needs here would leave round 2 at 3s.
  const bool has_match_start = frame_has_match_start();
  const DWORD wait_ms =
      frame_done_wait_ms(first_frame_done_pending_, has_match_start, client_needs_match_start_);
  first_frame_done_pending_ = false;
  if (!read_frame_code(1, wait_ms, log, "frame_done")) {
    disconnect_client(log, "frame_done_timeout_or_drop");
    return false;
  }
  // Clear needs only when this frame carried MatchStart (round 2 / natural
  // first). Handshake-only frames keep client_needs_match_start_ true.
  if (has_match_start) client_needs_match_start_ = false;
  // Observe-only: rate-limited endgame stall fields for Analyze-EndgameStall.ps1.
  // Must not alter ingress, GameData control fields, or apply/clear ordering.
  log_endgame_stall_diag(data_, log);
  if (ingress_handler_) {
    // Verbosity 0: skip per-frame apply noise (Export-MatchReport does not sum it).
    // Verbosity >= 1: emit every frame with ingress as before.
    if (log && log_verbosity_ >= 1
        && (data_->commandCount > 0 || data_->unitCommandCount > 0 || data_->shapeCount > 0)) {
      std::fprintf(log,
          "{\"stage\":\"jbwapi_client_commands_apply\",\"revision\":\"%s\",\"frame\":%d,"
          "\"commands\":%d,\"unit_commands\":%d,\"shapes\":%d,\"policy\":\"apply_then_clear\"}\n",
          revision, data_->frameCount, data_->commandCount, data_->unitCommandCount, data_->shapeCount);
      std::fflush(log);
    }
    ingress_handler_(data_, log, ingress_user_);
  } else {
    log_ignored_client_commands(log, data_->frameCount);
  }
  clear_client_ingress();
  return true;
}

void Server::note_match_end(bool winner, FILE* log) {
  if (!data_) return;
  // JBWAPI BWClient only runs onFrame while liveGameData.isInGame() is true
  // *before* the next sendFrameReceiveFrame. MatchEnd must therefore ride an
  // in-game frame so EventHandler can call onEnd; then publish an out-of-game
  // follow-up so the client leaves the match loop. Setting isInGame=false on
  // the MatchEnd frame itself skips onFrame and never emits MATCH_ENDED.
  data_->eventCount = 0;
  if (data_->eventCount < BWAPI::GameData::MAX_EVENTS) {
    auto& e = data_->events[data_->eventCount++];
    e.type = BWAPI::EventType::MatchEnd;
    e.v1 = winner ? 1 : 0;
    e.v2 = 0;
  }
  data_->isInGame = true;
  if (connected_) publish_frame(log);
  // Always leave out-of-game, even if MatchEnd publish disconnected the client
  // — otherwise rematch Snapshot/GameData still looks in-match to a reconnect.
  data_->isInGame = false;
  data_->eventCount = 0;
  if (connected_) publish_frame(log);
}

void Server::prepare_rematch(FILE* log) {
  if (!running_) return;
  // Always leave out-of-game before accept/handshake so service_menu does not
  // early-return on a stale isInGame=true from the previous match.
  if (data_) {
    data_->isInGame = false;
    data_->eventCount = 0;
    // Drop stale commands from a prior match so they cannot leak into rematch.
    clear_client_ingress();
  }
  update_keepalive();
  // Last-chance accept + menu_frame_done when post-match menu ticks never
  // connected the client. If already connected, skip another exchange so the
  // next pipe frame the client sees is MatchStart (not a duplicate menu ACK).
  if (!connected_) service_menu(log);
  if (log) {
    std::fprintf(log,
        "{\"stage\":\"jbwapi_rematch_prepare\",\"revision\":\"%s\",\"connected\":%s,"
        "\"pid\":%lu,\"game_table_index\":%d}\n",
        revision, connected_ ? "true" : "false",
        static_cast<unsigned long>(server_pid_), game_table_index_);
    std::fflush(log);
  }
}

void Server::clear_client_ingress() {
  if (!data_) return;
  data_->commandCount = 0;
  data_->unitCommandCount = 0;
  data_->shapeCount = 0;
  data_->stringCount = 0;
}

void Server::log_ignored_client_commands(FILE* log, int frame) {
  if (!log || !data_) return;
  if (data_->commandCount > 0 || data_->unitCommandCount > 0 || data_->shapeCount > 0) {
    std::fprintf(log,
        "{\"stage\":\"jbwapi_client_commands_ignored\",\"revision\":\"%s\",\"frame\":%d,"
        "\"commands\":%d,\"unit_commands\":%d,\"shapes\":%d,\"policy\":\"no_handler_ignore\"}\n",
        revision, frame, data_->commandCount, data_->unitCommandCount, data_->shapeCount);
    std::fflush(log);
  }
}

}  // namespace jbwapi_server
