#include "tun_fixture.hpp"
#include "group.hpp"
#include "adaptive.hpp"
#include <csignal>
using namespace std::chrono_literals;
namespace {
void grants() {
  auto now = Steady::now(), cap = now + 20s;
  auto good = grant(now + 5s);
  require(approved(good, good.size(), cap, now) == now + 5s && approved(grant(now + 30s), good.size(), cap, now) == cap,
          "lease cap");
  require(!approved(grant(now), good.size(), cap, now) && !approved(good, 2, cap, now) &&
              !approved(good, good.size() + 1, cap, now),
          "invalid lease");
  good[0] = 'X';
  require(!approved(good, 1, cap, now), "wrong command");
}
void demand() {
  QueueDemand q;
  for (int i = 0; i < 10; ++i) {
    require(q.observe(64, 1, 8) == 1 && q.observe(64, 64, 4) == 1, "resources");
    require(q.observe(64, 64, 8) == 1, "transient");
  }
  require(q.observe(64, 64, 8) == 1 && q.observe(64, 64, 8) == 2, "sustained demand");
  for (int i = 0; i < 7; ++i) require(q.observe(1, 1, 8) == 2, "cooldown");
  require(q.observe(1, 1, 8) == 1, "shrink");
}
void burst(unsigned width, unsigned turn) {
  Socket sink;
  auto addr = endpoint(sink.fd(), 2);
  std::array<Socket, 32> sources;
  std::array<Byte, 1372> packet{}, out{};
  for (unsigned i = 0; i < width; ++i) {
    endpoint(sources[i].fd(), 1, i + 1);
    packet[0] = Byte(i);
    packet[1] = Byte(turn);
    require(sendto(sources[i].fd(), packet.data(), packet.size(), 0, reinterpret_cast<sockaddr*>(&addr),
                   sizeof(addr)) == ssize_t(packet.size()),
            "burst");
  }
  uint32_t seen = 0;
  for (unsigned i = 0; i < width; ++i) {
    require(sink.readable(1000) && recv(sink.fd(), out.data(), out.size(), MSG_TRUNC) == ssize_t(out.size()) &&
                out[0] < width && out[1] == turn && !(seen & (1u << out[0])),
            "generation delivery");
    seen |= 1u << out[0];
  }
}
struct Topology {
  Tun left, right;
  Group workers;
  Topology(unsigned count, Steady::time_point expiry)
      : left(1, count), right(2, count), workers(left, right, count, expiry) {
    workers.activate();
  }
};
}  // namespace
int main() {
  alarm(30);
  auto* lab = getenv("FORTIS_DISPOSABLE_LAB");
  require(lab && !strcmp(lab, "yes"), "isolated lab only");
  check_namespace();
  grants();
  demand();
  auto expiry = Steady::now() + 20s;
  QueueDemand demand;
  cpu_set_t cpus;
  require(sched_getaffinity(0, sizeof(cpus), &cpus) == 0, "available CPUs");
  unsigned count = 1;
  auto group = std::make_unique<Topology>(count, expiry);
  for (unsigned turn = 0; turn < 16; ++turn) {
    unsigned width = turn < 7 ? 32 : 1;
    burst(width, turn);
    require(group->workers.healthy(), "unexpected failure");
    auto next = demand.observe(width, width, CPU_COUNT(&cpus));
    if (next != count) {
      group.reset();
      count = next;
      group = std::make_unique<Topology>(count, expiry);
    }
    if (turn == 4) {
      auto pid = group->workers.first_worker();
      group->workers.renew(group->left, group->right);
      require(pid != group->workers.first_worker(), "unchanged generation");
    }
    if (turn == 5) {
      require(kill(group->workers.first_worker(), SIGKILL) == 0, "worker fault");
      require(!group->workers.healthy(2000) && !group->workers.healthy(), "partial group survived");
      group.reset();
      group = std::make_unique<Topology>(count, expiry);
    }
  }
  group.reset();
  Tun left(1), right(2);
  Link link;
  Child client("client", link.a.fd(), left.fd()), server("server", link.b.fd(), right.fd());
  require(client.ready() && server.ready(), "expiry setup");
  auto until = Steady::now() + 250ms;
  client.activate(until);
  server.activate(until);
  pollfd fd{client.channel, POLLIN, 0};
  require(poll(&fd, 1, 2000) == 1 && Steady::now() >= until && client.stop() == 0 && server.stop() == 0, "deadline");
  puts("FortisWire queue demand, generation replacement, worker loss, recovery and expiry passed");
}
