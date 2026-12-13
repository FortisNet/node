// Supervised Linux lab process. It cannot create a tunnel, install a route,
// discover a remote host or switch to a different transport.
#include "segmented_io.hpp"
#include "worker.hpp"
#include <linux/if_tun.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <cstdio>

namespace {
using namespace vpn;
using namespace vpn::lab;
constexpr int udp = 3, tun = 4, control = 5;
constexpr Route client_path{{192, 0, 2, 1}, {192, 0, 2, 2}};

void validate_fds(bool server) {
  ifreq req{};
  int flags = fcntl(tun, F_GETFL);
  require(flags >= 0 && (flags & O_NONBLOCK) && ioctl(tun, TUNGETIFF, &req) == 0 &&
              (req.ifr_flags & (IFF_TUN | IFF_NO_PI)) == (IFF_TUN | IFF_NO_PI) &&
              !std::strcmp(req.ifr_name, server ? "lab2" : "lab1"),
          "invalid TUN");
  sockaddr_storage local{};
  socklen_t len = sizeof(local);
  require(getpeername(control, reinterpret_cast<sockaddr*>(&local), &len) == 0 && local.ss_family == AF_UNIX,
          "local supervisor required");
}

void handshake(Endpoint& ep, int fd) {
  auto deadline = Time::now() + std::chrono::seconds(4);
  for (int i = 0; i < 64 && Time::now() < deadline; ++i) {
    require(ep.step(), "handshake rejected");
    if (ep.ready() && Time::now() < deadline) return;
    auto wake = ep.wakeup(deadline);
    auto delay = std::chrono::ceil<std::chrono::milliseconds>(wake - Time::now());
    pollfd fds[] = {{control, POLLIN, 0}, {fd, POLLIN, 0}};
    int n = poll(fds, 2, std::max(0, int(delay.count())));
    if (n < 0 && errno == EINTR) continue;
    require(n >= 0 && !fds[0].revents, "setup interrupted");
    if (Time::now() >= deadline) break;
    if (Time::now() >= wake) require(ep.on_timeout(), "setup timer");
  }
  throw std::runtime_error("handshake deadline");
}

void run(bool server, bool batch, bool segments) {
  validate_fds(server);
  auto socket = Socket::from_local(udp);
  close(udp);
  Credentials credentials(server ? "server" : "client", Suite::aes128);
  PeerCertificate expected(server ? "client.pem" : "server.pem");
  auto ep = std::make_unique<Endpoint>(credentials, socket, server);
  handshake(*ep, socket.fd());
  require(ep->authorized_peer(expected), "peer certificate mismatch");
  auto io = segments ? SegmentedIo::attach(*ep) : nullptr;
  Worker<Endpoint> worker(server ? 2 : 1, 1);
  auto route = server ? Route{client_path.destination, client_path.source} : client_path;
  auto deadline = Time::now() + std::chrono::minutes(4);
  auto handle = worker.admit(0, {route, deadline, balanced}, std::move(ep));
  require(handle && send(control, "R", 1, MSG_NOSIGNAL) == 1, "ready");
  // The local controller waits for BOTH certificate checks. A failed peer
  // cannot leave one side forwarding, even if its DTLS handshake succeeded.
  pollfd activation{control, POLLIN, 0};
  char command[2]{};
  require(poll(&activation, 1, 4000) == 1 && activation.revents == POLLIN &&
              recv(control, command, sizeof(command), 0) == 1 && command[0] == 'G',
          "activation denied");
  Pool pool;
  std::array<Packet, max_batch> pending;
  Drain transmit, receive;
  while (Time::now() < deadline) {
    pollfd fds[] = {{control, POLLIN, 0}, {socket.fd(), POLLIN, 0}, {tun, POLLIN, 0}};
    // A GRO read can leave complete datagrams buffered after the socket
    // becomes empty. Still check the supervisor between bounded turns.
    bool pending_rx = io && io->pending();
    int n = poll(fds, 3, pending_rx ? 0 : 100);
    if (n < 0 && errno == EINTR) continue;
    require(n >= 0, "poll");
    if (fds[0].revents) break;
    require(!worker.sweep(1), "session expired");
    for (auto& f : fds) require(!(f.revents & (POLLERR | POLLNVAL | POLLHUP)), "descriptor lost");
    if (pending_rx || (fds[1].revents & POLLIN)) {
      // Drain only already available records. Always return to control and
      // the opposite direction after a bounded number of nonblocking reads.
      auto limit = batch ? receive.limit : 1;
      size_t records = 0;
      for (; records < limit; ++records) {
        if (!worker.receive(handle, [](std::span<const Bytes> packets) {
              for (auto p : packets) require(write(tun, p.data(), p.size()) == ssize_t(p.size()), "TUN write");
            }))
          break;
      }
      if (batch) receive.observe(records);
    }
    if (fds[2].revents & POLLIN) {
      size_t count = 0;
      const size_t limit = batch ? transmit.limit : balanced.limit;
      for (size_t i = 0; i < limit; ++i) {
        auto& b = pool.writable(i);
        auto len = read(tun, b.data(), b.size());
        if (len < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        require(len > 0, "TUN read");
        if (len <= 1420 && route.permits(Bytes(b).first(len))) pending[count++] = {uint16_t(i), uint16_t(len)};
      }
      if (batch) transmit.observe(count);
      auto ready = std::span(pending).first(count);
      bool group = io && count > 1;
      if (group) io->begin();
      while (!ready.empty()) {
        auto sent = worker.transmit(handle, pool, ready);
        require(sent > 0, "send failed");
        ready = ready.subspan(sent);
      }
      if (group) require(Time::now() < deadline && io->finish(), "batch send failed");
    }
  }
  if (io) {
    const auto& stats = io->stats();
    std::fprintf(stderr, "segments grouped=%lu split=%lu fallback=%lu discarded=%lu\n", stats.grouped, stats.split,
                 stats.fallback, stats.discarded);
  }
  worker.revoke(handle);
}
}  // namespace
int main(int argc, char** argv) {
  try {
    if (argc == 2 && std::string_view(argv[1]) == "--version") {
      std::puts("FortisWire lab v1 (fortiswire/1)");
      return 0;
    }
    bool segments = argc == 3 && !std::strcmp(argv[2], "--segments");
    bool batch = segments || (argc == 3 && !std::strcmp(argv[2], "--batch"));
    require((argc == 2 || batch) && (!std::strcmp(argv[1], "client") || !std::strcmp(argv[1], "server")),
            "expected client or server");
    run(!std::strcmp(argv[1], "server"), batch, segments);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "FortisWire stopped: %s\n", e.what());
    return 1;
  }
}
