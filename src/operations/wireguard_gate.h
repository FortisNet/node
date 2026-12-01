#pragma once

#include "threading.h"

#include <cstdint>

namespace fortis::operations {

// Admission to the WireGuard host helper. A request waits for the helper on
// an HTTP worker, and the node has few workers. The gate keeps a helper that
// has stopped answering from holding them:
//
//  - at most kMaxInFlight requests wait for the helper at the same time;
//  - after a request times out, requests are refused for kPauseMs;
//  - when the pause is over, one request, the probe, tries the helper. The
//    others are refused until the probe has its outcome. Only the probe can
//    end the pause: an answer to a request that started before the timeout
//    says nothing about the helper now.
//
// The gate holds no clock. The caller passes monotonic milliseconds, so the
// unit test drives every order of events without waiting.
class WireGuardGate {
 public:
  static constexpr int kMaxInFlight = 2;
  static constexpr int64_t kPauseMs = 2000;

  enum class Outcome { kAnswered, kTimedOut, kNotSent };

  struct Pass {
    bool admitted = false;
    bool probe = false;
  };

  Pass Enter(int64_t now_ms) {
    base::LockGuard guard(mutex_);
    if (retry_at_ms_) {
      if (now_ms < retry_at_ms_ || probing_) return {};
      probing_ = true;
      ++in_flight_;
      return {true, true};
    }
    if (in_flight_ >= kMaxInFlight) return {};
    ++in_flight_;
    return {true, false};
  }

  // Exactly once for every admitted pass.
  void Leave(const Pass& pass, Outcome outcome, int64_t now_ms) {
    if (!pass.admitted) return;
    base::LockGuard guard(mutex_);
    --in_flight_;
    if (pass.probe) probing_ = false;
    // A request that could not be sent (no socket, refused connection) failed
    // at once and held no worker, so it starts no pause.
    if (outcome == Outcome::kTimedOut) retry_at_ms_ = now_ms + kPauseMs;
    else if (pass.probe) retry_at_ms_ = 0;
  }

 private:
  base::Mutex mutex_;
  int in_flight_ = 0;
  int64_t retry_at_ms_ = 0;  // Zero while the helper answers.
  bool probing_ = false;
};

}  // namespace fortis::operations
