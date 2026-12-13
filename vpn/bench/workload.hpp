#pragma once
#include <string>
#include "loopback.hpp"
#include "metrics.hpp"
#include <poll.h>
#include <array>
#include <cstring>
using namespace vpn::lab;
namespace {
sockaddr_in endpoint(int fd, int i, unsigned flow = 0) {
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(31000 + i + 2 * flow);
  address.sin_addr.s_addr = htonl(0xc0000200 + i);
  const char* name = i == 1 ? "lab1" : "lab2";
  require(setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, name, 5) == 0, "device");
  require(bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "bind");
  return address;
}
}  // namespace
template <class Pump>
void exercise(Pump pump, const char* label) {
  Socket a, b;
  auto left = endpoint(a.fd(), 1), right = endpoint(b.fd(), 2);
  std::array<unsigned char, 1500> packet{}, received{};
  auto cycle = [&](int index, int size, int width, bool reverse) {
    int src = reverse ? b.fd() : a.fd(), dst = reverse ? a.fd() : b.fd();
    auto& remote = reverse ? left : right;
    int bytes = 0;
    uint32_t seen = 0;
    for (int j = 0; j < width; ++j) {
      int id = index + j, n = size_at(size, id) - 28;
      std::memcpy(packet.data(), &id, sizeof(id));
      require(sendto(src, packet.data(), n, 0, reinterpret_cast<sockaddr*>(&remote), sizeof(remote)) == n, "send");
      bytes += n + 28;
    }
    auto wire = pump(reverse, width);
    for (int j = 0; j < width; ++j) {
      pollfd f{dst, POLLIN, 0};
      require(poll(&f, 1, 2000) == 1, "receive timeout");
      int n = recv(dst, received.data(), received.size(), 0), id;
      require(n >= 4, "length");
      std::memcpy(&id, received.data(), 4);
      require(id >= index && id < index + width && n == size_at(size, id) - 28, "ID or size");
      uint32_t bit = 1u << (id - index);
      require(!(seen & bit), "duplicate");
      seen |= bit;
    }
    return std::pair{bytes, wire};
  };
  header();
  for (int trial = 0; trial < 3; ++trial)
    for (int size : sizes)
      for (int width : {1, 16}) {
        for (int i = 0; i < 512; i += width) cycle(i, size, width, (i / width) % 2);
        constexpr int count = 6144;
        Meter meter(count / width);
        int64_t bytes = 0, outer = 0;
        for (int i = 0; i < count; i += width) {
          auto start = Clock::now();
          auto [used, wire] = cycle(i, size, width, (i / width) % 2);
          bytes += used;
          meter.sample(start);
          if (wire) outer += wire;
          else
            for (int j = 0; j < width; ++j) outer += 60 + ((size_at(size, i + j) + 15) & ~15);
        }
        meter.report(std::string(label) + (width == 1 ? "-1" : "-16"), size, trial, count, bytes, outer);
      }
}
