#pragma once
// jbwapi_server_v2: classic BWAPI shared-memory + named-pipe server surfaces for
// an exclusive external JBWAPI client (PurpleWave AI / Connection Probe).
// Reuses Snapshot's GameData fill; does not host Pluto's AIModule.
// After frame ACK, client unit/game commands are applied via an optional
// ingress handler (bridge → SCR packets). Handler unset ⇒ log+clear only.
#include "jbwapi_late_connect.h"
#include <BWAPI/Client/GameData.h>
#include <BWAPI/Client/GameTable.h>
#include <Windows.h>
#include <cstdint>

namespace jbwapi_server {

// v2_rc18_log_summary: verbosity 0 gates client_commands_apply and batches
// unit_commands_result (accumulate + flush every 24f / match_end). Retains
// rc17 idle worker reengage, rc16 late connect, rc15 rematch menu.
inline constexpr const char* revision = "jbwapi_server_v2_rc18_log_summary";
// Classic BWAPI Server.cpp uses PIPE_TIMEOUT=3000 for CreateNamedPipe; client
// frame-done waits use the same order of magnitude so a killed Probe cannot
// freeze the SCR game thread indefinitely. This is a disconnect fail policy,
// not a redefinition of normal BWAPI frame semantics while the client responds.
inline constexpr DWORD default_client_wait_ms = 3000;
// First MatchStart-containing frame (or first frame_done after connect) may
// spend many seconds in client onStart / BWEM init before ACK.
// Alias name used in logs / docs: first_frame_wait_ms.
inline constexpr DWORD first_frame_client_wait_ms = 30000;
inline constexpr DWORD first_frame_wait_ms = first_frame_client_wait_ms;

// Called after client frame-done ACK, before ingress clear. May read
// commandCount / unitCommandCount / strings and submit SCR packets.
// Must not clear ingress (Server clears after). nullptr = ignore policy.
using ClientIngressHandler = void (*)(BWAPI::GameData* data, FILE* log, void* user);

// JBWAPI d6003b0 Client.java wire sizes (RandomAccessFile):
//   server -> client : writeByte/readByte path consumes 1 byte per code
//   client -> server : writeByte(1) sends exactly 1 byte
// Classic BWAPI Client.cpp / Server.cpp use sizeof(int)==4 both ways.
// Default pre-detect write size is 1-byte (PurpleWave-safe). C++ BWAPIClient
// tolerates a short first read into an int; the first ACK message length
// locks the session to 1 or 4 bytes without manual config.
inline constexpr DWORD default_pipe_code_bytes = 1;
inline constexpr DWORD cpp_pipe_code_bytes = 4;
// Back-compat alias for callers that still expect this name as the JBWAPI default.
inline constexpr DWORD pipe_code_bytes = default_pipe_code_bytes;

struct Config {
  bool enabled = false;
  DWORD client_wait_ms = default_client_wait_ms;
};

// Wraparound-safe elapsed ms since GetTickCount() start (DWORD modular subtract).
inline DWORD elapsed_ms(DWORD start_tick) {
  return GetTickCount() - start_tick;
}

class Server {
public:
  Server() = default;
  ~Server();
  Server(const Server&) = delete;
  Server& operator=(const Server&) = delete;

  // Creates game-list mapping, per-PID GameData mapping, and named pipe.
  // Claims a game-list slot only after mapping+pipe are ready. On failure
  // tears down only owned resources and does not leave a published row.
  bool start(const Config& config, FILE* log);
  void stop();

  bool enabled() const { return config_.enabled; }
  bool running() const { return running_; }
  bool connected() const { return connected_; }
  BWAPI::GameData* game_data() const { return data_; }
  DWORD server_pid() const { return server_pid_; }
  int game_table_index() const { return game_table_index_; }
  DWORD client_wait_ms() const { return config_.client_wait_ms; }
  // Active wire size for this connected client (1 until first ACK detects 4).
  DWORD pipe_code_bytes() const { return pipe_code_bytes_; }
  // True after the first successful frame_done ACK locks 1- or 4-byte wire size.
  // Bridge uses this for late-connect round 2 (MatchStart only after handshake).
  bool pipe_code_detected() const { return pipe_code_detected_; }

  // Round-2 gate: needs MatchStart, handshake done, match already advanced.
  // See jbwapi_late_connect::ready_for_late_match_start.
  bool ready_for_late_match_start(int last_frame) const {
    return jbwapi_late_connect::ready_for_late_match_start(
        client_needs_match_start_, pipe_code_detected_, last_frame);
  }

  // Menu / out-of-match: keepalive + non-blocking accept. Never blocks the
  // game thread waiting for a client frame.
  void service_menu(FILE* log);

  // After Snapshot::update filled shared GameData: if connected, signal frame
  // ready and wait for client frame-done (with timeout). Returns false if the
  // wait failed (client dropped); caller should keep running the match.
  bool publish_frame(FILE* log);

  // Match ended while a client may still be attached: emit MatchEnd into the
  // shared buffer (caller sets fields), then one publish_frame if connected.
  // Always leaves isInGame=false afterward so menu/reconnect accept works.
  void note_match_end(bool winner, FILE* log);

  // Between matches / on SCR frame counter reset: keepalive, clear stale
  // in-game flags, and if still disconnected run service_menu (accept +
  // handshake) so a restarted PurpleWave can claim the pipe before MatchStart.
  void prepare_rematch(FILE* log);

  // Drop client connection; game table row stays reserved for this PID.
  // After DisconnectNamedPipe the next PIPE_NOWAIT ConnectNamedPipe returns
  // TRUE meaning "available" — that must NOT set connected_ (see check).
  void disconnect_client(FILE* log, const char* reason);

  // True from client connect until a MatchStart-containing frame is ACKed.
  // In-game late connect: round 1 (handshake) keeps this true; round 2
  // (ready_for_late_match_start) reissues MatchStart then clears on ACK.
  // Early menu connect (last_frame < 0) still uses natural first=true.
  bool client_needs_match_start() const { return client_needs_match_start_; }

  // Register bridge applicator for match-frame client commands. Menu frames
  // never invoke the handler (out of game). Pass nullptr to restore ignore.
  void set_client_ingress_handler(ClientIngressHandler handler, void* user = nullptr);

  // bridge.ini log_verbosity: gates jbwapi_client_commands_apply (emit only
  // when >= 1). Default 0 matches bridge summary mode.
  void set_log_verbosity(int verbosity) {
    log_verbosity_ = verbosity < 0 ? 0 : (verbosity > 2 ? 2 : verbosity);
  }
  int log_verbosity() const { return log_verbosity_; }

  // Clear client command / shape / string ingress after apply or ignore.
  void clear_client_ingress();

  // Log ingress counts when no handler is registered (ignore policy).
  void log_ignored_client_commands(FILE* log, int frame);

  // Test seam: wait for expected pipe code with overall deadline.
  bool read_frame_code_for_test(int expected, DWORD timeout_ms, FILE* log, const char* stage) {
    return read_frame_code(expected, timeout_ms, log, stage);
  }
  bool write_frame_code_for_test(int code) { return write_frame_code(code); }
  ClientIngressHandler ingress_handler_for_test() const { return ingress_handler_; }

private:
  Config config_{};
  bool running_ = false;
  bool connected_ = false;
  bool table_slot_published_ = false;
  // True from client connect until the next frame_done wait completes/fails.
  bool first_frame_done_pending_ = false;
  // True from client connect until a MatchStart frame is successfully published.
  bool client_needs_match_start_ = false;
  // Per-connection wire size; resets to default_pipe_code_bytes on disconnect.
  DWORD pipe_code_bytes_ = default_pipe_code_bytes;
  bool pipe_code_detected_ = false;
  DWORD server_pid_ = 0;
  int game_table_index_ = -1;
  HANDLE game_table_mapping_ = nullptr;
  HANDLE game_data_mapping_ = nullptr;
  HANDLE pipe_ = INVALID_HANDLE_VALUE;
  BWAPI::GameTable* game_table_ = nullptr;
  BWAPI::GameData* data_ = nullptr;
  ClientIngressHandler ingress_handler_ = nullptr;
  void* ingress_user_ = nullptr;
  int log_verbosity_ = 0;

  void update_keepalive();
  void check_for_connections(FILE* log);
  void set_pipe_wait(bool wait);
  bool write_frame_code(int code);
  bool read_frame_code(int expected, DWORD timeout_ms, FILE* log, const char* stage);
  bool frame_has_match_start() const;
  DWORD frame_done_wait_ms(bool first_frame_done_pending, bool has_match_start,
                           bool client_needs_match_start) const;
  void clear_game_table_row();
  int find_table_slot(FILE* log);  // own / empty / dead-stale only; -1 if none
  static bool process_alive(DWORD pid);
};

}  // namespace jbwapi_server
