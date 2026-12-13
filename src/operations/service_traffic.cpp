#include "service_traffic.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace fortis::operations {
namespace {

template <typename T>
void add(T& total, T count) {
  total += std::min(count, std::numeric_limits<T>::max() - total);
}

}  // namespace

void ServiceTraffic::Bucket::AddErrorCode(uint16_t code, uint32_t count) {
  for (size_t i = 0; i < codes.size(); ++i) {
    if (codes[i] && codes[i] != code) continue;
    codes[i] = code;
    add(code_counts[i], count);
    return;
  }
  add(other_errors, count);
}

void ServiceTraffic::Bucket::Merge(const Bucket& source) {
  add(request_bytes, source.request_bytes);
  add(response_bytes, source.response_bytes);
  add(duration_us, source.duration_us);
  add(cached_rows, source.cached_rows);
  add(ok, source.ok);
  add(errors, source.errors);
  add(other, source.other);
  add(cache_hits, source.cache_hits);
  add(cache_misses, source.cache_misses);
  add(other_errors, source.other_errors);
  for (size_t i = 0; i < source.codes.size() && source.codes[i]; ++i)
    AddErrorCode(source.codes[i], source.code_counts[i]);
}

void ServiceTraffic::Record(const http::HttpCompletionTag& tag, int status, double duration_ms, int64_t now_ms) {
  if (tag.route_index >= routes_.size() || now_ms < 0) return;
  const int64_t epoch = now_ms / kBucketMs;
  base::LockGuard lock(mutex_);
  auto& ring = routes_[tag.route_index];
  if (!ring) {
    ring = base::AllocateStorage<Slot[]>(kRetention * sizeof(Slot));
    if (ring) std::fill_n(ring.get(), kRetention, Slot{});
  }
  if (!ring) return;
  auto& slot = ring[static_cast<size_t>(epoch) % kRetention];
  if (slot.epoch > epoch) return;
  if (slot.epoch != epoch) slot = Slot{.epoch = epoch};
  auto& newest = newest_epoch_[tag.route_index];
  newest = std::max(newest, epoch);
  auto& bucket = slot.totals;
  if (status >= 200 && status < 300) add(bucket.ok, 1u);
  else if (status >= 400 && status < 600) {
    add(bucket.errors, 1u);
    bucket.AddErrorCode(static_cast<uint16_t>(status), 1);
  } else add(bucket.other, 1u);
  add(bucket.request_bytes, static_cast<uint64_t>(tag.request_bytes));
  add(bucket.response_bytes, static_cast<uint64_t>(tag.response_bytes));
  if (std::isfinite(duration_ms) && duration_ms > 0)
    add(bucket.duration_us, static_cast<uint64_t>(std::min(duration_ms, 3.6e6) * 1000));
  if (tag.cache_result == http::HttpCacheResult::Hit) add(bucket.cache_hits, 1u);
  if (tag.cache_result == http::HttpCacheResult::Miss) add(bucket.cache_misses, 1u);
  add(bucket.cached_rows, static_cast<uint64_t>(tag.cached_rows));
}

size_t ServiceTraffic::SweepExpired(int64_t now_ms) {
  if (now_ms < 0) return 0;
  const int64_t expired_through = now_ms / kBucketMs - static_cast<int64_t>(kRetention);
  // Eight routes per five-second sample covers the table in two minutes.
  // Detach under the same lock as Read/Record, then free outside the lock.
  std::array<std::unique_ptr<Slot[], base::StorageDeleter>, 8> expired;
  size_t count = 0;
  {
    base::LockGuard lock(mutex_);
    for (size_t i = 0; i < expired.size(); ++i) {
      const size_t route = sweep_cursor_;
      sweep_cursor_ = (sweep_cursor_ + 1) % routes_.size();
      if (routes_[route] && newest_epoch_[route] <= expired_through) {
        expired[count++] = std::move(routes_[route]);
        newest_epoch_[route] = 0;
      }
    }
  }
  return count;
}

void ServiceTraffic::Read(const size_t* routes, size_t route_count, int64_t end, Bucket* output, size_t count) {
  if (count > kMaxWindow) return;
  std::fill_n(output, count, Bucket{});
  const int64_t start = end - static_cast<int64_t>(count) + 1;
  base::LockGuard lock(mutex_);
  for (size_t r = 0; r < route_count; ++r) {
    if (routes[r] >= routes_.size()) continue;
    const auto& ring = routes_[routes[r]];
    if (!ring) continue;
    for (size_t i = 0; i < count; ++i) {
      const int64_t epoch = start + static_cast<int64_t>(i);
      if (epoch < 0) continue;
      const auto& slot = ring[static_cast<size_t>(epoch) % kRetention];
      if (slot.epoch == epoch) output[i].Merge(slot.totals);
    }
  }
}

}  // namespace fortis::operations
