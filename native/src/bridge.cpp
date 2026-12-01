// Standalone JBWAPI server bridge (extracted from Pluto-Remastered-v2 regions1).
// Exclusive external-client mode: Snapshot fills shared GameData; no Pluto AIModule,
// openings, overlay, worker control, or bot UI.
#include <Windows.h>
#include <MinHook.h>
#include <BWAPI.h>
#include "scr_profile_13515_x86.h"
#include "scr_layout.h"
#include "snapshot.h"
#include "file_hash.h"
#include "session.h"
#include "native_fault.h"
#include "jbwapi_server.h"
#include "jbwapi_late_connect.h"
#include "jbwapi_unit_commands.h"
#include "unit_commands_result_log.h"
#include "commands.h"
#include "isattackframe_diag.h"
#include "bullets_diag.h"
#include "bullets_reader.h"
#include <array>
#include <cstdio>
#include <share.h>
#include <intrin.h>
#include <filesystem>
#include <memory>
#include <exception>
#include <stdexcept>
#include <vector>
#include <string>
#include <cstring>

namespace {
HMODULE bridge_module;
FILE* log_file;
DWORD (WINAPI* original_tick)();
jbwapi_server::Server external_server;
bool jbwapi_server_mode = false;
DWORD jbwapi_client_wait_ms = jbwapi_server::default_client_wait_ms;
bool jbwapi_leave_pending = false;
std::unique_ptr<Snapshot> snapshot;
int last_frame = -1;
bool failed = false;
bool match_ended = false;
bool speed_changed = false;
bool unsupported_session_reported = false;
bool allow_multiplayer = false;
bool allow_team = false;
unsigned submitted_packets = 0;
jbwapi_cmds::CommandDeduper command_deduper;
DWORD game_thread = 0;
int speed_ms = 0;
std::array<uint32_t, 7> saved_speed{}, saved_alt_speed{};
thread_local bool in_callback = false;

// bridge.ini [pluto] log_verbosity: 0=summary (default), 1=+stage detail,
// 2=+packet_hex / cmd_detail. log_max_kb caps bridge.log (0=unlimited).
int log_verbosity = 0;
long long log_max_bytes = 8 * 1024 * 1024;
std::filesystem::path log_directory;
std::filesystem::path log_path;
unit_commands_result_log::Accumulator unit_result_acc;

void maybe_rotate_log();

void emit_unit_commands_result(FILE* log, int frame,
                               const unit_commands_result_log::Counters& c) {
  if (!log) return;
  std::fprintf(log,
      "{\"stage\":\"jbwapi_unit_commands_result\",\"revision\":\"%s\",\"frame\":%d,"
      "\"ingress\":%d,\"encoded\":%d,\"rejected\":%d,\"unsupported\":%d,"
      "\"packets_submitted\":%u,\"translate_rejects\":%u,\"coords_patched\":%u,"
      "\"sentinel_filtered\":%d,\"deduped\":%d,\"rate_limited\":%d,"
      "\"select_groups\":%d,\"dedup_window\":%d,\"hot_rate_limit\":%d,"
      "\"combat_dedup_window\":%d,\"combat_hot_rate_limit\":%d}\n",
      jbwapi_server::revision, frame, c.ingress, c.encoded, c.rejected, c.unsupported,
      c.packets_submitted, c.translate_rejects, c.coords_patched, c.sentinel_filtered,
      c.deduped, c.rate_limited, c.select_groups, c.dedup_window, c.hot_rate_limit,
      c.combat_dedup_window, c.combat_hot_rate_limit);
  std::fflush(log);
  maybe_rotate_log();
}

// Flush any verbosity-0 accumulated unit_commands_result (match_end / rematch).
void flush_unit_commands_result_acc(int frame) {
  unit_commands_result_log::Counters out;
  if (!unit_result_acc.try_flush(frame, /*force=*/true, /*reject_or_unsupported=*/false, out))
    return;
  emit_unit_commands_result(log_file, frame, out);
}

void maybe_rotate_log() {
  if (!log_file || log_max_bytes <= 0 || log_path.empty()) return;
  const long long pos = _ftelli64(log_file);
  if (pos < 0 || pos < log_max_bytes) return;
  std::fflush(log_file);
  std::fclose(log_file);
  log_file = nullptr;
  isattackframe_diag::set_log(nullptr);
  bullets_diag::set_log(nullptr);
  bullets_reader::set_log(nullptr);
  const auto rotated = log_directory / "bridge.log.1";
  std::error_code ec;
  std::filesystem::remove(rotated, ec);
  std::filesystem::rename(log_path, rotated, ec);
  log_file = _wfsopen(log_path.c_str(), L"w", _SH_DENYNO);
  if (!log_file) return;
  isattackframe_diag::set_log(log_file);
  bullets_diag::set_log(log_file);
  bullets_reader::set_log(log_file);
  std::fprintf(log_file,
      "{\"stage\":\"log_rotated\",\"revision\":\"%s\",\"max_bytes\":%lld,\"previous\":\"bridge.log.1\"}\n",
      jbwapi_server::revision, static_cast<long long>(log_max_bytes));
  std::fflush(log_file);
}

void print_local(const std::vector<std::string>& lines) {
  for (const auto& line : lines)
    reinterpret_cast<void(__cdecl*)(const char*, uint32_t, uint32_t)>(scr::print_text())(line.c_str(), 16, 0);
}

Session read_session(uint32_t g) {
  Session session;
  session.multiplayer = scr::is_multiplayer() != 0;
  session.replay = scr::is_replay() != 0;
  session.custom_singleplayer = scr::read<uint8_t>(g + layout::Game::custom_singleplayer) == 1;
  session.game_type = scr::read<uint16_t>(scr::addr(0x1240e58) + 40);
  session.self = scr::local_player_id();
  for (unsigned i = 0; i < 8; ++i) {
    session.players[i] = scr::read<uint8_t>(scr::players() + i * layout::Player::size + layout::Player::player_type);
    for (unsigned j = 0; j < 8; ++j)
      session.alliances[i][j] = scr::read<uint8_t>(g + layout::Game::alliances + i * 12 + j);
  }
  return session;
}

void set_speed(int value) {
  if (value < 0 || scr::is_multiplayer()) return;
  if (!speed_changed) {
    std::memcpy(saved_speed.data(), reinterpret_cast<void*>(scr::addr(0xfc4d7c)), 28);
    std::memcpy(saved_alt_speed.data(), reinterpret_cast<void*>(scr::addr(0xfc4dac)), 28);
    speed_changed = true;
  }
  for (unsigned n = 0; n < 7; ++n) {
    *reinterpret_cast<uint32_t*>(scr::addr(0xfc4d7c) + n * 4) = static_cast<uint32_t>(value);
    *reinterpret_cast<uint32_t*>(scr::addr(0xfc4dac) + n * 4) = static_cast<uint32_t>(value) * 3;
  }
}

void restore_speed() {
  if (!speed_changed) return;
  std::memcpy(reinterpret_cast<void*>(scr::addr(0xfc4d7c)), saved_speed.data(), 28);
  std::memcpy(reinterpret_cast<void*>(scr::addr(0xfc4dac)), saved_alt_speed.data(), 28);
  speed_changed = false;
}

void finish_match(const char* reason = "unspecified") {
  if (last_frame < 0 || match_ended) return;
  match_ended = true;
  // Drain verbosity-0 accumulators so Export-MatchReport totals match exactly.
  flush_unit_commands_result_acc(last_frame);
  const bool won = scr::game() && snapshot &&
                   scr::read<uint8_t>(scr::game() + 58896 + snapshot->data->self) == 3;
  if (jbwapi_server_mode && external_server.running()) {
    external_server.note_match_end(won, log_file);
    // MatchEnd publish may apply one more ingress frame — drain again.
    flush_unit_commands_result_acc(last_frame);
    if (log_file) {
      std::fprintf(log_file,
          "{\"stage\":\"jbwapi_match_end_published\",\"revision\":\"%s\",\"reason\":\"%s\",\"winner\":%s}\n",
          jbwapi_server::revision, reason, won ? "true" : "false");
    }
  }
  restore_speed();
  command_deduper.reset();
  if (log_file) {
    std::fprintf(log_file, "{\"stage\":\"match_end\",\"frame\":%d,\"winner\":%s,\"packets_submitted\":%u}\n",
        last_frame, won ? "true" : "false", submitted_packets);
    std::fflush(log_file);
  }
}

void leave_now(int self) {
  if (!scr::is_multiplayer()) *reinterpret_cast<uint8_t*>(scr::game() + 58896 + self) = 1;
  *reinterpret_cast<uint8_t*>(scr::addr(0x121758d)) = 0;
  finish_match("leave");
}

void log_jbwapi_build_hold_state(BWAPI::GameData* d, FILE* log) {
  if (!d || !log || d->self < 0 || d->self >= 12) return;
  if (d->frameCount <= 0 || (d->frameCount % 24) != 0) return;
  // Summary mode: skip the per-worker tile dump (was a major log grower).
  if (log_verbosity < 1) return;
  const auto& me = d->players[d->self];
  const unsigned short tile_rgn =
      (d->mapWidth > 0 && d->mapHeight > 0) ? d->mapTileRegionId[0][0] : 65535;
  std::fprintf(log,
      "{\"stage\":\"jbwapi_build_hold_state\",\"revision\":\"%s\",\"frame\":%d,"
      "\"self\":%d,\"minerals\":%d,\"gas\":%d,\"supply_used\":%d,\"supply_total\":%d,"
      "\"regionCount\":%d,\"mapTileRegionId_0_0\":%u,\"region0_islandID\":%d}\n",
      jbwapi_server::revision, d->frameCount, d->self, me.minerals, me.gas,
      me.supplyUsed[2], me.supplyTotal[2],
      d->regionCount, static_cast<unsigned>(tile_rgn),
      d->regionCount > 0 ? d->regions[0].islandID : -1);
  if (log_verbosity < 2) {
    std::fflush(log);
    return;
  }
  unsigned workers = 0;
  for (int id = 0; id < 10000 && workers < 6; ++id) {
    const auto& u = d->units[id];
    if (!u.exists || u.player != d->self) continue;
    if (!(u.type == 64 || u.type == 7 || u.type == 41)) continue;
    ++workers;
    const int tx = u.positionX / 32, ty = u.positionY / 32;
    auto tile_bits = [&](int x, int y) {
      if (x < 0 || y < 0 || x >= d->mapWidth || y >= d->mapHeight)
        return std::string("\"oob\"");
      char buf[160];
      std::snprintf(buf, sizeof(buf),
          "{\"x\":%d,\"y\":%d,\"vis\":%s,\"exp\":%s,\"build\":%s,\"occ\":%s,\"creep\":%s}",
          x, y, d->isVisible[x][y] ? "true" : "false", d->isExplored[x][y] ? "true" : "false",
          d->isBuildable[x][y] ? "true" : "false", d->isOccupied[x][y] ? "true" : "false",
          d->hasCreep[x][y] ? "true" : "false");
      return std::string(buf);
    };
    std::string tiles = "[";
    for (int dy = 0; dy < 2; ++dy)
      for (int dx = 0; dx < 2; ++dx) {
        if (dx || dy) tiles += ',';
        tiles += tile_bits(tx + dx, ty + dy);
      }
    tiles += ']';
    std::fprintf(log,
        "{\"stage\":\"jbwapi_build_hold_worker\",\"revision\":\"%s\",\"frame\":%d,"
        "\"id\":%d,\"type\":%d,\"x\":%d,\"y\":%d,\"tile_x\":%d,\"tile_y\":%d,"
        "\"order\":%d,\"completed\":%s,\"idle\":%s,\"constructing\":%s,"
        "\"order_target\":%d,\"tiles\":%s}\n",
        jbwapi_server::revision, d->frameCount, id, u.type, u.positionX, u.positionY, tx, ty,
        u.order, u.isCompleted ? "true" : "false", u.isIdle ? "true" : "false",
        u.isConstructing ? "true" : "false", u.orderTarget, tiles.c_str());
  }
  std::fflush(log);
}

void apply_jbwapi_client_ingress(BWAPI::GameData* d, FILE* log, void*) {
  if (!d || !snapshot) return;
  if (d->commandCount < 0) d->commandCount = 0;
  if (d->commandCount > BWAPI::GameData::MAX_COMMANDS)
    d->commandCount = BWAPI::GameData::MAX_COMMANDS;
  if (d->unitCommandCount < 0) d->unitCommandCount = 0;
  if (d->unitCommandCount > BWAPI::GameData::MAX_UNIT_COMMANDS)
    d->unitCommandCount = BWAPI::GameData::MAX_UNIT_COMMANDS;
  if (d->stringCount < 0) d->stringCount = 0;
  if (d->stringCount > BWAPI::GameData::MAX_STRINGS)
    d->stringCount = BWAPI::GameData::MAX_STRINGS;
  for (int i = 0; i < d->commandCount; ++i) {
    const auto& c = d->commands[i];
    using CT = BWAPIC::CommandType::Enum;
    if ((c.type == CT::Printf || c.type == CT::SendText) && c.value1 >= 0 && c.value1 < d->stringCount) {
      const char* text = d->strings[c.value1];
      if (log) {
        std::fprintf(log,
            "{\"stage\":\"jbwapi_client_text\",\"frame\":%d,\"command_type\":\"%s\",\"text\":\"",
            d->frameCount, c.type == CT::Printf ? "Printf" : "SendText");
        for (size_t n = 0; n < sizeof(d->strings[0]) && text[n]; ++n) {
          const unsigned char ch = static_cast<unsigned char>(text[n]);
          if (ch == '\\' || ch == '"') std::fputc('\\', log);
          if (ch >= 32 && ch < 127) std::fputc(ch, log);
          else std::fprintf(log, "\\u%04x", ch);
        }
        std::fprintf(log, "\"}\n");
      }
      if (c.type == CT::Printf) print_local({text});
    } else if (c.type == CT::EnableFlag && c.value1 >= 0 && c.value1 < BWAPI::Flag::Max) {
      d->flags[c.value1] = true;
    } else if (c.type == CT::SetLocalSpeed) {
      set_speed(speed_ms);
    } else if (c.type == CT::LeaveGame) {
      jbwapi_leave_pending = true;
    } else if (c.type == CT::SetLatCom) {
      d->hasLatCom = c.value1 == 1;
    } else if (c.type == CT::SetGui) {
      d->hasGUI = c.value1 == 1;
    } else if (log) {
      std::fprintf(log, "{\"stage\":\"jbwapi_game_command\",\"frame\":%d,\"type\":%d,\"v1\":%d,\"v2\":%d}\n",
          d->frameCount, static_cast<int>(c.type), c.value1, c.value2);
    }
  }

  // Verbosity 0 may still need a periodic / forced flush with no new ingress.
  if (d->unitCommandCount <= 0) {
    if (log && !unit_commands_result_log::emit_per_frame(log_verbosity)) {
      unit_commands_result_log::Counters out;
      if (unit_result_acc.try_flush(d->frameCount, /*force=*/false,
                                   /*reject_or_unsupported=*/false, out))
        emit_unit_commands_result(log, d->frameCount, out);
    } else if (log) {
      std::fflush(log);
    }
    return;
  }

  const int self_race = d->self >= 0 && d->self < 12 ? d->players[d->self].race : 1;
  std::vector<jbwapi_cmds::Cmd> cmds;
  cmds.reserve(static_cast<size_t>(d->unitCommandCount));
  unsigned coords_patched = 0;
  unsigned sentinel_drop_logged = 0;
  for (int i = 0; i < d->unitCommandCount; ++i) {
    const auto& u = d->unitCommands[i];
    jbwapi_cmds::Cmd cmd;
    cmd.type = u.type.getID();
    cmd.unitIndex = u.unitIndex;
    cmd.targetIndex = u.targetIndex;
    cmd.x = u.x;
    cmd.y = u.y;
    cmd.extra = u.extra;
    cmd.selfRace = self_race;
    if (u.unitIndex >= 0 && u.unitIndex < 10000) {
      const auto& su = d->units[u.unitIndex];
      cmd.unitType = su.type;
      cmd.unitIdle = su.isIdle;
      cmd.unitOrder = su.order;
    }
    if (u.targetIndex >= 0 && u.targetIndex < 10000) {
      const auto& tu = d->units[u.targetIndex];
      cmd.targetType = tu.type;
      if (jbwapi_cmds::fill_target_position_if_sentinel(cmd, tu.positionX, tu.positionY))
        ++coords_patched;
    }
    // Observe+filter: log then keep in batch — encode_batch skips sentinel xy
    // that would become Remaster 0x60/0x61. Caps detail spam per frame.
    if (log && log_verbosity >= 2 && jbwapi_cmds::should_filter_sentinel_xy(cmd)
        && sentinel_drop_logged < 8) {
      ++sentinel_drop_logged;
      std::fprintf(log,
          "{\"stage\":\"jbwapi_sentinel_xy_drop\",\"revision\":\"%s\",\"frame\":%d,"
          "\"uct\":%d,\"unit\":%d,\"target\":%d,\"x\":%d,\"y\":%d,\"extra\":%d,"
          "\"unit_type\":%d,\"target_type\":%d}\n",
          jbwapi_server::revision, d->frameCount, cmd.type, cmd.unitIndex, cmd.targetIndex,
          cmd.x, cmd.y, cmd.extra, cmd.unitType, cmd.targetType);
    }
    cmds.push_back(cmd);
  }

  if (log && log_verbosity >= 2) {
    unsigned build_n = 0, move_n = 0, attack_n = 0;
    for (const auto& cmd : cmds) {
      const bool is_build = cmd.type == jbwapi_cmds::UCT::Build || cmd.type == jbwapi_cmds::UCT::Build_Addon;
      const bool is_move = cmd.type == jbwapi_cmds::UCT::Move || cmd.type == jbwapi_cmds::UCT::Right_Click_Position;
      const bool is_attack = cmd.type == jbwapi_cmds::UCT::Attack_Move || cmd.type == jbwapi_cmds::UCT::Attack_Unit;
      if (!is_build && !is_move && !is_attack) continue;
      if (is_build) ++build_n;
      else if (is_move) ++move_n;
      else ++attack_n;
      if ((is_build && build_n > 4) || (is_move && move_n > 4) || (is_attack && attack_n > 4)) continue;
      const char* kind = is_build ? "build" : (is_move ? "move" : "attack");
      std::fprintf(log,
          "{\"stage\":\"jbwapi_client_cmd_detail\",\"revision\":\"%s\",\"frame\":%d,"
          "\"uct\":%d,\"unit\":%d,\"target\":%d,\"x\":%d,\"y\":%d,\"extra\":%d,"
          "\"unit_type\":%d,\"target_type\":%d,\"kind\":\"%s\"}\n",
          jbwapi_server::revision, d->frameCount, cmd.type, cmd.unitIndex, cmd.targetIndex,
          cmd.x, cmd.y, cmd.extra, cmd.unitType, cmd.targetType, kind);
    }
  }

  std::vector<uint8_t> legacy;
  const auto enc = jbwapi_cmds::encode_batch(cmds.data(), static_cast<int>(cmds.size()), legacy,
      &command_deduper, d->frameCount);
  unsigned submitted = 0;
  unsigned translate_rejects = 0;
  if (!legacy.empty()) {
    try {
      int skipped_expired = 0;
      auto packets = translate_commands(legacy.data(), legacy.size(),
          [&](uint16_t id) { return snapshot->unit_handle(int(id) - 1); }, &skipped_expired);
      translate_rejects = static_cast<unsigned>(skipped_expired);
      const auto send = reinterpret_cast<void(__cdecl*)(const uint8_t*, size_t)>(scr::send_command());
      for (const auto& packet : packets) {
        send(packet.data(), packet.size());
        ++submitted;
        if (!log || log_verbosity < 2) continue;
        std::fprintf(log,
            "{\"command_frame\":%d,\"queued_frame\":%d,\"source\":\"jbwapi_client\",\"packet_hex\":\"",
            d->frameCount, d->frameCount);
        for (auto byte : packet) std::fprintf(log, "%02x", byte);
        std::fprintf(log, "\",\"submitted\":true}\n");
      }
      submitted_packets += submitted;
      if (log && skipped_expired > 0)
        std::fprintf(log,
            "{\"stage\":\"jbwapi_command_translate_skipped\",\"frame\":%d,\"skipped_expired\":%d,"
            "\"packets_kept\":%u}\n",
            d->frameCount, skipped_expired, submitted);
    } catch (const std::exception& e) {
      ++translate_rejects;
      if (log)
        std::fprintf(log, "{\"stage\":\"jbwapi_command_translate_rejected\",\"frame\":%d,\"what\":\"%s\"}\n",
            d->frameCount, e.what());
    }
  }
  if (log) {
    unit_commands_result_log::Counters sample;
    sample.ingress = d->unitCommandCount;
    sample.encoded = enc.encoded;
    sample.rejected = enc.rejected;
    sample.unsupported = enc.unsupported;
    sample.packets_submitted = submitted;
    sample.translate_rejects = translate_rejects;
    sample.coords_patched = coords_patched;
    sample.sentinel_filtered = enc.sentinel_filtered;
    sample.deduped = enc.deduped;
    sample.rate_limited = enc.rate_limited;
    sample.select_groups = enc.select_groups;
    sample.dedup_window = command_deduper.window_frames;
    sample.hot_rate_limit = command_deduper.hot_rate_limit_frames;
    sample.combat_dedup_window = command_deduper.combat_window_frames;
    sample.combat_hot_rate_limit = command_deduper.combat_hot_rate_limit_frames;

    // Verbosity ≥1: per-frame immediate emit (unchanged cadence).
    // Verbosity 0: accumulate; flush every 24f / on reject|unsupported.
    if (unit_commands_result_log::emit_per_frame(log_verbosity)) {
      emit_unit_commands_result(log, d->frameCount, sample);
    } else {
      unit_result_acc.add(sample);
      unit_commands_result_log::Counters out;
      const bool reject_now = sample.rejected > 0 || sample.unsupported > 0;
      if (unit_result_acc.try_flush(d->frameCount, /*force=*/false, reject_now, out))
        emit_unit_commands_result(log, d->frameCount, out);
    }
  }
}

void update_frame() {
  if ((scr::is_multiplayer() && !allow_multiplayer) || scr::is_replay()) return;
  const auto g = scr::game();
  if (!g || scr::local_player_id() >= 8) return;
  const auto frame = static_cast<int>(scr::read<uint32_t>(g + 332));
  native_fault::frame(frame);

  if (frame < last_frame) {
    finish_match("frame_reset");  // also force-flushes unit_result_acc
    snapshot.reset();
    last_frame = -1;
    match_ended = false;
    submitted_packets = 0;
    command_deduper.reset();
    unit_result_acc.reset();
    bullets_reader::reset_match_cache();
    // Rematch in the same SCR process: reset pipe accept / game-table
    // discoverability so PurpleWave can reattach before MatchStart.
    if (jbwapi_server_mode && external_server.running())
      external_server.prepare_rematch(log_file);
  }
  if (match_ended) return;
  if (frame == last_frame) return;

  const auto session = read_session(g);
  if (last_frame >= 0 && !allow_team && session_has_local_ally(session)) {
    print_local({u8"JBWAPI bridge stopped: a local ally appeared.",
        u8"Use a 1v1 lobby for the external client."});
    if (log_file) {
      std::fprintf(log_file, "{\"stage\":\"ai_stopped\",\"reason\":\"local_alliance_changed\",\"frame\":%d}\n", frame);
    }
    finish_match("local_alliance_changed");
    return;
  }

  if (last_frame < 0) {
    if (const auto reason = session_rejection(session, allow_multiplayer, false, allow_team)) {
      if (!unsupported_session_reported) {
        if (log_file) {
          std::fprintf(log_file,
              "{\"stage\":\"session_skipped\",\"reason\":\"%s\",\"game_type\":%u,\"game_type_name\":\"%s\","
              "\"self\":%u,\"multiplayer\":%s,\"multiplayer_enabled\":%s,\"player_types\":[",
              reason, session.game_type, session_game_type(session.game_type), session.self,
              session.multiplayer ? "true" : "false", allow_multiplayer ? "true" : "false");
          for (unsigned i = 0; i < 8; ++i) std::fprintf(log_file, "%s%u", i ? "," : "", session.players[i]);
          std::fprintf(log_file, "]}\n");
          std::fflush(log_file);
        }
        unsupported_session_reported = true;
        print_local({std::string("Session skipped: ") + reason});
      }
      return;
    }
    unsupported_session_reported = false;
    if (log_file) {
      std::fprintf(log_file,
          "{\"stage\":\"session_accepted\",\"multiplayer\":%s,\"self\":%u,\"game_type\":%u,\"participants\":%u,"
          "\"jbwapi_server\":true}\n",
          session.multiplayer ? "true" : "false", session.self, session.game_type,
          session_participant_count(session));
    }
  }

  native_fault::phase(native_fault::Phase::snapshot);
  if (!snapshot) {
    if (!external_server.game_data())
      throw std::runtime_error("JBWAPI server GameData mapping missing");
    // Rematch path calls snapshot.reset() but the shared-memory GameData
    // survives. Zero it before first-fill so prior match starts/units/tiles
    // cannot leak into BWEM / JBWAPI (live: 3rd rematch BWEM Asserter).
    std::memset(external_server.game_data(), 0, sizeof(BWAPI::GameData));
    if (log_file) {
      std::fprintf(log_file,
          "{\"stage\":\"jbwapi_rematch_gamedata_clear\",\"revision\":\"%s\"}\n",
          jbwapi_server::revision);
      std::fflush(log_file);
    }
    snapshot = std::make_unique<Snapshot>(external_server.game_data());
  }
  snapshot->ally_as_neutral = false;
  // In-game late connect (frame>0) is two rounds:
  //   Round 1 (!pipe_code_detected): publish handshake only — do NOT reissue
  //     MatchStart (Client::connect would consume it and clear needs → next
  //     frame gets 3s without onStart).
  //   Round 2 (pipe_code_detected && needs): reissue first-frame Snapshot so
  //     JBWAPI gets MatchStart + map/starts + UnitDiscover/Create at 30s.
  // Menu-early connect (last_frame < 0) keeps the natural first=true path.
  const bool late_match_start =
      external_server.running() && external_server.ready_for_late_match_start(last_frame);
  if (late_match_start) {
    snapshot->reset_unit_history_for_match_start();
    if (log_file) {
      std::fprintf(log_file,
          "{\"stage\":\"jbwapi_late_connect_match_start\",\"revision\":\"%s\",\"frame\":%d,"
          "\"last_frame\":%d,\"pipe_code_detected\":true}\n",
          jbwapi_server::revision, frame, last_frame);
      std::fflush(log_file);
    }
  } else if (external_server.running() &&
             jbwapi_late_connect::is_late_connect_handshake_round(
                 external_server.client_needs_match_start(),
                 external_server.pipe_code_detected(), last_frame) &&
             log_file) {
    std::fprintf(log_file,
        "{\"stage\":\"jbwapi_late_connect_handshake\",\"revision\":\"%s\",\"frame\":%d,"
        "\"last_frame\":%d,\"pipe_code_detected\":false}\n",
        jbwapi_server::revision, frame, last_frame);
    std::fflush(log_file);
  }
  if (!snapshot->update(last_frame < 0 || late_match_start)) return;

  if (last_frame < 0) {
    if (log_file) {
      std::fprintf(log_file, "{\"stage\":\"jbwapi_server_skip_pluto\",\"revision\":\"%s\",\"frame\":%d}\n",
          jbwapi_server::revision, snapshot->data->frameCount);
      std::fflush(log_file);
    }
  }

  if (external_server.running()) {
    log_jbwapi_build_hold_state(snapshot->data, log_file);
    external_server.publish_frame(log_file);
    if (jbwapi_leave_pending) {
      jbwapi_leave_pending = false;
      leave_now(snapshot->data->self);
    }
  }

  auto& d = *snapshot->data;
  // Heartbeat once per second (and first frames). Avoids per-frame growth.
  if (frame < 3 || frame % 24 == 0) {
    if (log_file) {
      std::fprintf(log_file,
          "{\"frame\":%d,\"delta\":%d,\"map_width\":%d,\"map_height\":%d,\"self\":%d,\"race\":%d,"
          "\"minerals\":%d,\"initial_units\":%d,\"events\":%d,\"packets_submitted\":%u,\"jbwapi_server\":true}\n",
          frame, frame - last_frame, d.mapWidth, d.mapHeight, d.self, d.players[d.self].race,
          d.players[d.self].minerals, d.initialUnitCount, d.eventCount, submitted_packets);
      std::fflush(log_file);
    }
    maybe_rotate_log();
  }
  last_frame = frame;
}

void guarded_frame_cpp(bool frame) {
  try {
    if (last_frame >= 0 && !scr::read<uint8_t>(scr::addr(0x121758d))) finish_match();
    // Rematch menu: after match_end, in-game frame sites often stop firing.
    // Still accept + complete service_menu handshake on non-frame ticks while
    // !connected so rematch_prepare sees connected=true (not mid-match late
    // connect with a 3s onStart budget).
    const bool oog_or_ended = (last_frame < 0 || match_ended);
    if (external_server.running() &&
        jbwapi_late_connect::should_service_menu_on_tick(
            frame, external_server.connected(), oog_or_ended)) {
      external_server.service_menu(log_file);
    }
    if (frame) update_frame();
  } catch (const std::exception& e) {
    failed = true;
    restore_speed();
    if (log_file) {
      std::fprintf(log_file, "C++ failure: %s\n", e.what());
      std::fflush(log_file);
    }
  }
}

LONG diagnose(EXCEPTION_POINTERS* p) {
  failed = true;
  restore_speed();
  if (log_file) {
    DWORD code = 0;
    void* address = nullptr;
    ULONG_PTR access = 0;
    ULONG_PTR target = 0;
    if (p && p->ExceptionRecord) {
      code = p->ExceptionRecord->ExceptionCode;
      address = p->ExceptionRecord->ExceptionAddress;
      if (p->ExceptionRecord->NumberParameters >= 1)
        access = p->ExceptionRecord->ExceptionInformation[0];
      if (p->ExceptionRecord->NumberParameters >= 2)
        target = p->ExceptionRecord->ExceptionInformation[1];
    }
    std::fprintf(log_file,
        "{\"failure\":\"bridge_exception\",\"code\":%lu,\"address\":\"%p\",\"access\":%lu,\"target\":\"%08lx\"}\n",
        code, address, static_cast<unsigned long>(access), static_cast<unsigned long>(target));
    std::fflush(log_file);
  }
  return EXCEPTION_EXECUTE_HANDLER;
}

void guarded_frame(bool frame) {
  __try {
    guarded_frame_cpp(frame);
  } __except (diagnose(GetExceptionInformation())) {
  }
}

DWORD WINAPI tick_hook() {
  const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
  const bool frame = caller == scr::addr(0x76e02f) || caller == scr::addr(0x77d112);
  if (!failed && !in_callback && (frame || (game_thread && game_thread == GetCurrentThreadId()))) {
    if (frame) game_thread = GetCurrentThreadId();
    const auto previous = native_fault::phase(native_fault::Phase::frame_dispatch);
    in_callback = true;
    guarded_frame(frame);
    in_callback = false;
    native_fault::phase(previous);
  }
  const auto previous = native_fault::phase(native_fault::Phase::original_tick);
  const auto value = original_tick();
  native_fault::phase(previous);
  return value;
}

DWORD WINAPI initialize(void*) {
  wchar_t own_path[32768]{};
  GetModuleFileNameW(bridge_module, own_path, 32768);
  const auto directory = std::filesystem::path(own_path).parent_path();
  speed_ms = GetPrivateProfileIntW(L"pluto", L"speed_ms", 0, (directory / L"bridge.ini").c_str());
  // Standalone extract is always JBWAPI server mode. bridge.ini may still force-enable
  // or tune wait; omit jbwapi_server=0 (unsupported — this DLL has no Pluto path).
  jbwapi_server_mode = true;
  if (GetPrivateProfileIntW(L"pluto", L"jbwapi_server", 1, (directory / L"bridge.ini").c_str()) == 0) {
    // Keep running as server; log the ignored disable request.
  }
  jbwapi_client_wait_ms = static_cast<DWORD>(GetPrivateProfileIntW(L"pluto", L"jbwapi_client_wait_ms",
      static_cast<int>(jbwapi_server::default_client_wait_ms), (directory / L"bridge.ini").c_str()));
  allow_multiplayer = GetPrivateProfileIntW(L"pluto", L"multiplayer", 1, (directory / L"bridge.ini").c_str()) == 1;
  allow_team = GetPrivateProfileIntW(L"pluto", L"team", 0, (directory / L"bridge.ini").c_str()) == 1;
  if (speed_ms > 1000) speed_ms = 1000;

  const auto ini = directory / L"bridge.ini";
  log_verbosity = GetPrivateProfileIntW(L"pluto", L"log_verbosity", 0, ini.c_str());
  if (log_verbosity < 0) log_verbosity = 0;
  if (log_verbosity > 2) log_verbosity = 2;
  external_server.set_log_verbosity(log_verbosity);
  const int log_max_kb = GetPrivateProfileIntW(L"pluto", L"log_max_kb", 8192, ini.c_str());
  log_max_bytes = log_max_kb <= 0 ? 0 : static_cast<long long>(log_max_kb) * 1024LL;
  const int dedup_frames = GetPrivateProfileIntW(L"pluto", L"dedup_window_frames",
      jbwapi_cmds::kDefaultDedupFrames, ini.c_str());
  const int hot_rate = GetPrivateProfileIntW(L"pluto", L"hot_rate_limit_frames",
      jbwapi_cmds::kDefaultHotRateLimitFrames, ini.c_str());
  const int combat_dedup = GetPrivateProfileIntW(L"pluto", L"combat_dedup_window_frames",
      jbwapi_cmds::kDefaultCombatDedupFrames, ini.c_str());
  const int combat_hot = GetPrivateProfileIntW(L"pluto", L"combat_hot_rate_limit_frames",
      jbwapi_cmds::kDefaultCombatHotRateLimitFrames, ini.c_str());
  command_deduper.window_frames = dedup_frames < 0 ? 0 : dedup_frames;
  command_deduper.hot_rate_limit_frames = hot_rate < 0 ? 0 : hot_rate;
  command_deduper.combat_window_frames = combat_dedup < 0 ? 0 : combat_dedup;
  command_deduper.combat_hot_rate_limit_frames = combat_hot < 0 ? 0 : combat_hot;

  log_directory = directory;
  log_path = directory / "bridge.log";
  log_file = _wfsopen(log_path.c_str(), L"w", _SH_DENYNO);
  if (!log_file) return 1;
  isattackframe_diag::set_log(log_file);
  bullets_diag::set_log(log_file);
  bullets_reader::set_log(log_file);
  if (log_file) {
    std::fprintf(log_file,
        "{\"stage\":\"initializing\",\"pid\":%lu,\"mode\":\"jbwapi_server\",\"revision\":\"%s\","
        "\"extract\":\"standalone_native\",\"log_verbosity\":%d,\"log_max_kb\":%d,"
        "\"dedup_window_frames\":%d,\"hot_rate_limit_frames\":%d,"
        "\"combat_dedup_window_frames\":%d,\"combat_hot_rate_limit_frames\":%d,"
        "\"allow_multiplayer\":%s,\"allow_team\":%s,"
        "\"isattackframe_diag\":%s,\"bullets_diag\":%s}\n",
        GetCurrentProcessId(), jbwapi_server::revision, log_verbosity,
        log_max_kb, command_deduper.window_frames, command_deduper.hot_rate_limit_frames,
        command_deduper.combat_window_frames, command_deduper.combat_hot_rate_limit_frames,
        allow_multiplayer ? "true" : "false", allow_team ? "true" : "false",
        isattackframe_diag::enabled() ? "true" : "false",
        bullets_diag::enabled() ? "true" : "false");
    std::fflush(log_file);
  }

  try {
    if (GetPrivateProfileIntW(L"pluto", L"jbwapi_server", 1, (directory / L"bridge.ini").c_str()) == 0) {
      if (log_file) {
        std::fprintf(log_file,
            "{\"stage\":\"jbwapi_server_forced\",\"revision\":\"%s\",\"note\":\"standalone DLL ignores jbwapi_server=0\"}\n",
            jbwapi_server::revision);
      }
    }
    wchar_t executable[32768]{};
    GetModuleFileNameW(nullptr, executable, 32768);
    if (file_sha256(executable) != scr_sha256)
      throw std::runtime_error("Unsupported StarCraft executable SHA-256");

    jbwapi_server::Config sc;
    sc.enabled = true;
    sc.client_wait_ms = jbwapi_client_wait_ms;
    external_server.set_client_ingress_handler(&apply_jbwapi_client_ingress, nullptr);
    if (!external_server.start(sc, log_file))
      throw std::runtime_error("Failed to start JBWAPI shared-memory server");
  } catch (const std::exception& e) {
    if (log_file) {
      std::fprintf(log_file, "Initialization rejected: %s\n", e.what());
      std::fflush(log_file);
    }
    return 2;
  }

  const auto target = scr::read<uintptr_t>(scr::addr(0xdd01c4));
  const auto expected = reinterpret_cast<uintptr_t>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetTickCount"));
  if (log_file) {
    std::fprintf(log_file, "{\"timing_import\":\"%p\",\"winapi\":\"%p\"}\n",
        reinterpret_cast<void*>(target), reinterpret_cast<void*>(expected));
  }
  auto result = MH_Initialize();
  auto log_step = [&](const char* step) {
    if (!log_file) return;
    std::fprintf(log_file, "{\"stage\":\"hook_step\",\"step\":\"%s\",\"status\":\"%s\"}\n",
        step, MH_StatusToString(result));
    std::fflush(log_file);
  };
  log_step("library_initialize");
  if (result == MH_OK) {
    result = MH_CreateHook(reinterpret_cast<void*>(expected), &tick_hook, reinterpret_cast<void**>(&original_tick));
    log_step("timing_create");
  }
  if (result == MH_OK) {
    result = MH_EnableHook(reinterpret_cast<void*>(expected));
    log_step("timing_enable");
  }
  if (log_file) {
    std::fprintf(log_file, "{\"stage\":\"hook_install\",\"result\":\"%s\"}\n", MH_StatusToString(result));
    std::fflush(log_file);
  }
  return result == MH_OK ? 0 : 3;
}
}  // namespace

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    bridge_module = module;
    DisableThreadLibraryCalls(module);
    HANDLE thread = CreateThread(nullptr, 0, initialize, nullptr, 0, nullptr);
    if (!thread) return FALSE;
    CloseHandle(thread);
  }
  return TRUE;
}
