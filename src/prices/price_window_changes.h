#pragma once

#include "price_series_store.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>

// Price changes over fixed windows, calculated from the node's own candles.
//
// A market row's 1h, 24h, 7d and 30d changes otherwise come from one
// provider. When that provider is down the row is missing and a wallet shows
// nothing, although the candle store holds everything needed. These are the
// same figures from stored closes, so every wallet shows the same number and
// none depends on the market provider.
//
// The rule is deliberately strict, so a figure is either honestly labelled or
// absent:
//   - the newest usable candle must be no older than `max_latest_age_ms` and
//     not in the future;
//   - the baseline is the candle nearest to (newest - window), and it must
//     lie within `tolerance_ms` of that instant. A gap in the series near the
//     start of the window therefore gives no figure, never a figure for a
//     different window;
//   - closes must be finite and positive.
// Pure, allocation-free and guest-safe.
namespace fortis::prices::window_changes {

struct Window {
  int64_t width_ms;
  int64_t tolerance_ms;
};

constexpr int64_t kHourMs = 3600 * 1000LL;
constexpr int64_t kDayMs = 24 * kHourMs;

// Hourly candles. A one-hour window gets a quarter of an hour of slack: a
// whole hour would let a two-hour move be reported as "1h".
constexpr Window k1h{1 * kHourMs, 15 * 60 * 1000LL};
constexpr Window k6h{6 * kHourMs, 1 * kHourMs};
constexpr Window k24h{24 * kHourMs, 2 * kHourMs};
constexpr Window k7d{7 * kDayMs, 12 * kHourMs};
// Daily candles.
constexpr Window k30d{30 * kDayMs, 2 * kDayMs};

// The newest bucket of an hourly series starts up to an hour ago, and a
// provider may be an hour late with it.
constexpr int64_t kHourlyMaxLatestAgeMs = 2 * kHourMs;
constexpr int64_t kDailyMaxLatestAgeMs = 2 * kDayMs;

// How far back each read must reach: the widest window plus its tolerance.
constexpr int64_t kHourlyReadMs = k7d.width_ms + k7d.tolerance_ms + kHourMs;
constexpr int64_t kDailyReadMs = k30d.width_ms + k30d.tolerance_ms + kDayMs;

constexpr bool usable(const PriceSeriesCandle& candle) {
  // isfinite is not constexpr before C++23 on every toolchain; a finite
  // positive close is the same test written with comparisons.
  return candle.close > 0 && candle.close <= 1.7976931348623157e308;
}

// The index of the newest usable candle, or `count` when there is none or it
// is stale. `candles` are in ascending `ts` order, as the store returns them.
constexpr size_t Latest(const PriceSeriesCandle* candles, size_t count, int64_t now_ms, int64_t max_latest_age_ms) {
  for (size_t i = count; i-- > 0;) {
    if (!usable(candles[i])) continue;
    const int64_t age = now_ms - candles[i].ts;
    return age < 0 || age > max_latest_age_ms ? count : i;
  }
  return count;
}

// The percentage change over `window`, or false when the series cannot state
// it honestly.
constexpr bool Change(const PriceSeriesCandle* candles, size_t count, int64_t now_ms, int64_t max_latest_age_ms,
                      Window window, double* percent) {
  const size_t latest = Latest(candles, count, now_ms, max_latest_age_ms);
  if (latest == count) return false;
  const int64_t target = candles[latest].ts - window.width_ms;
  size_t baseline = count;
  int64_t best_gap = 0;
  for (size_t i = 0; i < latest; ++i) {
    if (!usable(candles[i])) continue;
    const int64_t gap = candles[i].ts > target ? candles[i].ts - target : target - candles[i].ts;
    if (baseline == count || gap < best_gap) {
      baseline = i;
      best_gap = gap;
    }
  }
  if (baseline == count || best_gap > window.tolerance_ms) return false;
  *percent = (candles[latest].close - candles[baseline].close) / candles[baseline].close * 100;
  return true;
}

// The rule, checked where it is compiled. Hourly closes 100, 110, 121 at
// hours 0, 1 and 2, read at hour 2.5.
namespace self_test {
constexpr PriceSeriesCandle kSeries[3] = {
    {.ts = 0, .close = 100}, {.ts = kHourMs, .close = 110}, {.ts = 2 * kHourMs, .close = 121}};
constexpr int64_t kNow = 2 * kHourMs + kHourMs / 2;
constexpr double change(const PriceSeriesCandle* candles, size_t count, int64_t now, Window window) {
  double percent = -1000;
  return Change(candles, count, now, kHourlyMaxLatestAgeMs, window, &percent) ? percent : -1000;
}
constexpr bool near(double value, double expected) { return value > expected - 1e-9 && value < expected + 1e-9; }
// One hour back is the candle at hour 1: 110 to 121.
static_assert(near(change(kSeries, 3, kNow, k1h), 10));
// No candle within an hour of six hours back: no figure, not a shorter one.
static_assert(change(kSeries, 3, kNow, k6h) == -1000);
// A newest candle more than two hours old says nothing about now.
static_assert(change(kSeries, 3, kNow + 2 * kHourMs, k1h) == -1000);
// A candle stamped in the future is refused.
static_assert(change(kSeries, 3, kHourMs, k1h) == -1000);
// With the hour-1 candle missing, the nearest baseline is an hour off:
// outside the quarter-hour a one-hour window allows.
constexpr PriceSeriesCandle kGap[2] = {{.ts = 0, .close = 100}, {.ts = 2 * kHourMs, .close = 121}};
static_assert(change(kGap, 2, kNow, k1h) == -1000);
// A zero close is not a baseline; one candle alone has no change.
constexpr PriceSeriesCandle kZero[2] = {{.ts = kHourMs, .close = 0}, {.ts = 2 * kHourMs, .close = 121}};
static_assert(change(kZero, 2, kNow, k1h) == -1000);
static_assert(change(kSeries + 2, 1, kNow, k1h) == -1000);
}  // namespace self_test

}  // namespace fortis::prices::window_changes
