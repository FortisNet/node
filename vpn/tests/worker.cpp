#include "fixture.hpp"
#include "session.hpp"
#include "worker.hpp"
#include <cstdio>

using namespace vpn;
using namespace vpn::lab;

namespace {
struct Manual {
  inline static vpn::Clock::time_point value{};
  static auto now() { return value; }
};
struct Channel {
  static constexpr Carrier carrier = Carrier::datagram;
  bool ready() const { return true; }
  size_t capacity() const { return max_plain; }
  bool write(Bytes) { return false; }
  Bytes read(std::span<Byte> out) {
    Pool pool;
    Packet item = synthetic(pool, 0, 64, reverse);
    auto r = encode(pool, std::span(&item, 1), reverse, single, out);
    Manual::value += std::chrono::seconds(1);
    return out.first(r.length);
  }
};
struct DrainChannel : Channel {
  mutable size_t queries = 0;
  size_t writes = 0;
  bool advance = false;
  size_t capacity() const {
    ++queries;
    return 140;
  }
  bool write(Bytes frame) {
    require(frame.size() <= 140 && decode(frame, forward).count == 2, "drain record budget");
    ++writes;
    if (advance) Manual::value += std::chrono::seconds(1);
    return true;
  }
};

void drain_tests() {
  Worker<DrainChannel, Manual> worker(1, 1);
  Pool pool;
  std::array<Packet, max_batch + 1> items{};
  for (size_t i = 0; i < max_batch; ++i) items[i] = synthetic(pool, i, 64);
  auto batch = std::span(items).first(max_batch);
  Lease lease{forward, Manual::now() + std::chrono::seconds(1), balanced};
  auto h = worker.admit(0, lease, std::make_unique<DrainChannel>());
  require(h && !worker.transmit_drain(h, pool, {}) && !worker.transmit_drain(h, pool, items) &&
              !worker.transmit_drain({2, 0, h.generation}, pool, batch), "bounded owner drain");
  require(worker.transmit_drain(h, pool, batch) && worker.counters().sent == max_batch, "complete drain");
  require(worker.configure(h, [](DrainChannel& channel) {
    require(channel.queries == 1 && channel.writes == max_batch / 2, "single capacity lookup");
  }), "drain still active");
  items[2] = synthetic(pool, 2, 64, reverse);
  require(!worker.transmit_drain(h, pool, batch) && worker.counters().sent == max_batch + 2 &&
              worker.counters().malformed == 1, "deny wrong route after valid prefix");
  items[2] = synthetic(pool, 2, 64);
  require(worker.revoke(h), "drain revocation");
  auto next = worker.admit(0, lease, std::make_unique<DrainChannel>());
  require(!worker.transmit_drain(h, pool, batch) &&
              worker.configure(next, [](DrainChannel& channel) { channel.advance = true; }), "stale drain");
  require(!worker.transmit_drain(next, pool, batch) && worker.counters().sent == max_batch + 4 &&
              worker.counters().write_failures == 1 && !worker.current(0), "expiry between records");
}

void shared_pool_tests() {
  Credentials c("client", Suite::aes128), s("server", Suite::aes128);
  Pair one(c, s), two(c, s);
  Worker<Endpoint> sender(1, 2), receiver(2, 2);
  std::array<Handle, 2> send, recv;
  std::array<Pair*, 2> pairs{&one, &two};
  auto expiry = Clock::now() + std::chrono::seconds(10);
  Pool pool;
  for (unsigned i = 0; i < 2; ++i) {
    auto& pair = *pairs[i];
    require(pair.establish(), "handshake");
    send[i] = sender.admit(i, {forward, expiry, balanced}, std::make_unique<Endpoint>(std::move(pair.client)));
    recv[i] = receiver.admit(i, {reverse, expiry, balanced}, std::make_unique<Endpoint>(std::move(pair.server)));
  }
  // Overwrite the same slot before either consumer drains its record.
  for (unsigned round = 0; round < 4; ++round) {
    for (unsigned i = 0; i < 2; ++i) {
      auto p = synthetic(pool, 0, i ? 64 : 1429);
      write16(pool.writable(0), 28, round * 2 + i);
      require(sender.transmit(send[i], pool, std::span(&p, 1)) == 1, "shared send");
    }
    pool.writable(0).fill(0);
    for (unsigned i : {1u, 0u}) {
      require(pairs[i]->link.b.readable(100), "shared receive");
      require(receiver.receive(recv[i],
                               [&](auto packets) {
                                 require(packets.size() == 1 && packets[0].size() == (i ? 64 : 1429) &&
                                             read16(packets[0], 28) == round * 2 + i,
                                         "peer isolation");
                               }) == 1,
              "shared delivery");
    }
  }
}
void expiry_tests() {
  Worker<Channel, Manual> worker(3, 3);
  Lease lease{forward, Manual::now() + std::chrono::seconds(1), balanced};
  require(!worker.current(0) && !worker.current(3) && worker.next_generation(0) == 1 &&
              !worker.next_generation(3), "empty slot and range");
  auto wrong = lease;
  wrong.carrier = Carrier::stream;
  require(!worker.admit(0, wrong, std::make_unique<Channel>()), "no implicit transport fallback");
  auto a = worker.admit(0, lease, std::make_unique<Channel>());
  auto b = worker.admit(1, lease, std::make_unique<Channel>());
  auto c = worker.admit(2, lease, std::make_unique<Channel>());
  require(a && b && c && worker.sweep(0) == 0, "active");
  require(worker.current(0).generation == a.generation && worker.next_generation(0) == a.generation + 1,
          "registered generation");
  unsigned configured = 0;
  auto apply = [&](Channel&) { ++configured; };
  require(worker.configure(a, apply) && !worker.configure({9, 0, a.generation}, apply) &&
              !worker.configure({a.worker, a.slot, a.generation + 1}, apply) && configured == 1,
          "configuration ownership");
  Pool pool;
  Packet p = synthetic(pool, 0, 64);
  require(!worker.transmit(a, pool, std::span(&p, 1)) && worker.counters().write_failures == 1 && !worker.revoke(a),
          "retire failed writes");
  bool delivered = false;
  require(!worker.receive(b, [&](auto) { delivered = true; }) && !delivered, "expiry during receive");
  require(!worker.current(0) && !worker.current(1) && !worker.current(2), "no routes after failure or expiry");
  require(worker.sweep(1) == 0 && worker.sweep(1) == 1 && worker.sweep(1) == 1 && worker.sweep(3) == 0,
          "bounded idle expiry");
  require(!worker.transmit(c, pool, std::span(&p, 1)), "stale lease");
  require(!worker.configure(a, apply) && !worker.configure(c, apply) && configured == 1, "stale configuration");
}
}  // namespace
int main() {
  static_assert(Worker<Endpoint>::slot_bytes <= 48, "per-session metadata budget");
  expiry_tests();
  drain_tests();
  shared_pool_tests();
  Credentials c("client", Suite::aes128), s("server", Suite::aes128);
  Pair link(c, s), replacement(c, s);
  Worker<Endpoint> left(1, 1), right(2, 1);
  auto expiry = vpn::Clock::now() + std::chrono::seconds(30);
  require(link.establish() && replacement.establish(), "authenticate");
  auto a = left.admit(0, {forward, expiry, balanced}, std::make_unique<Endpoint>(std::move(link.client)));
  auto b = right.admit(0, {reverse, expiry, balanced}, std::make_unique<Endpoint>(std::move(link.server)));
  require(a && b && !left.revoke(b), "worker ownership");
  Pool tx;
  std::array<Packet, 8> items;
  for (size_t i = 0; i < 8; ++i) items[i] = synthetic(tx, i, 128);
  auto check = [&](std::span<const Bytes> packets) {
    require(packets.size() == 4, "delivery");
    for (size_t i = 0; i < 4; ++i) require(std::ranges::equal(tx.view(items[i]), packets[i]), "content");
  };
  require(left.transmit(a, tx, items) == 4 && link.link.b.readable(100) && right.receive(b, check) == 4,
          "bounded turn");
  require(left.transmit(a, tx, items) == 4, "drop fixture");
  Buffer lost{};
  require(link.link.b.readable(100) && recv(link.link.b.fd(), lost.data(), lost.size(), 0) > 0, "controlled loss");
  require(left.transmit(a, tx, items) == 4 && link.link.b.readable(100) && right.receive(b, check) == 4,
          "resume after loss");
  require(left.revoke(a) && !left.transmit(a, tx, items), "revoked");
  auto next = left.admit(0, {forward, expiry, balanced}, std::make_unique<Endpoint>(std::move(replacement.client)));
  require(next && next.generation != a.generation && !left.revoke(a), "generation");
  require(!left.transmit(a, tx, items) && !left.transmit({1, 99, 1}, tx, items), "stale handle");
  require(left.transmit(next, tx, items) == 4, "replacement");
  require(!right.admit(0, {reverse, expiry, single}, std::make_unique<Endpoint>(std::move(replacement.server))),
          "occupied");
  require(right.counters().delivered == 8 && left.counters().sent == 16, "accounting");
  auto expired = vpn::Clock::now();
  Pair late(c, s);
  require(late.establish() &&
              !left.admit(0, {forward, expired, single}, std::make_unique<Endpoint>(std::move(late.client))),
          "expired");
  puts("worker ownership, lease, delivery, loss and generation tests passed");
}
