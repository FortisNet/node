#include "loopback.hpp"
#include "metrics.hpp"
#include <array>
#include <cstring>
using namespace vpn::lab;
int main() {
  header();
  Link link;
  std::array<unsigned char, 1500> packet{}, received{};
  for (int trial = 0; trial < 3; ++trial)
    for (int size : sizes) {
      auto exchange = [&](int i) {
        int n = size_at(size, i);
        std::memcpy(packet.data(), &i, sizeof(i));
        require(send(link.a.fd(), packet.data(), n, 0) == n, "short send");
        require(recv(link.b.fd(), received.data(), received.size(), 0) == n &&
                    !std::memcmp(packet.data(), received.data(), n),
                "loss or corruption");
        return n;
      };
      for (int i = 0; i < 1024; ++i) exchange(i);
      constexpr int count = 30000;
      int64_t bytes = 0;
      Meter meter(count);
      for (int i = 0; i < count; ++i) {
        auto now = Clock::now();
        bytes += exchange(i);
        meter.sample(now);
      }
      meter.report("udp", size, trial, count, bytes, bytes + 28 * count);
    }
}
