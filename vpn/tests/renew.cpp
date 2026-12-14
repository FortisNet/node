#include "fixture.hpp"
#include "session.hpp"
#include "worker.hpp"
#include <cerrno>
#include <cstdio>
using namespace vpn;
using namespace vpn::lab;

namespace {
struct Manual {
  inline static Clock::time_point value = Clock::now();
  static auto now() { return value; }
};
void closed(int fd) {
  errno = 0;
  require(fcntl(fd, F_GETFD) == -1 && errno == EBADF, "descriptor retained");
}
void lifecycle() {
  Credentials client("client", Suite::aes128), alternate("alternate", Suite::aes128), server("server", Suite::aes128);
  Worker<Endpoint, Manual> worker(1, 1);
  const auto deadline = Manual::now() + std::chrono::seconds(10);
  Pair active(client, server);
  require(active.establish(), "first handshake");
  int oldfd = active.link.b.fd();
  auto h = worker.admit(0, {reverse, deadline, single}, active.take_server());
  require(h && !active.server.ready() && active.link.b.fd() == -1, "ownership transfer");
  Pair wrong(alternate, server);
  require(wrong.establish(), "second valid certificate, same subject");
  int rejected = wrong.link.b.fd();
  require(!worker.renew(h, wrong.take_server()), "identity change");
  closed(rejected);
  Pair pending(client, server);
  require(!worker.renew(h, std::make_unique<Endpoint>(std::move(pending.server))), "incomplete");
  Pool pool;
  std::array<Packet, 2> queue{synthetic(pool, 0, 64), synthetic(pool, 1, 64)};
  auto check = [&](Pair& p, int fd, Policy policy, bool allowed) {
    Buffer record;
    auto r = encode(pool, queue, forward, policy, record);
    require(p.client.write(Bytes(record).first(r.length)), "request");
    pollfd event{fd, POLLIN, 0};
    require(poll(&event, 1, 500) == 1, "delivery");
    unsigned calls = 0;
    auto n = worker.receive(h, [&](auto members) {
      ++calls;
      require(members.size() == 1, "single");
    });
    require(n == size_t(allowed) && calls == unsigned(allowed), "lease enforcement");
  };
  check(active, oldfd, balanced, false);
  check(active, oldfd, {1, 128}, false);
  check(active, oldfd, single, true);
  Pair fresh(client, server);
  require(fresh.establish(), "fresh");
  auto stale = h;
  int fd = fresh.link.b.fd();
  h = worker.renew(h, fresh.take_server());
  require(h && h.generation != stale.generation && !worker.revoke(stale), "generation");
  closed(oldfd);
  check(fresh, fd, balanced, false);
  check(fresh, fd, single, true);
  Manual::value = deadline;
  require(worker.sweep(1) == 1 && !worker.revoke(h), "unchanged expiry");
  closed(fd);
}
}  // namespace
int main() {
  lifecycle();
  puts("ownership, renewal, identity, profile, expiry and descriptor checks passed");
}
