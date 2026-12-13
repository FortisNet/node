#pragma once
#include "loopback.hpp"
#include <sched.h>
#include <vector>

namespace vpn::lab {
// Keep the generator on the same logical CPU in every run. In pinned trials
// each direction also gets its own CPU, respecting non-contiguous cpusets.
class Placement {
  std::vector<int> cpus_;
  size_t queues_;
  bool pinned_;

 public:
  Placement(const cpu_set_t& allowed, size_t queues, bool pinned) : queues_(queues), pinned_(pinned) {
    for (int i = 0; i < CPU_SETSIZE; ++i)
      if (CPU_ISSET(i, &allowed)) cpus_.push_back(i);
    require(!cpus_.empty() && queues > 0 && queues <= 4, "queue placement");
    require(!pinned || cpus_.size() >= 2 * queues + 1, "reserve one CPU for generator");
  }
  int generator() const { return cpus_.back(); }
  int worker(size_t queue, bool server) const {
    require(queue < queues_, "invalid queue");
    return pinned_ ? cpus_[2 * queue + server] : -1;
  }
};
}  // namespace vpn::lab
