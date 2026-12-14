#include "session.hpp"
#include "fixture.hpp"
#include "metrics.hpp"
#include <barrier>
#include <thread>
#include <memory>
#include <string>
using namespace vpn;
using namespace vpn::lab;
namespace {
struct Load {
  Pool pool;
  std::array<Packet, 96> descriptors{};
  explicit Load(int size) {
    for (size_t i = 0; i < 24; ++i) synthetic(pool, i, size_at(size, i));
    for (size_t i = 0; i < descriptors.size(); ++i) descriptors[i] = {uint16_t(i % 24), uint16_t(size_at(size, i))};
  }
};

struct Worker {
  Pair pair;
  Buffer frame{};
  std::array<Byte, 16384> scratch{};
  size_t capacity;
  Worker(const Credentials& client, const Credentials& server) : pair(client, server) {
    require(pair.establish(), "establish");
    capacity = pair.client.capacity();
  }
  // Each call processes a ready prefix for one peer. Borrowed output expires on next read.
  Encoded exchange(const Load& load, int index, int remaining, Policy policy) {
    auto ready = std::span(load.descriptors).subspan(index % 24, std::min(remaining, 16));
    auto r = encode(load.pool, ready, forward, policy, std::span(frame).first(capacity));
    require(r.count && pair.client.write(Bytes(frame).first(r.length)), "send");
    auto decoded = decode(pair.server.read(scratch), forward);
    require(decoded.count == r.count, "loss");
    for (size_t i = 0; i < decoded.count; ++i) {
      auto expected = load.pool.view(ready[i]);
      require(decoded.members[i].size() == expected.size() &&
                  !std::memcmp(decoded.members[i].data(), expected.data(), expected.size()),
              "corrupt");
    }
    return r;
  }
};
struct Totals {
  int64_t useful = 0, outer = 0;
};
Totals run(Worker& w, const Load& load, int count, Policy policy, int overhead, Meter* m) {
  Totals total;
  for (int i = 0; i < count;) {
    auto now = Clock::now();
    auto r = w.exchange(load, i, count - i, policy);
    if (m) m->sample(now);
    total.outer += overhead + r.length;
    for (size_t j = 0; j < r.count; ++j) total.useful += load.descriptors[(i++) % 24].length;
  }
  return total;
}
void measure(Suite suite, int threads, int size, Policy policy, int overhead, int trial, const std::string& label) {
  constexpr int count = 24576;
  std::barrier start(threads + 1), finish(threads + 1);
  struct Result {
    Totals total;
    std::unique_ptr<Meter> times;
  };
  std::vector<Result> results(threads);
  std::vector<std::jthread> workers;
  for (auto& result : results)
    workers.emplace_back([&] {
      Credentials client("client", suite), server("server", suite);
      Worker w(client, server);
      Load load(size);
      run(w, load, 1024, policy, overhead, nullptr);
      result.times = std::make_unique<Meter>(count);
      start.arrive_and_wait();
      start.arrive_and_wait();
      result.total = run(w, load, count, policy, overhead, result.times.get());
      finish.arrive_and_wait();
      finish.arrive_and_wait();
    });
  start.arrive_and_wait();
  Meter m(threads * count);
  start.arrive_and_wait();
  finish.arrive_and_wait();
  Totals t;
  for (auto& r : results) {
    t.useful += r.total.useful;
    t.outer += r.total.outer;
    auto& samples = r.times->samples;
    m.samples.insert(m.samples.end(), samples.begin(), samples.end());
  }
  m.report(label, size, trial, count * threads, t.useful, t.outer);
  finish.arrive_and_wait();
}
}  // namespace
int main() {
  header();
  for (auto suite : {Suite::aes128, Suite::aes256, Suite::chacha}) {
    int overhead = suite == Suite::chacha ? 57 : 65;
    std::string prefix = suite == Suite::aes128 ? "aes128" : suite == Suite::aes256 ? "aes256" : "chacha";
    for (int trial = 0; trial < 3; ++trial)
      for (int size : sizes) {
        measure(suite, 1, size, single, overhead, trial, prefix + "-single");
        if (suite != Suite::aes128) continue;
        measure(suite, 1, size, balanced, overhead, trial, "balanced");
        measure(suite, 1, size, enhanced, overhead, trial, "enhanced");
        measure(suite, 1, size, ultra, overhead, trial, "ultra");
        if (!size)
          for (int n : {2, 4, 8}) measure(suite, n, size, balanced, overhead, trial, "balanced-" + std::to_string(n));
      }
  }
}
