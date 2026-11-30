// Contract: verbosity-0 accumulate / periodic flush / match_end flush for
// jbwapi_unit_commands_result. Header-only; no SCR / Windows.
#include "unit_commands_result_log.h"
#include <cstdio>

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
void expect_eq(int got, int want, const char* name) {
  if (got != want) {
    std::printf("FAIL %s got=%d want=%d\n", name, got, want);
    ++failures;
  } else {
    std::printf("OK %s=%d\n", name, got);
  }
}
}  // namespace

using namespace unit_commands_result_log;

static Counters sample(int ingress, int encoded = 0, unsigned packets = 0,
                       int rejected = 0, int unsupported = 0) {
  Counters c;
  c.ingress = ingress;
  c.encoded = encoded;
  c.packets_submitted = packets;
  c.rejected = rejected;
  c.unsupported = unsupported;
  c.dedup_window = 48;
  c.hot_rate_limit = 24;
  return c;
}

static void test_emit_per_frame_verbosity() {
  expect(!emit_per_frame(0), "v0 batches");
  expect(emit_per_frame(1), "v1 immediate");
  expect(emit_per_frame(2), "v2 immediate");
}

static void test_accumulate_periodic_flush() {
  Accumulator acc;
  Counters out;

  // Frames 1–23: accumulate, no flush (not period boundary).
  for (int f = 1; f <= 23; ++f) {
    acc.add(sample(2, 1, 1));
    expect(!acc.try_flush(f, false, false, out), "no flush mid-period");
  }
  expect_eq(acc.pending.ingress, 46, "pending ingress frames 1-23");
  expect_eq(acc.pending.packets_submitted, 23, "pending packets frames 1-23");

  // Frame 24: periodic flush with activity.
  acc.add(sample(4, 2, 2));
  expect(acc.try_flush(24, false, false, out), "flush at frame%24==0");
  expect_eq(out.ingress, 50, "flushed ingress sum");
  expect_eq(out.encoded, 25, "flushed encoded sum");
  expect_eq(static_cast<int>(out.packets_submitted), 25, "flushed packets sum");
  expect(!acc.pending.has_activity(), "pending cleared after flush");

  // Empty period: no flush even at boundary.
  expect(!acc.try_flush(48, false, false, out), "no flush without activity");
}

static void test_no_flush_without_activity_mid_period() {
  Accumulator acc;
  Counters out;
  expect(!should_flush_v0(acc.pending, 12, false, false), "empty mid");
  expect(!should_flush_v0(acc.pending, 24, false, false), "empty at boundary");
  expect(!should_flush_v0(acc.pending, 24, true, false), "empty force still no");
}

static void test_immediate_reject_unsupported() {
  Accumulator acc;
  Counters out;
  acc.add(sample(3, 1, 1));
  acc.add(sample(1, 0, 0, /*rejected=*/2, /*unsupported=*/0));
  expect(acc.try_flush(7, false, /*reject_or_unsupported=*/true, out),
         "immediate flush on rejected");
  expect_eq(out.ingress, 4, "reject flush includes prior");
  expect_eq(out.rejected, 2, "reject count");
  expect(!acc.pending.has_activity(), "cleared after reject flush");

  acc.add(sample(5, 1, 1, 0, /*unsupported=*/1));
  expect(acc.try_flush(9, false, true, out), "immediate flush on unsupported");
  expect_eq(out.unsupported, 1, "unsupported count");
}

static void test_match_end_force_flush() {
  Accumulator acc;
  Counters out;
  acc.add(sample(10, 4, 3));
  acc.add(sample(6, 2, 1));
  // Not on period boundary and no reject → no periodic flush.
  expect(!acc.try_flush(30, false, false, out), "no flush before match_end");
  expect(acc.try_flush(30, /*force=*/true, false, out), "match_end force flush");
  expect_eq(out.ingress, 16, "match_end ingress total");
  expect_eq(static_cast<int>(out.packets_submitted), 4, "match_end packets total");
  expect(!acc.pending.has_activity(), "cleared after match_end");

  // Second force with empty pending is a no-op (idempotent rematch).
  expect(!acc.try_flush(0, true, false, out), "second force empty");
}

static void test_totals_match_per_frame_sum() {
  // Simulate v0 batching vs summing per-frame samples — totals must match.
  Accumulator acc;
  int sum_ingress = 0;
  unsigned sum_packets = 0;
  int flushes = 0;
  int flushed_ingress = 0;
  unsigned flushed_packets = 0;

  for (int f = 1; f <= 50; ++f) {
    const int ing = (f % 3 == 0) ? 0 : (1 + (f % 5));
    if (ing == 0) {
      Counters out;
      if (acc.try_flush(f, false, false, out)) {
        ++flushes;
        flushed_ingress += out.ingress;
        flushed_packets += out.packets_submitted;
      }
      continue;
    }
    const auto s = sample(ing, ing, static_cast<unsigned>(ing));
    sum_ingress += s.ingress;
    sum_packets += s.packets_submitted;
    acc.add(s);
    Counters out;
    if (acc.try_flush(f, false, false, out)) {
      ++flushes;
      flushed_ingress += out.ingress;
      flushed_packets += out.packets_submitted;
    }
  }
  // Drain remainder as match_end would.
  Counters out;
  if (acc.try_flush(50, true, false, out)) {
    ++flushes;
    flushed_ingress += out.ingress;
    flushed_packets += out.packets_submitted;
  }

  expect(flushes >= 2, "several flushes over 50 frames");
  expect_eq(flushed_ingress, sum_ingress, "batched ingress == per-frame sum");
  expect_eq(static_cast<int>(flushed_packets), static_cast<int>(sum_packets),
            "batched packets == per-frame sum");
}

static void test_window_metadata_from_latest() {
  Accumulator acc;
  Counters a = sample(1, 1, 1);
  a.dedup_window = 48;
  a.combat_dedup_window = 6;
  Counters b = sample(2, 1, 1);
  b.dedup_window = 12;
  b.combat_dedup_window = 2;
  acc.add(a);
  acc.add(b);
  Counters out;
  expect(acc.try_flush(24, false, false, out), "flush with metadata");
  expect_eq(out.dedup_window, 12, "latest dedup_window");
  expect_eq(out.combat_dedup_window, 2, "latest combat_dedup_window");
  expect_eq(out.ingress, 3, "ingress still summed");
}

int main() {
  test_emit_per_frame_verbosity();
  test_accumulate_periodic_flush();
  test_no_flush_without_activity_mid_period();
  test_immediate_reject_unsupported();
  test_match_end_force_flush();
  test_totals_match_per_frame_sum();
  test_window_metadata_from_latest();
  if (failures) {
    std::printf("FAILED %d\n", failures);
    return 1;
  }
  std::printf("PASS unit_commands_result_log_test\n");
  return 0;
}
