#pragma once
#include "record.hpp"
#include "loopback.hpp"

namespace vpn::lab {
constexpr Route forward{{192, 0, 2, 1}, {198, 51, 100, 2}};
constexpr Route reverse{forward.destination, forward.source};

inline Packet synthetic(Pool& pool, size_t slot, size_t size, const Route& route = forward) {
  require(size >= 28 && size <= max_packet, "test packet length");
  auto& b = pool.writable(slot);
  std::fill_n(b.begin(), size, Byte(slot + 1));
  b[0] = 0x45;
  write16(b, 2, size);
  write16(b, 6, 0x4000);
  b[8] = 64;
  b[9] = 17;
  write16(b, 10, 0);
  std::copy(route.source.begin(), route.source.end(), b.begin() + 12);
  std::copy(route.destination.begin(), route.destination.end(), b.begin() + 16);
  write16(b, 10, checksum(Bytes(b).first(20)));
  write16(b, 24, size - 20);
  write16(b, 26, 0);
  return {uint16_t(slot), uint16_t(size)};
}
}  // namespace vpn::lab
