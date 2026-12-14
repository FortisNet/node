#include "tun_fixture.hpp"
#include "child.hpp"
#include "placement.hpp"
#include <fstream>
#include <numeric>
#include <string>
#include <ctime>

namespace {
constexpr unsigned flows = 64;

struct Lane {
  Link link;
  Child server, client;
  Lane(int left, int right, int cpu_a, int cpu_b, const char* policy)
      : server("server", link.b.fd(), right, cpu_b, policy), client("client", link.a.fd(), left, cpu_a, policy) {
    require(server.ready() && client.ready(), "lane handshake");
  }
};
long long cpu(pid_t pid) {
  clockid_t clock{};
  timespec t{};
  require(clock_getcpuclockid(pid, &clock) == 0 && clock_gettime(clock, &t) == 0, "process clock");
  return t.tv_sec * 1000000000LL + t.tv_nsec;
}
long pss(pid_t pid) {
  std::ifstream stat("/proc/" + std::to_string(pid) + "/smaps_rollup");
  std::string line;
  while (std::getline(stat, line)) {
    long kb = 0;
    if (std::sscanf(line.c_str(), "Pss: %ld kB", &kb) == 1 && kb > 0) return kb * 1024;
  }
  throw std::runtime_error("worker PSS unavailable");
}
struct Side {
  Socket sink;
  sockaddr_in dest;
  std::array<Socket, flows> sources;
  explicit Side(int id) : dest(endpoint(sink.fd(), id)) {
    for (unsigned i = 0; i < flows; ++i) endpoint(sources[i].fd(), id, i + 1);
  }
};
struct Traffic {
  Side a{1}, b{2};
  std::array<Byte, 1400> data{}, received{};
  unsigned sequence = 0;
  unsigned fixed_size = 0;
  // Rotate the source ports to vary flow count without changing payload sizes.
  unsigned send_group(bool reverse, unsigned width, unsigned active, unsigned base) {
    auto& src = reverse ? b : a;
    auto& dst = reverse ? a : b;
    unsigned total = 0;
    for (unsigned i = 0; i < width; ++i) {
      auto id = base + i;
      unsigned bytes = size_at(fixed_size, id);
      std::memcpy(data.data(), &id, sizeof(id));
      data[4] = reverse;
      require(sendto(src.sources[i % active].fd(), data.data(), bytes - 28, 0, reinterpret_cast<sockaddr*>(&dst.dest),
                     sizeof(dst.dest)) == ssize_t(bytes - 28),
              "generator");
      total += bytes;
    }
    return total;
  }
  void receive_group(bool reverse, unsigned width, unsigned active, unsigned base) {
    auto& src = reverse ? b : a;
    auto& dst = reverse ? a : b;
    uint64_t seen = 0;
    for (unsigned i = 0; i < width; ++i) {
      sockaddr_in from{};
      socklen_t size = sizeof(from);
      auto get = [&] {
        return recvfrom(dst.sink.fd(), received.data(), received.size(), MSG_TRUNC, reinterpret_cast<sockaddr*>(&from),
                        &size);
      };
      auto n = get();
      if (n < 0 && errno == EAGAIN) {
        require(dst.sink.readable(1500), "packet loss");
        n = get();
      }
      unsigned id = 0;
      std::memcpy(&id, received.data(), sizeof(id));
      require(n >= 5 && id >= base && id < base + width && n == size_at(fixed_size, id) - 28 &&
                  received[4] == reverse && from.sin_addr.s_addr == src.dest.sin_addr.s_addr &&
                  ntohs(from.sin_port) == ntohs(src.dest.sin_port) + 2 * (1 + (id - base) % active),
              "delivery");
      uint64_t bit = uint64_t{1} << (id - base);
      require(!(seen & bit), "duplicate");
      seen |= bit;
    }
  }
  unsigned burst(bool reverse, unsigned width, unsigned active) {
    auto total = send_group(reverse, width, active, sequence);
    receive_group(reverse, width, active, sequence);
    sequence += width;
    return total;
  }
  // Both directions have outstanding work before either is drained.
  unsigned duplex(bool reverse) {
    auto total = send_group(reverse, 32, 32, sequence);
    total += send_group(!reverse, 32, 32, sequence + 32);
    receive_group(reverse, 32, 32, sequence);
    receive_group(!reverse, 32, 32, sequence + 32);
    sequence += 64;
    return total;
  }
};

void measure(Traffic& traffic, const std::vector<std::unique_ptr<Lane>>& lanes, bool pinned, bool batch, unsigned trial,
             unsigned width, unsigned active) {
  const unsigned rounds = width == 1 ? 4096 : 1536;
  auto cycle = [&](unsigned i) {
    if (width == 1) return traffic.burst(false, 1, 1) + traffic.burst(true, 1, 1);
    if (width == 32) return traffic.duplex(i % 2);
    return traffic.burst(i % 2, width, active);
  };
  for (unsigned i = 0; i < 128; ++i) cycle(i);
  std::vector<long long> samples(rounds), usage;
  auto cost = [](auto& lane) { return cpu(lane->client.pid) + cpu(lane->server.pid); };
  for (auto& lane : lanes) usage.push_back(cost(lane));
  unsigned long long bytes = 0;
  auto generator = cpu(0);
  auto start = Clock::now();
  for (unsigned i = 0; i < rounds; ++i) {
    auto before = Clock::now();
    bytes += cycle(i);
    samples[i] = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - before).count();
  }
  auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
  generator = cpu(0) - generator;
  long memory = 0;
  for (size_t i = 0; i < lanes.size(); ++i) usage[i] = cost(lanes[i]) - usage[i];
  for (auto& lane : lanes) memory += pss(lane->client.pid) + pss(lane->server.pid);
  std::sort(samples.begin(), samples.end());
  auto workers = std::accumulate(usage.begin(), usage.end(), 0LL);
  printf("%u,%zu,%d,%d,%u,%u,%u,%llu,%lld,%lld,%lld,%ld,%lld,%lld,%lld\n", trial, lanes.size(), int(pinned), int(batch),
         width, active, rounds, bytes, (long long)ns, workers, generator, memory, samples[(rounds - 1) / 2],
         samples[(rounds * 99 - 1) / 100], *std::max_element(usage.begin(), usage.end()));
  fflush(stdout);
}
}  // namespace
int main(int argc, char** argv) {
  alarm(45);
  auto* lab = getenv("FORTIS_DISPOSABLE_LAB");
  require(lab && !strcmp(lab, "yes") && argc == 5, "disposable lab only");
  check_namespace();
  unsigned count = Tun::checked_count(std::stoul(argv[1]));
  bool pinned = std::string_view(argv[2]) == "pinned";
  bool segments = std::string_view(argv[4]) == "segments";
  bool automatic = std::string_view(argv[4]) == "adaptive";
  bool experiment = automatic || segments || std::string_view(argv[4]) == "reference";
  bool batch = experiment || std::string_view(argv[4]) == "batch";
  require((pinned || std::string_view(argv[2]) == "auto") && (batch || std::string_view(argv[4]) == "normal"),
          "policy");
  cpu_set_t allowed;
  require(sched_getaffinity(0, sizeof(allowed), &allowed) == 0, "allowed CPUs");
  Placement placement(allowed, count, pinned);
  Tun left(1, count), right(2, count);
  const char* policy = automatic ? "--auto" : segments ? "--segments" : batch ? "--batch" : "--scalar";
  std::vector<std::unique_ptr<Lane>> lanes;
  for (unsigned i = 0; i < count; ++i)
    lanes.push_back(
        std::make_unique<Lane>(left.fd(i), right.fd(i), placement.worker(i, false), placement.worker(i, true), policy));
  for (auto& lane : lanes) {
    lane->server.activate();
    lane->client.activate();
  }
  // Keep generator placement identical across policies.
  cpu_set_t mask;
  CPU_ZERO(&mask);
  CPU_SET(placement.generator(), &mask);
  require(sched_setaffinity(0, sizeof(mask), &mask) == 0, "generator placement");
  Traffic traffic;
  unsigned trial = std::stoul(argv[3]);
  if (experiment) {
    for (unsigned size : {0, 64, 512, 1400}) {
      traffic.fixed_size = size;
      std::printf("%u,%u,", unsigned(segments || automatic), size);
      measure(traffic, lanes, pinned, batch, trial, 64, 64);
    }
    traffic.fixed_size = 0;
    std::printf("%u,0,", unsigned(segments || automatic));
    measure(traffic, lanes, pinned, batch, trial, 32, 32);
    std::printf("%u,0,", unsigned(segments || automatic));
    measure(traffic, lanes, pinned, batch, trial, 1, 1);
  } else {
    measure(traffic, lanes, pinned, batch, trial, 1, 1);
    measure(traffic, lanes, pinned, batch, trial, 64, 1);
    measure(traffic, lanes, pinned, batch, trial, 64, 64);
    measure(traffic, lanes, pinned, batch, trial, 32, 32);
  }
  for (auto& lane : lanes) require(lane->client.stop() == 0 && lane->server.stop() == 0, "worker failure");
}
