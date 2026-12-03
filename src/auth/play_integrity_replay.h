#pragma once

#include "ownership.h"

#include <stdint.h>

namespace fortis::auth {

constexpr size_t kPlayReplayCacheEntries = 4096;

namespace play_integrity_detail {

/// Bounded ring of integrity-token digests. The caller serializes operations
/// and supplies monotonic times and the verdict's replay window.
class ReplayGuard {
 public:
  enum class Result { kRecorded, kDuplicate, kFull };

  /// Allocates the ring once. On failure the guard refuses every admission.
  bool Initialize();

  /// Records a digest through expires_ms (exclusive). The oldest slot is
  /// reused only after it expires. No live digest is displaced at capacity.
  Result Record(const uint8_t (&digest)[32], int64_t now_ms, int64_t expires_ms);
  void Sweep(int64_t now_ms);

 private:
  struct Entry {
    uint8_t digest[32];
    int64_t expires_ms;
  };
  std::unique_ptr<Entry[], base::StorageDeleter> entries_;
  size_t next_ = 0;
};

}  // namespace play_integrity_detail
}  // namespace fortis::auth
