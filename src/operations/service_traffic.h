#pragma once

#include <array>
#include <memory>

#include "http_server.h"
#include "ownership.h"
#include "threading.h"

namespace fortis::operations {

// One fixed ring per route that has served a request. Route IDs are allocated
// by the router at registration, never from a URL or from user input.
//
// Memory: a ring is kRetention slots of 112 bytes, 96,768 bytes, allocated on
// the route's first recorded request and kept until the process exits. The
// rings in use are therefore bounded by the routes that are registered, not
// by the table: 13,063,680 bytes (12.5 MiB) if each of the 135 routes of the
// fullest configuration has served a request. The static_assert below bounds
// a full route table instead, 192 rings or 18,579,456 bytes, so that a larger
// table or a larger slot has to restate the figure here and in
// docs/resource-budgets.md.
class ServiceTraffic {
 public:
  static constexpr int64_t kBucketMs = 5 * 60 * 1000;
  static constexpr size_t kRetention = 72 * 60 / 5;
  static constexpr size_t kMaxWindow = 24 * 60 / 5;
  static constexpr size_t kErrorCodes = 8;
  struct Bucket {
    uint64_t request_bytes = 0, response_bytes = 0, duration_us = 0, cached_rows = 0;
    uint32_t ok = 0, errors = 0, other = 0, cache_hits = 0, cache_misses = 0;
    uint32_t other_errors = 0;
    std::array<uint32_t, kErrorCodes> code_counts{};
    std::array<uint16_t, kErrorCodes> codes{};
    uint64_t Requests() const { return uint64_t{ok} + errors + other; }
    void AddErrorCode(uint16_t code, uint32_t count);
    void Merge(const Bucket& source);
  };

  void Record(const http::HttpCompletionTag& tag, int status, double duration_ms, int64_t now_ms);
  // Copy/merge just the requested window. Output starts at end - count + 1
  // and includes the end slot. The caller encodes the copy without the lock.
  void Read(const size_t* routes, size_t route_count, int64_t end, Bucket* output, size_t count);

 private:
  struct Slot {
    int64_t epoch = -1;
    Bucket totals{};
  };
  static_assert(sizeof(Slot) == 112, "the ring size stated above and in docs/resource-budgets.md");
  static_assert(sizeof(Slot) * kRetention * http::HttpRouter::kMaxRoutes <= 18 * 1024 * 1024,
                "one traffic ring for every entry of the route table must stay within 18 MiB");
  std::array<std::unique_ptr<Slot[], base::StorageDeleter>, http::HttpRouter::kMaxRoutes> routes_{};
  base::Mutex mutex_;
};

}  // namespace fortis::operations
