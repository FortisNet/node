#include "fixture.hpp"
#include "session.hpp"
#include "worker.hpp"
#include <thread>
#include <cstdio>
#include <charconv>
#include <string_view>
using namespace vpn;
using namespace vpn::lab;

namespace {
void exercise(int rounds) {
  Credentials c("client", Suite::aes128), s("server", Suite::aes128);
  Pool pool;
  std::array<Packet, 4> q{};
  for (int i = 0; i < 4; ++i) q[i] = synthetic(pool, i, 128);
  Buffer record{};
  const auto n = encode(pool, q, forward, balanced, record);
  std::array<Byte, 16384> scratch{};
  for (int round = 0; round < rounds; ++round) {
    Pair pair(c, s);
    require(pair.establish(), "establish");
    for (int i = 0; i < 1024; ++i) {
      // Change application data without touching the IPv4 header.
      record[n.length - 1] = Byte(i);
      require(pair.client.write(Bytes(record).first(n.length)), "write");
#ifdef __APPLE__
      require(pair.link.b.readable(1000), "delayed loopback");
#endif
      if (i % 31 == 0) {
        Buffer lost;
        require(recv(pair.link.b.fd(), lost.data(), lost.size(), 0) > 0, "loss");
        continue;
      }
      Bytes plain = pair.server.read(scratch);
      auto d = decode(plain, forward);
      require(d.count == 4 && d.members[3].back() == Byte(i), "payload");
    }
  }
}
}  // namespace
int main(int argc, char** argv) {
  int rounds = 4;
  if (argc == 2) {
    std::string_view arg(argv[1]);
    auto [end, ec] = std::from_chars(arg.begin(), arg.end(), rounds);
    require(ec == std::errc{} && end == arg.end() && rounds > 0 && rounds <= 100000, "rounds");
  }
  auto start = Time::now();
  {
    std::array<std::jthread, 4> workers;
    for (auto& w : workers) w = std::jthread([&] { exercise(rounds); });
  }
  printf("workers=4 sessions=%d records=%lld deliberate_drops=%lld elapsed_ms=%lld\n", rounds * 4, rounds * 4096LL,
         rounds * 4LL * 34,
         (long long)std::chrono::duration_cast<std::chrono::milliseconds>(Time::now() - start).count());
}
