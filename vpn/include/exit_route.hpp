#pragma once
#include "record.hpp"
#include <cstdlib>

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

// A separate ALPN prevents IPv6 records reaching an IPv4-only adapter.
inline bool dual_stack() {
  const auto* flag = std::getenv("FW_DUAL_STACK");
  return flag && !std::strcmp(flag, "yes");
}
inline bool public_v6(Bytes addr) {
  if (addr.size() != 16 || (addr[0] & 0xe0) != 0x20) return false;
  const auto prefix = read16(addr, 0), next = read16(addr, 2);
  return prefix != 0x2002 && !(prefix == 0x2001 && (next < 0x200 || next == 0xdb8)) &&
         !(prefix == 0x3fff && next < 0x1000);
}

inline bool exit_v6(Bytes p, unsigned slot, bool to_internet) {
  if (!slot || slot > 32 || p.size() < 48 || p.size() > inner_mtu || p[0] >> 4 != 6 ||
      !p[7] || read16(p, 4) != p.size() - 40) return false;
  // fd46:5700:<slot>::1. Never accept another tenant's source or destination.
  std::array<Byte, 16> local{0xfd, 0x46, 0x57, 0, 0, Byte(slot)};
  local.back() = 1;
  auto address = p.subspan(to_internet ? 8 : 24, 16);
  if (!std::equal(local.begin(), local.end(), address.begin()) ||
      !public_v6(p.subspan(to_internet ? 24 : 8, 16))) return false;
  if (p[6] == 17) return read16(p, 44) == p.size() - 40 && read16(p, 46) != 0;
  if (p[6] == 6) {
    if (p.size() < 60) return false;
    size_t header = (p[52] >> 4) * 4;
    return header >= 20 && header <= p.size() - 40;
  }
  // No fragmentation, extension headers or neighbour discovery across leases.
  return p[6] == 58 && p[41] == 0 && (p[40] == 128 || p[40] == 129);
}

inline Bytes encode_v6(std::span<Byte> frame, unsigned slot, bool to_internet) {
  if (frame.size() < single_header || !exit_v6(frame.subspan(single_header), slot, to_internet)) return {};
  frame[0] = 1;
  frame[1] = 1;
  write16(frame, 2, 0);
  write16(frame, 4, uint16_t(frame.size() - single_header));
  return frame;
}

inline Bytes decode_v6(Bytes frame, unsigned slot, bool to_internet) {
  if (frame.size() < single_header || frame[0] != 1 || frame[1] != 1 || read16(frame, 2) ||
      read16(frame, 4) != frame.size() - single_header) return {};
  auto packet = frame.subspan(single_header);
  return exit_v6(packet, slot, to_internet) ? packet : Bytes{};
}
}  // namespace vpn::point
