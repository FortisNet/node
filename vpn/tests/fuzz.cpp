#include "exit_route.hpp"
#include "fixture.hpp"
#include <cstdlib>
using namespace vpn;
using namespace vpn::lab;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* input, size_t n) {
  Bytes data(input, n);
  for (bool outbound : {false, true}) {
    auto v6 = point::decode_v6(data, 1, outbound);
    if (!v6.empty() && (v6.size() > inner_mtu || point::exit_v6(v6, 2, outbound) ||
                       point::exit_v6(v6, 1, !outbound))) std::abort();
  }
  auto d = decode(data, forward);
  if (!d.count) return 0;
  if (d.count > max_members || n > max_plain) std::abort();
  Pool pool;
  std::array<Packet, max_members> packets{};
  for (size_t i = 0; i < d.count; ++i) {
    auto p = d.members[i];
    if (!forward.permits(p)) std::abort();
    std::memcpy(pool.writable(i).data(), p.data(), p.size());
    packets[i] = {uint16_t(i), uint16_t(p.size())};
  }
  Buffer output;
  auto r = encode(pool, std::span(packets).first(d.count), forward, ultra, output);
  auto again = decode(Bytes(output).first(r.length), forward);
  if (again.count != d.count) std::abort();
  for (size_t i = 0; i < d.count; ++i)
    if (!std::ranges::equal(again.members[i], d.members[i])) std::abort();
  return 0;
}
#ifdef SEED
#include <cstdio>
int main() {
  Buffer b;
  Pool p;
  std::array<Packet, 4> q{};
  for (int i = 0; i < 4; ++i) q[i] = synthetic(p, i, 64);
  auto n = encode(p, q, forward, enhanced, b);
  return std::fwrite(b.data(), 1, n.length, stdout) == n.length ? 0 : 1;
}
#endif
