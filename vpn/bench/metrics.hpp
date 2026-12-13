#pragma once
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <ctime>
#include <sys/resource.h>
#include <vector>
#include <string_view>

namespace vpn::lab {
using Clock = std::chrono::steady_clock;
inline constexpr int sizes[] = {64, 128, 256, 512, 1024, 1400, 0};
inline int size_at(int size, int i) { return size ? size : sizes[i % 6]; }
inline void header() {
  puts(
      "mode,size,trial,packets,inner_bytes,outer_ip_bytes,seconds,cpu_seconds,gbps,pps,cpu_cores_per_gbps,p50_ns,p95_"
      "ns,p99_ns,p999_ns,nvcsw,nivcsw,peak_rss_kib");
}
struct Meter {
  std::vector<int64_t> samples;
  rusage before{};
  std::clock_t cpu{};
  Clock::time_point start;
  explicit Meter(int count) {
    samples.reserve(count);
    getrusage(RUSAGE_SELF, &before);
    cpu = std::clock();
    start = Clock::now();
  }
  void sample(Clock::time_point from) {
    samples.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - from).count());
  }
  void report(std::string_view mode, int size, int trial, int count, int64_t bytes, int64_t wire) {
    const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    const double used = double(std::clock() - cpu) / CLOCKS_PER_SEC;
    rusage after{};
    getrusage(RUSAGE_SELF, &after);
    std::sort(samples.begin(), samples.end());
    auto q = [&](int n) { return static_cast<long long>(samples[(samples.size() - 1) * n / 1000]); };
    double gbps = 8e-9 * bytes / elapsed;
    printf("%.*s,%d,%d,%d,%lld,%lld,%.8f,%.8f,%.6f,%.1f,%.6f,%lld,%lld,%lld,%lld,%ld,%ld,%ld\n", int(mode.size()),
           mode.data(), size, trial, count, (long long)bytes, (long long)wire, elapsed, used, gbps, count / elapsed,
           used / elapsed / gbps, q(500), q(950), q(990), q(999), after.ru_nvcsw - before.ru_nvcsw,
           after.ru_nivcsw - before.ru_nivcsw, after.ru_maxrss);
  }
};
}  // namespace vpn::lab
