#pragma once
#include "packet.hpp"

namespace vpn {
// Observe only the lengths of validated packets in one nonblocking drain.
struct Shape {
  size_t count = 0, first = 0;
  bool uniform = true;
  void add(size_t length) {
    if (!count++) first = length;
    else uniform &= length == first;
  }
  bool candidate() const { return uniform && count >= 4; }
};

enum class Mode { economy, balanced, performance };
class Adaptive {
  Mode mode_ = Mode::economy;
  bool mixed_ = false;
  unsigned credit_ = 0, sparse_ = 0;

 public:
  // A short mixed turn lets the opposite direction run while the peer
  // is still sending. Uniform traffic keeps the full segmentation budget.
  size_t limit(size_t budget) const { return mixed_ ? std::min(size_t{8}, budget) : budget; }
  Mode mode() const { return mode_; }
  void idle() { *this = {}; }
  // Separate entry and exit thresholds. Never wait for more packets.
  bool observe(Shape sample) {
    if (sample.count > 1) mixed_ = !sample.uniform;
    if (sample.count <= 1) {
      if (++sparse_ >= 8) {
        idle();
        return false;
      }
    } else {
      sparse_ = 0;
      if (mode_ == Mode::economy) mode_ = Mode::balanced;
    }
    if (sample.candidate()) credit_ = std::min(8u, credit_ + 2);
    else if (!sample.uniform) credit_ = credit_ > 2 ? credit_ - 2 : 0;
    else if (credit_) --credit_;
    if (credit_ >= 6) mode_ = Mode::performance;
    if (credit_ <= 2 && mode_ == Mode::performance) mode_ = Mode::balanced;
    return mode_ == Mode::performance && sample.uniform && sample.count > 1;
  }
};

// Called at drained workload boundaries. Queue changes require fresh workers.
class QueueDemand {
  unsigned hot_ = 0, cold_ = 0, queues_ = 1;

 public:
  unsigned observe(size_t outstanding, size_t flows, unsigned cpus) {
    bool busy = outstanding >= 32 && flows >= 8 && cpus >= 5;
    bool quiet = outstanding <= 4 || flows <= 1 || cpus < 5;
    hot_ = busy ? std::min(3u, hot_ + 1) : 0;
    cold_ = quiet ? std::min(8u, cold_ + 1) : 0;
    if (hot_ == 3) queues_ = 2;
    if (cold_ == 8) queues_ = 1;
    return queues_;
  }
};
}  // namespace vpn
