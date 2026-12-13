#include "fixture.hpp"
#include "session.hpp"
#include "worker.hpp"
#include <cstdio>
#include <fstream>
#include <malloc.h>
#include <sys/wait.h>

using namespace vpn;
using namespace vpn::lab;
namespace {
constexpr unsigned rounds = 16;
constexpr unsigned packet_size = 256;

struct Memory {
  size_t rss, heap, kernel;
};
Memory memory() {
  std::ifstream stats("/sys/fs/cgroup/memory.stat");
  std::string field;
  size_t kernel = 0;
  while (stats >> field >> kernel && field != "kernel") {}
  require(field == "kernel" && kernel, "cgroup v2 kernel accounting");
  std::ifstream file("/proc/self/smaps_rollup");
  std::string line;
  while (std::getline(file, line)) {
    size_t kb;
    if (std::sscanf(line.c_str(), "Rss: %zu kB", &kb) == 1) {
      auto info = mallinfo2();
      return {kb * 1024, info.uordblks + info.hblkhd, kernel};
    }
  }
  throw std::runtime_error("smaps");
}
long cpu_us() {
  timespec t{};
  require(clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t) == 0, "process time");
  return t.tv_sec * 1000000 + t.tv_nsec / 1000;
}
long elapsed(Time::time_point start) {
  return std::chrono::duration_cast<std::chrono::microseconds>(Time::now() - start).count();
}

// The control channel carries only ports and barriers. Each role owns its own UDP sockets.
struct Control {
  int fd;
  uint16_t exchange(uint16_t value = 0) const {
    uint16_t other;
    require(send(fd, &value, sizeof(value), MSG_NOSIGNAL) == sizeof(value) &&
                recv(fd, &other, sizeof(other), MSG_WAITALL) == sizeof(other),
            "control");
    return other;
  }
};
std::unique_ptr<Endpoint> connect_peer(Control control, Socket& socket, Credentials& credentials, bool server) {
  auto addr = socket.bind_local();
  addr.sin_port = control.exchange(addr.sin_port);
  socket.connect_local(addr);
  auto endpoint = std::make_unique<Endpoint>(credentials, socket, server);
  for (int i = 0; i < 64; ++i) {
    require(endpoint->step(), "handshake");
    if (endpoint->ready()) return endpoint;
    require(socket.readable(3000), "handshake timeout");
  }
  throw std::runtime_error("handshake budget");
}

void run(Control control, bool server, unsigned count, BufferMode mode) {
  alarm(180);
  Credentials credentials(server ? "server" : "client", Suite::aes128, mode);
  {
    Socket warm;
    connect_peer(control, warm, credentials, server);
  }
  Pool pool;
  auto route = server ? reverse : forward;
  Packet packet = synthetic(pool, 0, packet_size, route);
  memory();
  control.exchange();
  auto base = memory();
  auto start = Time::now();
  std::vector<Socket> sockets(count);
  Worker<Endpoint> worker(server ? 1 : 2, count);
  std::vector<Handle> handles(count);
  for (unsigned i = 0; i < count; ++i) {
    auto endpoint = connect_peer(control, sockets[i], credentials, server);
    handles[i] = worker.admit(i, {route, Time::now() + std::chrono::minutes(4), balanced}, std::move(endpoint));
    require(bool(handles[i]), "admission");
  }
  control.exchange();
  auto setup = elapsed(start);
  auto idle = memory();
  // Fixed order and one outstanding request per peer bound queue depth.
  auto sweep = [&](unsigned round, std::vector<long>* samples = nullptr) {
    auto transmit = [&](unsigned i) {
      write16(pool.writable(0), 28, i);
      write16(pool.writable(0), 30, round);
      require(worker.transmit(handles[i], pool, std::span(&packet, 1)) == 1, "transmit");
    };
    if (!samples && !server)
      for (unsigned i = 0; i < count; ++i) transmit(i);
    for (unsigned i = 0; i < count; ++i) {
      auto sent = Time::time_point{};
      if (samples && server) {
        sent = Time::now();
        transmit(i);
      }
      auto verify = [&](std::span<const Bytes> packets) {
        require(packets.size() == 1 && packets[0].size() == packet_size && read16(packets[0], 28) == i &&
                    read16(packets[0], 30) == round,
                "peer or sequence mismatch");
      };
      if (worker.receive(handles[i], verify) != 1)
        require(sockets[i].readable(3000) && worker.receive(handles[i], verify) == 1, "receive");
      if (samples && server)
        samples->push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(Time::now() - sent).count());
      else if (server || samples) transmit(i);
    }
  };
  control.exchange();
  sweep(0);
  control.exchange();
  start = Time::now();
  long cpu = cpu_us();
  for (unsigned r = 1; r <= rounds; ++r) sweep(r);
  control.exchange();
  cpu = cpu_us() - cpu;
  auto wall = elapsed(start);
  auto active = memory();
  auto expected = (rounds + 1) * count;
  require(worker.counters().sent == expected && worker.counters().delivered == expected, "accounting");
  control.exchange();
  // Separate unloaded, server-initiated ping-pongs from pipelined throughput.
  std::vector<long> samples;
  samples.reserve(count);
  for (unsigned r = rounds + 1; r <= rounds + 1 + (999 / count); ++r) sweep(r, &samples);
  std::sort(samples.begin(), samples.end());
  if (server)
    std::printf("%s,%u,%u,%u,%ld,%ld,%ld,%zu,%zu,%zu,%zu,%zu,%zu,%zu,%zu,%zu,%ld,%ld\n",
                mode == BufferMode::compact ? "compact" : "library", count, rounds, packet_size, setup, wall, cpu,
                base.rss, idle.rss, active.rss, base.heap, idle.heap, active.heap, base.kernel, idle.kernel,
                active.kernel, samples[(samples.size() - 1) / 2], samples[(samples.size() * 99 - 1) / 100]);
}
}  // namespace
int main(int argc, char** argv) {
  require(argc == 3, "count mode");
  auto count = std::stoul(argv[1]);
  std::string mode = argv[2];
  require(count && count <= 10000 && (mode == "library" || mode == "compact"), "range");
  int fds[2];
  require(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, fds) == 0, "socketpair");
  auto pid = fork();
  require(pid >= 0, "fork");
  close(fds[pid ? 1 : 0]);
  int fd = fds[pid ? 0 : 1];
  run({fd}, pid != 0, count, mode == "compact" ? BufferMode::compact : BufferMode::library);
  close(fd);
  if (pid) {
    int status;
    require(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0, "generator failed");
  }
}
