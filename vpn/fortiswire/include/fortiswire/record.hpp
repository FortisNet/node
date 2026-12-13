#pragma once
#include "packet.hpp"
#include <algorithm>
#include <cstring>

namespace vpn {
inline constexpr size_t inner_mtu = 1420;
constexpr size_t max_plain = 1435, max_members = 16;
inline uint16_t read16(Bytes b, size_t offset) { return uint16_t((unsigned(b[offset]) << 8) | b[offset + 1]); }
inline void write16(std::span<Byte> b, size_t offset, uint16_t v) {
  b[offset] = Byte(v >> 8);
  b[offset + 1] = Byte(v);
}
inline uint16_t checksum(Bytes header) {
  unsigned sum = 0;
  for (size_t i = 0; i + 1 < header.size(); i += 2) sum += read16(header, i);
  while (sum >> 16) sum = (sum & 65535) + (sum >> 16);
  return uint16_t(~sum);
}
struct Route {
  std::array<Byte, 4> source, destination;
  bool permits(Bytes p) const {
    if (p.size() < 28 || p.size() > max_plain - 6) return false;
    if (p[9] == 17) {
      if (read16(p, 24) != p.size() - 20) return false;
    } else if (p[9] == 6) {
      if (p.size() < 40) return false;
      const size_t header = (p[32] >> 4) * 4;
      if (header < 20 || header > p.size() - 20) return false;
    } else return false;
    return p[0] == 0x45 && read16(p, 2) == p.size() && !(read16(p, 6) & 0xbfff) && p[8] != 0 &&
           std::equal(source.begin(), source.end(), p.begin() + 12) &&
           std::equal(destination.begin(), destination.end(), p.begin() + 16) && checksum(p.first(20)) == 0;
  }
};

enum class Carrier { datagram, stream };
struct Policy {
  uint16_t limit;
  uint16_t bucket;
  bool supported() const { return limit && limit <= max_members && (bucket == 0 || bucket == 128); }
};
inline constexpr Policy single{1, 0}, ultra{16, 0}, balanced{4, 0}, enhanced{4, 128};

struct Encoded {
  size_t length = 0, count = 0;
};
struct Decoded {
  std::array<Bytes, max_members> members{};
  size_t count = 0;
};

// Single-packet adapters read directly after the record and member headers.
// Only the exact bytes read may be passed here. No padding or payload copy.
inline constexpr size_t single_header = 6;
inline Bytes encode_single_in_place(std::span<Byte> record, const Route& route) {
  if (record.size() < single_header || record.size() > single_header + inner_mtu) return {};
  auto packet = record.subspan(single_header);
  if (!route.permits(packet)) return {};
  record[0] = 1;
  record[1] = 1;
  write16(record, 2, 0);
  write16(record, 4, uint16_t(packet.size()));
  return record;
}

// Input slots belong to a single session. Output must not alias the pool.
inline Encoded encode(const Pool& pool, std::span<const Packet> ready, const Route& route, Policy policy,
                      std::span<Byte> out) {
  const size_t capacity = std::min(out.size(), max_plain);
  if (!policy.supported() || capacity < 4) return {};
  size_t used = 4, count = 0;
  for (auto item : ready.first(std::min<size_t>(ready.size(), policy.limit))) {
    auto p = pool.view(item);
    if (2 + p.size() > capacity - used) break;
    if (!route.permits(p)) return {};
    write16(out, used, uint16_t(p.size()));
    std::memcpy(out.data() + used + 2, p.data(), p.size());
    used += 2 + p.size();
    ++count;
  }
  if (!count) return {};
  size_t pad = policy.bucket ? (policy.bucket - used % policy.bucket) % policy.bucket : 0;
  if (pad > capacity - used) pad = 0;
  out[0] = 1;
  out[1] = Byte(count);
  write16(out, 2, uint16_t(pad));
  std::fill_n(out.begin() + used, pad, Byte{0});
  return {used + pad, count};
}

// Return borrowed views only once every member passes policy.
inline Decoded decode(Bytes record, const Route& route) {
  if (record.size() < 4 || record.size() > max_plain || record[0] != 1 || !record[1] || record[1] > max_members)
    return {};
  size_t pad = read16(record, 2);
  if (pad >= 128 || pad > record.size() - 4 || (pad && record.size() % 128)) return {};
  for (Byte b : record.last(pad))
    if (b) return {};
  auto body = record.subspan(4, record.size() - 4 - pad);
  Decoded result;
  for (size_t i = 0; i < record[1]; ++i) {
    if (body.size() < 2) return {};
    size_t length = read16(body, 0);
    body = body.subspan(2);
    if (length > body.size() || !route.permits(body.first(length))) return {};
    result.members[result.count++] = body.first(length);
    body = body.subspan(length);
  }
  if (!body.empty()) return {};
  return result;
}
}  // namespace vpn
