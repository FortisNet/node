// Queue identical completed writes before timing either receive loop.
#include "fixture.hpp"
#include "receiver.hpp"
#include <cstdio>
using namespace vpn;
using namespace vpn::lab;
namespace {
constexpr unsigned peers = 1000;
long long cpu_ns() {
  timespec t{};
  require(clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) == 0, "cpu clock");
  return t.tv_sec * 1000000000LL + t.tv_nsec;
}

class PollReceiver {
  Worker<Endpoint> worker_{1, peers};
  std::array<pollfd, peers> fds_{};
  std::array<Handle, peers> handles_{};
  Time::time_point sweep_{};

 public:
  Handle admit(unsigned i, Lease lease, const PeerCertificate& pin, std::unique_ptr<Endpoint> endpoint) {
    require(endpoint->authorized_server(pin), "identity");
    fds_[i] = {endpoint->owned_fd(), POLLIN, 0};
    return handles_[i] = worker_.admit(i, lease, std::move(endpoint));
  }
  template <class Consumer>
  size_t turn(int timeout, Consumer receive) {
    auto now = Time::now();
    if (now >= sweep_) {
      worker_.sweep(128);
      sweep_ = now + std::chrono::milliseconds(10);
    }
    require(poll(fds_.data(), fds_.size(), timeout) >= 0, "poll");
    size_t count = 0;
    for (unsigned i = 0; i < peers; ++i)
      if (fds_[i].revents & POLLIN)
        count += worker_.receive(handles_[i], [&](auto packets) { receive(handles_[i], packets); });
    return count;
  }
};
template <class Scheduler>
void exercise(const char* mode, Scheduler& rx) {
  Credentials c("client", Suite::aes128), s("server", Suite::aes128);
  PeerCertificate pin("client.pem");
  std::vector<std::unique_ptr<Endpoint>> clients;
  Lease lease{reverse, Time::now() + std::chrono::minutes(2), single};
  for (unsigned i = 0; i < peers; ++i) {
    Pair pair(c, s);
    require(pair.establish() && rx.admit(i, lease, pin, pair.take_server()), "admit");
    clients.push_back(pair.take_client());
  }
  Pool pool;
  Packet packet = synthetic(pool, 0, 256);
  Buffer buf;
  std::array<unsigned, peers> seen{};
  unsigned sequence = 0;
  for (unsigned active : {1u, 10u, 100u, peers}) {
    unsigned rounds = std::max(64u, 10000 / active);
    long long total = 0;
    for (unsigned r = 0; r < rounds + 16; ++r) {
      ++sequence;
      for (unsigned k = 0; k < active; ++k) {
        auto i = (sequence * 47 + k * 37) % peers;
        write16(pool.writable(0), 28, i);
        write16(pool.writable(0), 30, sequence);
        auto enc = encode(pool, std::span(&packet, 1), forward, single, buf);
        require(clients[i]->write(Bytes(buf).first(enc.length)), "enqueue");
      }
      auto begin = cpu_ns();
      size_t received = 0;
      while (received < active) {
        auto n = rx.turn(0, [&](Handle h, auto packets) {
          require(packets.size() == 1 && packets[0].size() == 256 && read16(packets[0], 28) == h.slot &&
                      read16(packets[0], 30) == sequence && seen[h.slot] != sequence,
                  "routing or duplicate");
          seen[h.slot] = sequence;
        });
        require(n > 0 && n <= active - received, "incomplete delivery");
        received += n;
      }
      auto ns = cpu_ns() - begin;
      if (r >= 16) total += ns;
    }
    std::printf("%s,%u,%u,%u,%lld\n", mode, peers, active, rounds, total);
  }
}
}  // namespace
int main(int argc, char** argv) {
  require(argc == 2, "mode");
  std::string mode = argv[1];
  if (mode == "poll") {
    PollReceiver rx;
    exercise("poll", rx);
  } else {
    require(mode == "epoll", "unknown mode");
    Receiver rx(1, peers);
    exercise("epoll", rx);
  }
}
