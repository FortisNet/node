#include "session.hpp"
#include "worker.hpp"
#include "fixture.hpp"
#include <cstdio>
#include <fstream>
#include <string>
using namespace vpn;
using namespace vpn::lab;
long resident() {
  long total = 0, pages = 0;
  std::ifstream stat("/proc/self/statm");
  require(bool(stat >> total >> pages), "rss");
  return pages * sysconf(_SC_PAGESIZE);
}
int main(int argc, char** argv) {
  require(argc == 2, "count");
  int count = std::stoi(argv[1]);
  require(count > 0 && count <= 100000, "range");
  Credentials c("client", Suite::aes128), s("server", Suite::aes128);
  {
    Pair warm(c, s);
    require(warm.establish(), "warmup");
  }
  long initial = resident();
  Worker<Endpoint> worker(1, count);
  long configured = resident();
  printf("slots,%d,%zu,%ld,%ld\n", count, worker.slot_bytes, initial, configured);
  if (count > 1000) return 0;
  std::vector<std::unique_ptr<Pair>> peers;
  peers.reserve(count);
  auto start = Time::now();
  for (int i = 0; i < count; ++i) {
    peers.emplace_back(std::make_unique<Pair>(c, s));
    require(peers.back()->establish(), "establish");
  }
  auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(Time::now() - start).count();
  printf("pairs,%d,%lld,%ld,%ld\n", count, (long long)elapsed, configured, resident());
  Pool pool;
  Packet p = synthetic(pool, 0, 64);
  Buffer record;
  auto r = encode(pool, std::span(&p, 1), forward, single, record);
  std::array<Byte, 16384> scratch;
  start = Time::now();
  for (int round = 0; round < 32; ++round)
    for (auto& peer : peers)
      require(
          peer->client.write(Bytes(record).first(r.length)) && decode(peer->server.read(scratch), forward).count == 1,
          "active");
  elapsed = std::chrono::duration_cast<std::chrono::microseconds>(Time::now() - start).count();
  printf("sweep32,%d,%lld,%ld,%ld\n", count, (long long)elapsed, configured, resident());
}
