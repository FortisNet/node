#include "fixture.hpp"
#include "session_engine.hpp"
#include <cstdio>
#include <thread>
using namespace vpn;
using namespace vpn::lab;
namespace {
void routed() {
  Credentials c("client", Suite::aes128), s("server", Suite::aes128);
  PeerCertificate pin("client.pem");
  SessionEngine engine(3, forward.source, 2, [](Bytes k) noexcept { return k.size() == 1 && k[0] == 42; });
  Byte key[]{42}, denied[]{0};
  Lease first{reverse, Time::now() + std::chrono::seconds(30), balanced}, second = first;
  ++second.outbound.destination[3];
  auto outside = second;
  ++outside.outbound.destination[3];
  auto candidate = [&] {
    Pair pair(c, s);
    require(pair.establish(), "candidate");
    return pair.take_server();
  };
  require(!engine.admit(denied, first, pin, candidate()) && !engine.admit(key, outside, pin, candidate()),
          "policy and address range");
  Pair a(c, s), b(c, s), next(c, s);
  require(a.establish() && b.establish() && next.establish(), "routed handshake");
  auto x = engine.admit(key, first, pin, a.take_server());
  auto y = engine.admit(key, second, pin, b.take_server());
  require(x && y && !engine.admit(key, first, pin, candidate()), "unique assignments");
  Pool pool;
  Packet packets[]{synthetic(pool, 0, 64, first.outbound), synthetic(pool, 1, 64, second.outbound)};
  require(!engine.route({}) && !engine.transmit(x, pool, packets), "cross-peer aggregate");
  std::array<Byte, 16384> scratch{};
  for (auto p : packets) {
    auto h = engine.route(pool.view(p));
    require(h && h.slot == p.slot && engine.transmit(h, pool, std::span(&p, 1)) == 1, "destination");
    auto& client = p.slot ? b.client : a.client;
    auto d = decode(client.read(scratch), p.slot ? second.outbound : first.outbound);
    require(d.count == 1 && std::ranges::equal(d.members[0], pool.view(p)), "routed payload");
  }
  require(!engine.renew(x, denied, candidate()), "renewal access");
  auto updated = engine.renew(x, key, next.take_server());
  require(updated && !engine.transmit(x, pool, std::span(packets, 1)) &&
              engine.route(pool.view(packets[0])).generation == updated.generation &&
              engine.revoke(updated) && !engine.route(pool.view(packets[0])) && engine.revoke(y), "route lifetime");
}
void exercise(unsigned owner) {
  constexpr unsigned peers = 2 * max_batch + 1;
  Credentials c("client", Suite::aes128), s("server", Suite::aes128);
  PeerCertificate pin("client.pem");
  Receiver rx(owner, peers);
  std::vector<std::unique_ptr<Endpoint>> clients;
  Lease lease{reverse, Time::now() + std::chrono::seconds(30), single};
  for (unsigned i = 0; i < peers; ++i) {
    Pair pair(c, s);
    require(pair.establish() && rx.admit(i, lease, pin, pair.take_server()), "parallel admission");
    clients.push_back(pair.take_client());
  }
  Pool pool;
  Packet packet = synthetic(pool, 0, 64);
  Buffer frame;
  for (unsigned round = 0; round < 32; ++round) {
    for (unsigned i = 0; i < peers; ++i) {
      write16(pool.writable(0), 28, owner);
      write16(pool.writable(0), 30, i);
      write16(pool.writable(0), 32, round);
      auto r = encode(pool, std::span(&packet, 1), forward, single, frame);
      require(clients[i]->write(Bytes(frame).first(r.length)), "parallel send");
    }
    std::array<bool, peers> seen{};
    unsigned total = 0;
    for (unsigned turn = 0; total < peers && turn < 10; ++turn) {
      auto n = rx.turn(10, [&](Handle h, auto packets) {
        require(h.worker == owner && h.slot < peers && !seen[h.slot] && packets.size() == 1 &&
                    packets[0].size() == 64 && read16(packets[0], 28) == owner && read16(packets[0], 30) == h.slot &&
                    read16(packets[0], 32) == round,
                "worker isolation");
        seen[h.slot] = true;
      });
      require(n <= max_batch, "turn budget");
      total += n;
    }
    require(total == peers, "starvation");
  }
}
}  // namespace
int main() {
  routed();
  Credentials c("client", Suite::aes128), s("server", Suite::aes128), other("alternate", Suite::aes128);
  PeerCertificate pin("client.pem");
  Receiver rx(1, 2);
  Pair a(c, s), b(c, s), wrong(other, s), fresh(c, s);
  require(a.establish() && b.establish() && wrong.establish() && fresh.establish(), "sessions");
  Lease lease{reverse, Time::now() + std::chrono::seconds(30), single};
  require(!rx.admit(0, lease, pin, wrong.take_server()), "same-name client pin");
  auto first = rx.admit(0, lease, pin, a.take_server());
  auto second = rx.admit(1, lease, pin, b.take_server());
  require(first && second, "admission");
  Pool pool;
  Packet p = synthetic(pool, 0, 64);
  Buffer buf;
  auto send = [&](Pair& peer, Byte value) {
    pool.writable(0)[63] = value;
    auto r = encode(pool, std::span(&p, 1), forward, single, buf);
    require(peer.client.write(Bytes(buf).first(r.length)), "send");
  };
  for (int i = 0; i < 8; ++i) send(a, 0);
  send(b, 1);
  unsigned seen = 0;
  auto check = [&](Handle h, auto packets) {
    require(packets.size() == 1 && packets[0].back() == h.slot && !(seen & (1u << h.slot)), "one turn per peer");
    seen |= 1u << h.slot;
  };
  require(rx.turn(10, check) == 2 && seen == 3, "fairness");
  auto next = rx.renew(first, fresh.take_server());
  require(next && !rx.revoke(first), "stale revoke");
  require(rx.turn(0, check) == 0, "old backlog");
  seen = 0;
  send(fresh, 0);
  require(rx.turn(10, check) == 1 && seen == 1, "fresh");
  require(rx.revoke(next) && rx.revoke(second), "cleanup");
  {
    std::array<std::jthread, 4> threads;
    for (unsigned i = 0; i < threads.size(); ++i) threads[i] = std::jthread(exercise, i + 1);
  }
  puts("four workers, 260 sessions and 8320 deliveries passed");
  puts("certificate binding, fairness, stale backlog and replacement checks passed");
}
