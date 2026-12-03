#include "play_integrity_replay.h"

#include <string.h>

namespace fortis::auth::play_integrity_detail {

bool ReplayGuard::Initialize() {
  if (!entries_) entries_ = base::AllocateZeroedStorage<Entry[]>(kPlayReplayCacheEntries, sizeof(Entry));
  return entries_ != nullptr;
}

ReplayGuard::Result ReplayGuard::Record(const uint8_t (&digest)[32], int64_t now_ms, int64_t expires_ms) {
  if (!entries_) return Result::kFull;
  for (size_t i = 0; i < kPlayReplayCacheEntries; ++i) {
    if (entries_[i].expires_ms > now_ms && memcmp(entries_[i].digest, digest, sizeof(digest)) == 0)
      return Result::kDuplicate;
  }
  Entry& slot = entries_[next_];
  if (slot.expires_ms > now_ms) return Result::kFull;
  memcpy(slot.digest, digest, sizeof(digest));
  slot.expires_ms = expires_ms;
  next_ = (next_ + 1) % kPlayReplayCacheEntries;
  return Result::kRecorded;
}

void ReplayGuard::Sweep(int64_t now_ms) {
  if (!entries_) return;
  for (size_t i = 0; i < kPlayReplayCacheEntries; ++i) {
    if (entries_[i].expires_ms && entries_[i].expires_ms <= now_ms) entries_[i] = {};
  }
}

}  // namespace fortis::auth::play_integrity_detail
