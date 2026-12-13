#include "fixture.hpp"
#include "session.hpp"
#include "worker.hpp"
#include <dirent.h>
#include <sys/resource.h>
#include <cstdio>
#include <thread>
using namespace vpn;
using namespace vpn::lab;
namespace {
constexpr unsigned peers = 512, rotations = 16;
unsigned descriptors() {
  DIR* dir = opendir("/proc/self/fd");
  require(dir, "fd inventory");
  unsigned count = 0;
  while (auto* entry = readdir(dir))
    if (entry->d_name[0] != '.') ++count;
  closedir(dir);
  return count - 1;
}
long peak() {
  rusage usage{};
  require(getrusage(RUSAGE_SELF, &usage) == 0, "peak rss");
  return usage.ru_maxrss;
}
void exhaust() {
  // Only constrain this disposable process. Leave one descriptor available
  // to force a partial Link construction and check exception cleanup.
  rlimit saved{};
  require(getrlimit(RLIMIT_NOFILE, &saved) == 0, "limit");
  const auto before = descriptors();
  rlimit low{before + 1, saved.rlim_max};
  require(setrlimit(RLIMIT_NOFILE, &low) == 0, "lower limit");
  bool failed = false;
  try {
    Link link;
  } catch (const std::runtime_error&) { failed = errno == EMFILE; }
  require(setrlimit(RLIMIT_NOFILE, &saved) == 0, "restore limit");
  require(failed && descriptors() == before, "fd exhaustion recovery");
}
}  // namespace
int main() {
  alarm(180);
  Credentials client("client", Suite::aes128), other("alternate", Suite::aes128), server("server", Suite::aes128);
  Worker<Endpoint> tx(1, peers), rx(2, peers);
  Pool pool;
  Packet packet = synthetic(pool, 0, 128);
  std::vector<Handle> left(peers), right(peers);
  {
    Pair warm(client, server);
    require(warm.establish(), "warm");
  }
  const unsigned base = descriptors();
  auto deadline = Time::now() + std::chrono::minutes(3);
  auto deliver = [&](unsigned i, unsigned round) {
    write16(pool.writable(0), 28, i);
    write16(pool.writable(0), 30, round);
    require(tx.transmit(left[i], pool, std::span(&packet, 1)) == 1, "write");
    require(rx.receive(right[i],
                       [&](auto packets) {
                         require(packets.size() == 1 && std::ranges::equal(packets[0], pool.view(packet)),
                                 "identity or sequence");
                       }) == 1,
            "read");
  };
  for (unsigned i = 0; i < peers; ++i) {
    Pair pair(i % 2 ? other : client, server);
    require(pair.establish(), "initial");
    left[i] = tx.admit(i, {forward, deadline, balanced}, pair.take_client());
    right[i] = rx.admit(i, {reverse, deadline, balanced}, pair.take_server());
    deliver(i, 0);
  }
  auto live = descriptors();
  require(live == base + 2 * peers, "live descriptors");
  auto initial_peak = peak();
  std::this_thread::sleep_for(std::chrono::seconds(60));
  for (unsigned i = 0; i < peers; ++i) deliver(i, 1);
  exhaust();
  for (unsigned r = 0; r < rotations; ++r) {
    for (unsigned i = 0; i < peers; ++i) {
      Pair pair(i % 2 ? other : client, server);
      require(pair.establish(), "reconnect");
      auto a = left[i], b = right[i];
      left[i] = tx.renew(a, pair.take_client());
      right[i] = rx.renew(b, pair.take_server());
      require(left[i] && right[i] && !tx.revoke(a) && !rx.revoke(b), "stale handle");
      deliver(i, r + 2);
    }
    require(descriptors() == live, "descriptor drift");
  }
  for (unsigned i = 0; i < peers; ++i) require(tx.revoke(left[i]) && rx.revoke(right[i]), "revoke");
  auto end = descriptors();
  require(end == base, "descriptor leak");
  std::printf("%u,60,%u,%lu,%u,%u,%u,%ld,%ld\n", peers, peers * rotations, (unsigned long)rx.counters().delivered, base,
              live, end, initial_peak, peak());
}
