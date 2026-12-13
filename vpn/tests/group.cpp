#include "tun_fixture.hpp"
#include "group.hpp"
#include "adaptive.hpp"
#include <csignal>
using namespace std::chrono_literals;
namespace {
void grants() {
  require(DrainReport{2, 3}.matches({3, 2}) && !DrainReport{2, 3}.matches({3, 1}) &&
              !DrainReport{2, 3}.matches({2, 2}), "incomplete drain");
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
// A separate sender keeps both flows live while replacements authenticate.
// It inherits only disposable lab resources and exits before group teardown.
void live_handover(Topology& group) {
  Socket a, b;
  auto x = endpoint(a.fd(), 1), y = endpoint(b.fd(), 2);
  int signals[2];
  require(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, signals) == 0, "sender channel");
  auto pid = fork();
  require(pid >= 0, "sender fork");
  if (!pid) {
    close(signals[0]);
    auto emit = [&](uint32_t i) {
      if (sendto(a.fd(), &i, sizeof(i), 0, reinterpret_cast<sockaddr*>(&y), sizeof(y)) != sizeof(i) ||
          sendto(b.fd(), &i, sizeof(i), 0, reinterpret_cast<sockaddr*>(&x), sizeof(x)) != sizeof(i))
        _exit(1);
    };
    uint32_t count = 0;
    pollfd fd{signals[1], POLLIN, 0};
    do {
      emit(count++);
      if (count >= 96) _exit(2);
    } while (poll(&fd, 1, 12) == 0);
    // Consume the pause command before closing. Unread data on the local
    // channel can cause a reset to race delivery of the final count.
    char command{};
    if (fd.revents != POLLIN || recv(signals[1], &command, 1, MSG_TRUNC) != 1 || command != 'P') _exit(3);
    for (int i = 0; i < 8; ++i) emit(count++);
    _exit(send(signals[1], &count, sizeof(count), MSG_NOSIGNAL) == sizeof(count) ? 0 : 4);
  }
  close(signals[1]);
  require(a.readable(1000) && b.readable(1000), "pre-handover delivery");
  uint32_t count{};
  group.workers.renew(group.left, group.right, [&] {
    pollfd fd{signals[0], POLLIN, 0};
    require(send(signals[0], "P", 1, MSG_NOSIGNAL) == 1 && poll(&fd, 1, 500) == 1 &&
                recv(signals[0], &count, sizeof(count), MSG_TRUNC) == sizeof(count), "live producer");
  });
  close(signals[0]);
  int status{};
  require(waitpid(pid, &status, 0) == pid && status == 0 && count >= 9, "producer exit");
  for (auto* sink : {&a, &b}) {
    for (uint32_t i = 0; i < count; ++i) {
      uint32_t value{};
      require(sink->readable(1000) && recv(sink->fd(), &value, sizeof(value), MSG_TRUNC) == sizeof(value) &&
                  value == i, "live handover sequence");
    }
    require(!sink->readable(10), "duplicate delivery");
  }
}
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
      Socket sink, source;
      auto addr = endpoint(sink.fd(), 2);
      endpoint(source.fd(), 1, 50);
      group->workers.renew(group->left, group->right, [&] {
        for (Byte i = 0; i < 16; ++i)
          require(sendto(source.fd(), &i, 1, 0, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 1, "queued");
        require(!sink.readable(0), "old generation read queued traffic");
      });
      for (Byte i = 0; i < 16; ++i) {
        Byte value{};
        require(sink.readable(1000) && recv(sink.fd(), &value, 1, MSG_TRUNC) == 1 && value == i, "handover");
      }
      require(pid != group->workers.first_worker(), "unchanged generation");
    }
    if (turn == 5) {
      require(kill(group->workers.first_worker(), SIGKILL) == 0, "worker fault");
      require(!group->workers.healthy(2000) && !group->workers.healthy(), "partial group survived");
      group.reset();
      group = std::make_unique<Topology>(count, expiry);
    }
  }
  for (int i = 0; i < 3; ++i) live_handover(*group);
  puts("Three bidirectional handovers passed with an independent producer");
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
