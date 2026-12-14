#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <optional>
namespace vpn::lab {
// Private SOCK_SEQPACKET contract. Both processes share the same clock and ABI.
using Steady = std::chrono::steady_clock;
struct DrainReport {
  uint64_t sent, delivered;
  bool matches(DrainReport peer) const { return sent == peer.delivered && delivered == peer.sent; }
};
using Grant = std::array<char, 1 + sizeof(int64_t)>;
inline Grant grant(Steady::time_point expiry) {
  Grant result{'G'};
  int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(expiry.time_since_epoch()).count();
  std::memcpy(result.data() + 1, &ns, sizeof(ns));
  return result;
}
inline std::optional<Steady::time_point> approved(const Grant& command, long length, Steady::time_point cap,
                                                  Steady::time_point now) {
  if (command[0] != 'G') return {};
  if (length == long(command.size())) {
    int64_t ns;
    std::memcpy(&ns, command.data() + 1, sizeof(ns));
    cap = std::min(cap, Steady::time_point(std::chrono::nanoseconds(ns)));
  } else if (length != 1) return {};
  if (cap <= now) return {};
  return cap;
}
}  // namespace vpn::lab
