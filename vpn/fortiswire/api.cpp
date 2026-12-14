#include <fortiswire/api.h>
#include <fortiswire/record.hpp>
using namespace vpn;
uint32_t fw_abi_version() { return 1; }
uint32_t fw_inner_mtu() { return inner_mtu; }
uint32_t fw_validate_record(const uint8_t* data, uint32_t size, const uint8_t* addresses) {
  if (!data || !addresses || size > max_plain) return 0;
  Route route;
  std::copy_n(addresses, 4, route.source.begin());
  std::copy_n(addresses + 4, 4, route.destination.begin());
  auto decoded = decode({data, size}, route);
  for (size_t i = 0; i < decoded.count; ++i)
    if (decoded.members[i].size() > inner_mtu) return 0;
  return decoded.count;
}
uint32_t fw_self_test() {
  const Byte addresses[]{192, 0, 2, 1, 192, 0, 2, 2};
  Pool pool;
  auto& p = pool.writable(0);
  p[0] = 0x45;
  p[8] = 64;
  p[9] = 17;
  write16(p, 2, 28);
  write16(p, 24, 8);
  std::copy_n(addresses, 8, p.begin() + 12);
  write16(p, 10, checksum(Bytes(p).first(20)));
  Buffer out{};
  Packet packets[]{{0, 28}, {0, 28}};
  auto result = encode(pool, packets, {{192, 0, 2, 1}, {192, 0, 2, 2}}, enhanced, out);
  if (result.length != 128 || fw_validate_record(out.data(), 128, addresses) != 2) return 0;
  out[127] = 1;
  return fw_validate_record(out.data(), 128, addresses) == 0;
}
