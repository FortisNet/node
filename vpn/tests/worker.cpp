#include "fixture.hpp"
#include "session.hpp"
#include "worker.hpp"
#include <cstdio>

using namespace vpn;
using namespace vpn::lab;

int main() {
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
