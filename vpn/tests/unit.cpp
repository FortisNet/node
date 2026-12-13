#include "batch.hpp"
#include "fixture.hpp"
#include "placement.hpp"
#include <cstdio>

using namespace vpn;
using namespace vpn::lab;
void single_record_tests() {
  Pool pool;
  Buffer reference{}, storage;
  for (size_t size = 28; size <= inner_mtu; ++size) {
    auto item = synthetic(pool, 0, size);
    auto expected = encode(pool, std::span(&item, 1), forward, single, reference);
    storage.fill(0xa5);
    std::ranges::copy(pool.view(item), storage.begin() + single_header);
    auto frame = std::span(storage).first(single_header + size);
    auto actual = encode_single_in_place(frame, forward);
    require(expected.count == 1 && actual.data() == storage.data() &&
                std::ranges::equal(actual, Bytes(reference).first(expected.length)) &&
                storage[frame.size()] == 0xa5, "single record parity and bounds");
    require(encode_single_in_place(frame, reverse).empty(), "wrong outbound route");
    frame[single_header + 10] ^= 1;
    require(encode_single_in_place(frame, forward).empty(), "corrupt IP checksum");
  }
  for (size_t n = 0; n < single_header + 28; ++n)
    require(encode_single_in_place(std::span(storage).first(n), forward).empty(), "short single record");
  auto oversized = synthetic(pool, 0, inner_mtu + 1);
  std::ranges::copy(pool.view(oversized), storage.begin() + single_header);
  require(encode_single_in_place(std::span(storage).first(single_header + oversized.length), forward).empty(),
          "oversized single record");
}

int main() {
  single_record_tests();
  cpu_set_t allowed;
  CPU_ZERO(&allowed);
  for (int i : {1, 3, 5, 7, 11}) CPU_SET(i, &allowed);
  Placement placement(allowed, 2, true);
  require(placement.generator() == 11 && placement.worker(0, false) == 1 && placement.worker(0, true) == 3 &&
              placement.worker(1, false) == 5 && placement.worker(1, true) == 7,
          "noncontiguous CPU mask");
  require(Placement(allowed, 3, false).worker(2, true) == -1, "scheduler control");
  bool rejected = false;
  try {
    Placement excess(allowed, 3, true);
  } catch (const std::runtime_error&) { rejected = true; }
  require(rejected, "oversubscribed CPU pinning");
  Pool pool;
  Buffer record{};
  std::array<Packet, 32> queue{};
  for (size_t i = 0; i < queue.size(); ++i) queue[i] = synthetic(pool, i, 64);
  auto encode_all = [&](Policy p) { return encode(pool, queue, forward, p, record); };
  require(!encode_all({0, 0}).count && !encode_all({17, 0}).count && !encode_all({2, 3}).count, "policy");
  require(encode_all(ultra).count == 16 && encode_all(balanced).count == 4, "bounded aggregate");
  auto r = encode_all(enhanced);
  require(r.count == 4 && r.length == 384, "padding");
  auto view = Bytes(record).first(r.length);
  auto decoded = decode(view, forward);
  require(decoded.count == 4 && !decode(view, reverse).count, "route");
  for (size_t i = 0; i < 4; ++i)
    require(!std::memcmp(decoded.members[i].data(), pool.view(queue[i]).data(), 64), "order");
  for (size_t i = 0; i < r.length; ++i) require(!decode(view.first(i), forward).count, "truncated");
  for (size_t i : {0, 1, 2, 3, 4, 5, 6, 8, 12, 14, 15, 16, 18, 22, 30, 72, 84, 383}) {
    record[i] ^= 0xff;
    require(!decode(view, forward).count, "malformed member or padding");
    record[i] ^= 0xff;
  }
  require(!decode(Bytes(record).first(r.length + 1), forward).count, "trailing");
  write16(record, 2, read16(record, 2) - 1);
  require(!decode(view.first(view.size() - 1), forward).count, "noncanonical bucket");
  queue[0] = synthetic(pool, 0, 1429);
  require(
      encode_all(enhanced).length == 1435 && !encode(pool, queue, forward, ultra, std::span(record).first(1434)).count,
      "MTU");
  queue[0] = synthetic(pool, 0, 1430);
  require(!encode_all(ultra).count, "oversize");
  queue[0] = synthetic(pool, 0, 64);
  queue[1] = synthetic(pool, 1, 64, reverse);
  require(!encode_all(ultra).count, "mixed peer");
  require(pool.view({32, 64}).empty() && pool.view({0, 1501}).empty(), "bad descriptor");
  auto& tcp = pool.writable(0);
  tcp[9] = 6;
  tcp[32] = 0x50;
  write16(tcp, 10, 0);
  write16(tcp, 10, checksum(Bytes(tcp).first(20)));
  require(forward.permits(pool.view(queue[0])), "valid TCP");
  tcp[32] = 0x40;
  require(!forward.permits(pool.view(queue[0])), "short TCP header");
  tcp[32] = 0xf0;
  require(!forward.permits(pool.view(queue[0])), "truncated TCP options");
  Drain drain;
  for (int i = 0; i < 20; ++i) drain.observe(32);
  require(drain.limit == 32, "drain cap");
  for (int i = 0; i < 20; ++i) drain.observe(0);
  require(drain.limit == 1, "sparse drain");
  Link link;
  Batch b;
  for (auto pkt : queue) require(b.enqueue(pool, pkt), "enqueue");
  require(!b.enqueue(pool, queue[0]) && b.flush(-1) < 0 && b.pending() == 32, "failure preserves pending");
  require(b.flush(link.a.fd()) == 32 && !b.pending(), "retry");
  size_t drops = 0;
  require(b.receive(link.b.fd(), pool, queue, drops) == 32 && drops == 0, "receive");
  std::array<Byte, 1501> big{};
  require(send(link.a.fd(), big.data(), big.size(), 0) == 1501 && send(link.a.fd(), nullptr, 0, 0) == 0,
          "send malformed");
  require(b.receive(link.b.fd(), pool, queue, drops) == 0 && drops == 2, "truncation");
  puts("record, route, pool, backpressure and batch checks passed");
}
