#pragma once
// Pure accumulate / flush policy for jbwapi_unit_commands_result lines.
// log_verbosity >= 1: callers emit per-frame immediately (no accumulator).
// log_verbosity == 0: accumulate counters; flush every kFlushPeriodFrames when
// there is activity, on reject/unsupported, or on match_end / rematch force.
#include <cstdint>

namespace unit_commands_result_log {

inline constexpr int kFlushPeriodFrames = 24;

struct Counters {
  int ingress = 0;
  int encoded = 0;
  int rejected = 0;
  int unsupported = 0;
  unsigned packets_submitted = 0;
  unsigned translate_rejects = 0;
  unsigned coords_patched = 0;
  int sentinel_filtered = 0;
  int deduped = 0;
  int rate_limited = 0;
  int select_groups = 0;
  // Latest sample metadata (not summed by Export-MatchReport).
  int dedup_window = 0;
  int hot_rate_limit = 0;
  int combat_dedup_window = 0;
  int combat_hot_rate_limit = 0;

  bool has_activity() const {
    return ingress > 0 || encoded > 0 || rejected > 0 || unsupported > 0
        || packets_submitted > 0 || translate_rejects > 0 || coords_patched > 0
        || sentinel_filtered > 0 || deduped > 0 || rate_limited > 0
        || select_groups > 0;
  }
};

inline void add_into(Counters& dst, const Counters& src) {
  dst.ingress += src.ingress;
  dst.encoded += src.encoded;
  dst.rejected += src.rejected;
  dst.unsupported += src.unsupported;
  dst.packets_submitted += src.packets_submitted;
  dst.translate_rejects += src.translate_rejects;
  dst.coords_patched += src.coords_patched;
  dst.sentinel_filtered += src.sentinel_filtered;
  dst.deduped += src.deduped;
  dst.rate_limited += src.rate_limited;
  dst.select_groups += src.select_groups;
  dst.dedup_window = src.dedup_window;
  dst.hot_rate_limit = src.hot_rate_limit;
  dst.combat_dedup_window = src.combat_dedup_window;
  dst.combat_hot_rate_limit = src.combat_hot_rate_limit;
}

// True when verbosity demands per-frame immediate emit (no batching).
inline bool emit_per_frame(int log_verbosity) { return log_verbosity >= 1; }

// Verbosity 0 flush decision after optional add of this frame's sample.
// force: match_end / rematch / frame_reset — flush any remainder.
// reject_or_unsupported: optional immediate flush when this frame had rejects.
inline bool should_flush_v0(const Counters& pending, int frame, bool force,
                            bool reject_or_unsupported) {
  if (!pending.has_activity()) return false;
  if (force) return true;
  if (reject_or_unsupported) return true;
  if (frame >= 0 && (frame % kFlushPeriodFrames) == 0) return true;
  return false;
}

struct Accumulator {
  Counters pending{};

  void reset() { pending = {}; }

  void add(const Counters& sample) { add_into(pending, sample); }

  // If a flush is warranted, copies pending into out, clears pending, returns true.
  bool try_flush(int frame, bool force, bool reject_or_unsupported, Counters& out) {
    if (!should_flush_v0(pending, frame, force, reject_or_unsupported)) return false;
    out = pending;
    pending = {};
    return true;
  }
};

}  // namespace unit_commands_result_log
