// Isolated, single-owner routing test. Both endpoints live in this process.
#include "fixture.hpp"
#include "session_engine.hpp"
#include <cstdio>
#include <sys/resource.h>

using namespace vpn;
using namespace vpn::lab;
namespace {
Route outbound(unsigned i) {
  return {reverse.source, {10, 42, Byte(i >> 8), Byte(i)}};
}
}
int main(int argc, char** argv) {
  require(argc == 2, "peer count");
  const auto peers = std::stoul(argv[1]);
  require(peers && peers <= 10000, "bounded peer count");
  Credentials c("client", Suite::aes128), s("server", Suite::aes128);
  PeerCertificate pin("client.pem");
  SessionEngine engine(1, outbound(0).destination, peers,
                       [](Bytes key) noexcept { return key.size() == 1 && key[0] == 7; });
  std::vector<std::unique_ptr<Endpoint>> clients;
  clients.reserve(peers);
  Byte key[]{7};
  auto start = Time::now();
  for (unsigned i = 0; i < peers; ++i) {
    Pair pair(c, s);
    Lease lease{outbound(i), Time::now() + std::chrono::minutes(3), balanced};
    require(pair.establish() && engine.admit(key, lease, pin, pair.take_server()), "shared admission");
    clients.push_back(pair.take_client());
  }
  auto ready = Time::now();
  Pool pool;
  Buffer record{};
  std::array<Byte, 16384> scratch{};
  std::vector<bool> received(peers);
  for (unsigned i = 0; i < peers; ++i) {
    auto route = outbound(i);
    auto p = synthetic(pool, 0, 256, route);
    write16(pool.writable(0), 28, i);
    auto h = engine.route(pool.view(p));
    require(h && h.slot == i && engine.transmit(h, pool, std::span(&p, 1)) == 1, "shared send");
    auto decoded = decode(clients[i]->read(scratch), route);
    require(decoded.count == 1 && read16(decoded.members[0], 28) == i, "cross-peer delivery");
    Route back{route.destination, route.source};
    p = synthetic(pool, 0, 256, back);
    write16(pool.writable(0), 28, i);
    auto result = encode(pool, std::span(&p, 1), back, balanced, record);
    require(result.count == 1 && clients[i]->write(Bytes(record).first(result.length)), "client reply");
  }
  while (engine.counters().delivered < peers) {
    auto count = engine.turn(10, [&](Handle h, auto packets) {
      require(h.slot < peers && !received[h.slot] && packets.size() == 1 &&
                  read16(packets[0], 28) == h.slot, "duplicate or misdirected reply");
      received[h.slot] = true;
    });
    require(count > 0 && count <= max_batch, "drain bound");
  }
  auto done = Time::now();
  for (unsigned i = 0; i < peers; ++i) {
    auto p = synthetic(pool, 0, 64, outbound(i));
    require(engine.revoke(engine.route(pool.view(p))) && !engine.route(pool.view(p)), "release");
  }
  rusage usage{};
  require(getrusage(RUSAGE_SELF, &usage) == 0, "peak memory");
  std::printf("sessions=%zu sent=%llu delivered=%llu setup_ms=%.2f exchange_ms=%.2f combined_peak_kib=%ld\n",
              peers, (unsigned long long)engine.counters().sent, (unsigned long long)engine.counters().delivered,
              std::chrono::duration<double, std::milli>(ready - start).count(),
              std::chrono::duration<double, std::milli>(done - ready).count(), usage.ru_maxrss);
}
