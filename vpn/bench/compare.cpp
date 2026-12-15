// Both carriers see the same socket workload. The generator never pumps either tunnel.
#include "tun_fixture.hpp"
#include "session.hpp"
#include "group.hpp"
#include "worker_profile.hpp"
#ifdef FW_NATIVE_GUEST
#include <sys/reboot.h>
#include <atomic>
#include "native_guest.hpp"
#endif
#include <fstream>
#include <thread>
#include <cstdlib>

namespace {
using namespace vpn;
using namespace vpn::lab;

// Isolated namespace. Both outer transports use loopback. This counter
// excludes setup and is not a physical NIC or provider billing counter.
long long loopback_bytes() {
  long long bytes;
  require(bool(std::ifstream("/sys/class/net/lo/statistics/tx_bytes") >> bytes), "loopback tx bytes");
  return bytes;
}

// Outside timed sections. Distinguish executable cache from working memory.
void memory_sample(const char* mode, int trial, const char* phase, int size, int width) {
  if (!std::getenv("FW_MEMORY_REPORT")) return;
  std::ifstream counters("/sys/fs/cgroup/memory.stat");
  std::string key;
  long long bytes, anon = -1, file = -1, kernel = -1;
  while (counters >> key >> bytes) {
    if (key == "anon") anon = bytes;
    if (key == "file") file = bytes;
    if (key == "kernel") kernel = bytes;
  }
  require(anon >= 0 && file >= 0 && kernel >= 0, "missing memory breakdown");
  std::fprintf(stderr, "memory,%s,%d,%s,%d,%d,%lld,%lld,%lld\n",
               mode, trial, phase, size, width, anon, file, kernel);
}

struct Usage {
  long long busy_ticks, memory, available, rss;
  static Usage read() {
    std::string name;
    long long user, nice, sys, idle, wait, irq, softirq, steal, mem, total, resident;
    require(bool(std::ifstream("/proc/stat") >> name >> user >> nice >> sys >> idle >> wait >> irq >> softirq >> steal),
            "cpu");
#ifdef FW_NATIVE_GUEST
    mem = -1; // This guest measures whole-VM available memory instead.
#else
    require(bool(std::ifstream("/sys/fs/cgroup/memory.current") >> mem), "cgroup");
#endif
    require(bool(std::ifstream("/proc/self/statm") >> total >> resident), "rss");
    std::ifstream info("/proc/meminfo");
    long long n;
    std::string unit;
    while (info >> name >> n >> unit)
      if (name == "MemAvailable:")
        return {user + nice + sys + irq + softirq, mem, n * 1024, resident * sysconf(_SC_PAGESIZE)};
    throw std::runtime_error("meminfo");
  }
};

struct Forwarder {
  Tun tun;
  Worker<Endpoint> worker;
  Handle handle;
  const Socket& udp;
  Forwarder(int id, Endpoint&& endpoint, const Socket& socket, Policy policy) : tun(id), worker(id, 1), udp(socket) {
    Route route = id == 1 ? path : Route{path.destination, path.source};
    handle = worker.admit(0, {route, Time::now() + std::chrono::minutes(3), policy},
                          std::make_unique<Endpoint>(std::move(endpoint)));
    require(bool(handle), "admit");
  }
  void run(std::stop_token stop) {
    Pool pool;
    std::array<Packet, max_batch> packets;
    pollfd fds[] = {{tun.fd(), POLLIN, 0}, {udp.fd(), POLLIN, 0}};
    while (!stop.stop_requested()) {
      require(poll(fds, 2, 100) >= 0, "poll");
      if (fds[0].revents & POLLIN) {
        size_t n = 0;
        for (; n < max_batch; ++n) {
          auto& buf = pool.writable(n);
          auto len = ::read(tun.fd(), buf.data(), buf.size());
          if (len < 0 && errno == EAGAIN) break;
          require(len >= 28 && len <= 1420, "inner packet");
          packets[n] = {uint16_t(n), uint16_t(len)};
        }
        auto pending = std::span(packets).first(n);
        while (!pending.empty()) {
          auto sent = worker.transmit(handle, pool, pending);
          require(sent > 0, "transmit");
          pending = pending.subspan(sent);
        }
      }
      if (fds[1].revents & POLLIN) {
        for (size_t n = 0; n < max_batch; ++n) {
          auto delivered = worker.receive(handle, [&](std::span<const Bytes> group) {
            for (auto p : group) require(::write(tun.fd(), p.data(), p.size()) == ssize_t(p.size()), "TUN delivery");
          });
          if (!delivered) break;
        }
      }
    }
  }
};

struct Tunnel {
  Credentials c, s;
  Pair pair;
  std::unique_ptr<Forwarder> a, b;
  std::jthread left, right;
  Tunnel(Suite suite, Policy policy) : c("client", suite), s("server", suite), pair(c, s) {
    require(pair.establish(), "DTLS");
    a = std::make_unique<Forwarder>(1, std::move(pair.client), pair.link.a, policy);
    b = std::make_unique<Forwarder>(2, std::move(pair.server), pair.link.b, policy);
    left = std::jthread([this](std::stop_token st) { a->run(st); });
    right = std::jthread([this](std::stop_token st) { b->run(st); });
  }
};

struct Generator {
  Socket a, b;
  sockaddr_in left = endpoint(a.fd(), 1), right = endpoint(b.fd(), 2);
  std::array<Byte, 1500> packet{}, received{};
  int next = 0;

  uint64_t burst(bool reverse, int size, int width) {
    auto& src = reverse ? b : a;
    auto& dst = reverse ? a : b;
    auto& target = reverse ? left : right;
    uint64_t seen = 0, bytes = 0;
    for (int j = 0; j < width; ++j) {
      int id = next + j, len = size_at(size, id) - 28;
      std::memcpy(packet.data(), &id, sizeof(id));
      require(
          sendto(src.fd(), packet.data(), len, 0, reinterpret_cast<const sockaddr*>(&target), sizeof(target)) == len,
          "send");
      bytes += len + 28;
    }
    for (int j = 0; j < width; ++j) {
      int len = recv(dst.fd(), received.data(), received.size(), 0);
      if (len < 0 && errno == EAGAIN) {
        require(dst.readable(1500), "timeout or packet loss");
        len = recv(dst.fd(), received.data(), received.size(), 0);
      }
      require(len >= 4, "short receive");
      int id;
      std::memcpy(&id, received.data(), sizeof(id));
      require(id >= next && id < next + width && len == size_at(size, id) - 28, "id/length");
      uint64_t bit = uint64_t{1} << (id - next);
      require(!(seen & bit), "duplicate");
      seen |= bit;
    }
    next += width;
    return bytes;
  }
};
struct Result {
  std::vector<int64_t> ns;
  Result() : ns(250000) { ns.clear(); }
};

void run_case(const char* label, int trial, const Usage& base, double noise, Generator& g, Result& out, int size,
              int width, const char* kind) {
  bool rtt = width == 1;
  bool paced = !strcmp(kind, "paced");
  bool trains = !strcmp(kind, "trains");
  // Mixed inner traffic is 564 bytes on average. Pace 16-packet bursts to 100 Mb/s.
  const auto duration = std::chrono::milliseconds(paced ? 4000 : 1500);
  auto cycle = [&](int i) {
    if (rtt) return g.burst(false, size, 1) + g.burst(true, size, 1);
    return g.burst(i % 2, size, width);
  };
  g.next = 0;
  for (int i = 0; i < 192; ++i) cycle(i);
  g.next = 0;
  out.ns.clear();
  WorkerProfile profile(label);
  auto start_bytes = loopback_bytes();
  auto before = Usage::read();
  auto cpu = std::clock();
  auto start = Time::now(), now = start;
  uint64_t bytes = 0;
  do {
    if (paced) std::this_thread::sleep_until(start + std::chrono::nanoseconds(bytes * 80));
    auto from = Time::now();
    bytes += cycle(int(out.ns.size()));
    now = Time::now();
    out.ns.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(now - from).count());
    // Repeat at equal mean load but avoid sub-millisecond pacing and its tick-accounting bias.
    if (trains && g.next % 4096 == 0) {
      std::this_thread::sleep_until(start + std::chrono::nanoseconds(bytes * 80));
      now = Time::now();
    }
  } while (trains ? g.next < 98304 : now - start < duration);
  double process = double(std::clock() - cpu) / CLOCKS_PER_SEC;
  auto after = Usage::read();
  auto tx = loopback_bytes() - start_bytes;
  profile.finish(trial, kind, size, width, g.next);
  require(tx > 0, "missing outer traffic");
  double seconds = std::chrono::duration<double>(now - start).count();
  double busy = double(after.busy_ticks - before.busy_ticks) / sysconf(_SC_CLK_TCK) / seconds;
  std::sort(out.ns.begin(), out.ns.end());
  auto q = [&](size_t p) { return out.ns[(out.ns.size() - 1) * p / 1000] / 1e3; };
  double rate = bytes * 8e-9 / seconds;
  printf("%s,%d,%s,%d,%d,%d,%llu,%.6f,%.6f,%.5f,%.5f,%.5f,%.5f,%.3f,%.3f,%.3f,%lld,%lld,%lld,%lld,%lld,%lld,%lld\n", label,
         trial, kind, size, width, g.next, (unsigned long long)bytes, seconds, rate, busy, noise, (busy - noise) / rate,
         process / seconds, q(500), q(950), q(990), base.memory, after.memory, base.available, after.available,
         base.rss, after.rss, tx);
  fflush(stdout);
  memory_sample(label, trial, kind, size, width);
}
}  // namespace

#ifdef FW_NATIVE_GUEST
static int compare(int argc, char** argv) {
#else
int main(int argc, char** argv) {
#endif
  const char* marker = std::getenv("FORTIS_DISPOSABLE_LAB");
  require(marker && !strcmp(marker, "yes") && argc == 4, "lab only");
  check_namespace();
  const std::string label = argv[1];
  const int trial = std::stoi(argv[2]);
  Result out;
  auto ticks = sysconf(_SC_CLK_TCK);
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  auto initial = Usage::read();
  auto t = Time::now();
  std::this_thread::sleep_for(std::chrono::milliseconds(750));
  auto base = Usage::read();
  double noise =
      (base.busy_ticks - initial.busy_ticks) / double(ticks) / std::chrono::duration<double>(Time::now() - t).count();
  memory_sample(argv[1], trial, "base", 0, 0);
  std::unique_ptr<Tunnel> tunnel;
  std::unique_ptr<Tun> left, right;
  std::unique_ptr<Group> active;
#ifdef FW_NATIVE_GUEST
  std::unique_ptr<NativeSession> session;
  if (label == "kernel") session = std::make_unique<NativeSession>();
  else
#endif
  if (label == "fortiswire") {
    left = std::make_unique<Tun>(1);
    right = std::make_unique<Tun>(2);
    active = std::make_unique<Group>(*left, *right, 1, Steady::now() + std::chrono::minutes(3));
    active->activate();
  } else if (label == "wireguard") require(std::system("/bin/sh /work/setup.sh setup-only") == 0, "kernel setup");
  else if (label == "balanced") tunnel = std::make_unique<Tunnel>(Suite::aes128, balanced);
  else if (label == "chacha") tunnel = std::make_unique<Tunnel>(Suite::chacha, single);
  else if (label == "aes128") tunnel = std::make_unique<Tunnel>(Suite::aes128, single);
  else throw std::invalid_argument("unknown protocol");
#ifdef FW_NATIVE_GUEST
  if (session && !strcmp(argv[3], "stress")) { stress_session(*session); return 0; }
  if (session && !strcmp(argv[3], "leases")) { check_leases(*session); return 0; }
#endif
  Generator g;
  // Fresh process for each group keeps the session below its record limit.
#ifdef FW_NATIVE_GUEST
  if (!strcmp(argv[3], "mixed")) run_case(argv[1], trial, base, noise, g, out, 0, 64, "burst");
  else if (!strcmp(argv[3], "latency")) run_case(argv[1], trial, base, noise, g, out, 64, 1, "rtt");
  else if (!strcmp(argv[3], "large")) run_case(argv[1], trial, base, noise, g, out, 1400, 64, "burst");
  else if (!strcmp(argv[3], "small")) run_case(argv[1], trial, base, noise, g, out, 64, 64, "burst");
  else
#endif
  if (!strcmp(argv[3], "main")) {
    run_case(argv[1], trial, base, noise, g, out, 64, 1, "rtt");
    run_case(argv[1], trial, base, noise, g, out, 0, 64, "burst");
    run_case(argv[1], trial, base, noise, g, out, 0, 16, "burst");
    run_case(argv[1], trial, base, noise, g, out, 0, 16, "paced");
  } else if (!strcmp(argv[3], "sizes")) {
    for (int size : {64, 1400}) run_case(argv[1], trial, base, noise, g, out, size, 64, "burst");
  } else if (!strcmp(argv[3], "equal")) {
    run_case(argv[1], trial, base, noise, g, out, 0, 64, "trains");
  } else throw std::invalid_argument("unknown workload");
  return 0;
}
#ifdef FW_NATIVE_GUEST
int main(int argc, char** argv) {
  if (getpid()!=1) return 2;
  try {
    compare(argc, argv);
    if (!strcmp(argv[1], "wireguard"))
      require(std::system("/bin/sh /work/verify.sh")==0, "WireGuard transfer");
    std::fprintf(stderr,"NATIVE-PASS\n");
  } catch (const std::exception& e) {
    std::fprintf(stderr,"NATIVE-FAIL %s (%s)\n", e.what(),strerror(errno));
  }
  reboot(RB_POWER_OFF);
  return 1;
}
#endif
