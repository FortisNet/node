#pragma once

// When the HTTP worker pool grows and when it shrinks. This unit holds only
// the decision: it starts no thread, takes no lock and reads no clock. The
// pool (http_listener.cpp) calls it under its own mutex and passes the time,
// so a test can drive every case with numbers it chooses.
//
// Terms. `running` is the number of worker threads in the pool, `busy` the
// number that hold a request, `queued` the number of accepted requests that
// wait for a worker. The spare workers are those that would still be idle
// after every queued request has been taken.
//
// Growth. One worker is started when a request is queued and no idle worker
// is left to take it, until `maximum` workers run. A load that the minimum
// serves therefore never starts a thread.
//
// Retirement. The scaler watches a window of `idle_retire_ms`. It records
// the smallest number of spare workers seen in the window. Workers that were
// spare during the whole window were not needed in it, and that many may
// retire when the window ends, never below `minimum`. A worker that became
// idle in the middle of a window retires at the end of the next one, so an
// unused worker leaves after one to two windows.

#include <algorithm>
#include <stddef.h>
#include <stdint.h>

namespace fortis::app {

struct HttpWorkerScalingLimits {
  size_t minimum = 0;
  size_t maximum = 0;
  uint64_t idle_retire_ms = 0;
};

class HttpWorkerScaler {
 public:
  // A maximum below the minimum is raised to it: the pool never shrinks
  // below the minimum, whatever the configuration says.
  void Configure(const HttpWorkerScalingLimits& limits, uint64_t now_ms) {
    limits_ = limits;
    limits_.maximum = std::max(limits.maximum, limits.minimum);
    window_start_ms_ = now_ms;
    least_spare_ = limits_.maximum;
  }

  static size_t Spare(size_t running, size_t busy, size_t queued) {
    const size_t idle = running > busy ? running - busy : 0;
    return idle > queued ? idle - queued : 0;
  }

  // True when the queued requests exceed the idle workers and one more
  // worker is allowed.
  bool ShouldGrow(size_t running, size_t busy, size_t queued) const {
    const size_t idle = running > busy ? running - busy : 0;
    return running < limits_.maximum && queued > idle;
  }

  // Call whenever the spare capacity may have dropped, which is when a
  // request is queued. A worker that takes a request leaves it unchanged.
  void Observe(size_t running, size_t busy, size_t queued) {
    least_spare_ = std::min(least_spare_, Spare(running, busy, queued));
  }

  // How many workers may retire now. A window that has ended is closed and
  // the next one starts at `now_ms`, whether or not any worker retires. The
  // caller must retire exactly the returned number of idle workers.
  size_t TakeRetirements(size_t running, size_t busy, size_t queued, uint64_t now_ms) {
    Observe(running, busy, queued);
    if (running <= limits_.minimum) {
      Restart(running, busy, queued, now_ms);
      return 0;
    }
    if (now_ms < window_start_ms_ || now_ms - window_start_ms_ < limits_.idle_retire_ms) return 0;
    const size_t retiring = std::min(least_spare_, running - limits_.minimum);
    Restart(running - retiring, busy, queued, now_ms);
    return retiring;
  }

  // The earliest time at which TakeRetirements can return a nonzero count.
  uint64_t NextReviewMs() const { return window_start_ms_ + limits_.idle_retire_ms; }

  size_t minimum() const { return limits_.minimum; }
  size_t maximum() const { return limits_.maximum; }

 private:
  void Restart(size_t running, size_t busy, size_t queued, uint64_t now_ms) {
    window_start_ms_ = now_ms;
    least_spare_ = Spare(running, busy, queued);
  }

  HttpWorkerScalingLimits limits_{};
  uint64_t window_start_ms_ = 0;
  size_t least_spare_ = 0;
};

}  // namespace fortis::app
