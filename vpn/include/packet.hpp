#pragma once
#include <algorithm>
#include <cstddef>
#include <array>
#include <cstdint>
#include <span>

namespace vpn {
using Byte = unsigned char;
using Bytes = std::span<const Byte>;
constexpr size_t max_batch = 32, max_packet = 1500;
using Buffer = std::array<Byte, max_packet>;
struct Packet {
  uint16_t slot, length;
};

class Pool {
  std::array<Buffer, max_batch> slots_{};

 public:
  Buffer& writable(size_t i) { return slots_.at(i); }
  Bytes view(Packet p) const {
    if (p.slot >= max_batch || p.length > max_packet) return {};
    return {slots_[p.slot].data(), p.length};
  }
};

struct Drain {
  size_t limit = 4;
  void observe(size_t ready) {
    if (ready >= limit) limit = std::min(max_batch, limit * 2);
    else if (ready <= limit / 4) limit = std::max(size_t{1}, limit / 2);
  }
};

}  // namespace vpn
