#pragma once
#include "record.hpp"

namespace vpn::point {
// Only the remote address is variable. Apply the normal codec checks too.
// Keep reserved, special-use, metadata and tenant destinations out of exit mode.
inline bool public_v4(Bytes ip) {
  if (ip.size() != 4) return false;
  const unsigned a = ip[0], b = ip[1], c = ip[2];
  return a > 0 && a < 224 && a != 10 && a != 127 &&
         !(a == 100 && b >= 64 && b <= 127) &&
         !(a == 169 && b == 254) && !(a == 172 && b >= 16 && b <= 31) &&
         !(a == 192 && (b == 168 || (b == 0 && (c == 0 || c == 2)) || (b == 88 && c == 99))) &&
         !(a == 198 && (b == 18 || b == 19 || (b == 51 && c == 100))) &&
         !(a == 203 && b == 0 && c == 113);
}

inline bool exit_route(Route& route, Bytes packet, bool to_internet) {
  if (packet.size() < 28 || packet.size() > inner_mtu) return false;
  auto remote = packet.subspan(to_internet ? 16 : 12, 4);
  if (!public_v4(remote)) return false;
  auto& field = to_internet ? route.destination : route.source;
  std::copy(remote.begin(), remote.end(), field.begin());
  return route.permits(packet);
}
// Docker Desktop can deliver TCP segments carrying a virtual NIC checksum
// placeholder across its uplink. Only finish checksums on the local test
// gateway, after route validation and before sealing a single TUN packet.
inline void finish_tcp_checksum(std::span<Byte> packet) {
  if (packet.size() < 40 || packet[9] != 6) return;
  write16(packet, 36, 0);
  unsigned sum = unsigned(packet.size() - 20) + 6;
  for (size_t i = 12; i + 1 < packet.size(); i += 2) sum += read16(packet, i);
  if (packet.size() % 2) sum += unsigned(packet.back()) << 8;
  while (sum >> 16) sum = (sum & 65535) + (sum >> 16);
  write16(packet, 36, uint16_t(~sum));
}
}  // namespace vpn::point
