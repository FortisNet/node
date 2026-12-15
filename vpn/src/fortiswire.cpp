#include "activation.hpp"
#include "adaptive.hpp"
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
  require(flags >= 0 && (flags & O_NONBLOCK) && ioctl(tun, static_cast<int>(TUNGETIFF), &req) == 0 &&
              (req.ifr_flags & (IFF_TUN | IFF_NO_PI)) == (IFF_TUN | IFF_NO_PI) &&
              !std::strcmp(req.ifr_name, server ? "lab2" : "lab1"),
          "invalid TUN");
  sockaddr_storage local{};
  socklen_t len = sizeof(local);
  int type = 0;
  socklen_t size = sizeof(type);
  require(getpeername(control, reinterpret_cast<sockaddr*>(&local), &len) == 0 && local.ss_family == AF_UNIX &&
              getsockopt(control, SOL_SOCKET, SO_TYPE, &type, &size) == 0 && type == SOCK_SEQPACKET,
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

enum class Processing { scalar, batch, segments, automatic };
Processing processing(std::string_view option) {
  if (option == "--auto") return Processing::automatic;
  if (option == "--batch") return Processing::batch;
  if (option == "--segments") return Processing::segments;
  if (option == "--scalar") return Processing::scalar;
  throw std::runtime_error("unknown processing policy");
}
void run(bool server, Processing policy) {
  const bool automatic = policy == Processing::automatic, segments = policy == Processing::segments,
             batch = policy != Processing::scalar;
  validate_fds(server);
  auto socket = Socket::from_local(udp);
  close(udp);
  Credentials credentials(server ? "server" : "client", device_suites());
  PeerCertificate expected(server ? "client.pem" : "server.pem");
  auto ep = std::make_unique<Endpoint>(credentials, socket, server);
  handshake(*ep, socket.fd());
  require(ep->authorized_peer(expected), "peer certificate mismatch");
  // GRO needs the BIO to split aggregate datagrams. Direct record reads
  // must keep packet boundaries and never need the GSO/GRO staging buffers.
  const bool via_bio = ep->uses_datagram_bio();
  auto io = segments && via_bio ? SegmentedIo::attach(*ep) : nullptr;
  Worker<Endpoint> worker(server ? 2 : 1, 1);
  auto route = server ? Route{client_path.destination, client_path.source} : client_path;
  auto deadline = Time::now() + std::chrono::minutes(4);
  require(send(control, "R", 1, MSG_NOSIGNAL) == 1, "ready");
  // The local controller waits for BOTH certificate checks. A failed peer
  // cannot leave one side forwarding, even if its DTLS handshake succeeded.
  pollfd activation{control, POLLIN, 0};
  Grant command{};
  require(poll(&activation, 1, 4000) == 1 && activation.revents == POLLIN, "activation denied");
  auto length = recv(control, command.data(), command.size(), MSG_TRUNC);
  auto expiry = approved(command, length, deadline, Time::now());
  require(expiry.has_value(), "activation denied");
  deadline = *expiry;
  auto handle = worker.admit(0, {route, deadline, balanced}, std::move(ep));
  require(bool(handle), "admission denied");
  // Install the BIO only after sustained demand, on the owning thread.
  auto accelerate = [&] {
    if (!io)
      require(
          worker.configure(handle, [&](Endpoint& endpoint) { io = SegmentedIo::attach(endpoint, ::sendmsg, false); }),
          "inactive endpoint");
  };
  std::unique_ptr<Pool> pool;
  bool draining = false;
  std::array<Packet, max_batch> pending;
  Drain transmit, receive;
  Adaptive tx, rx;
  bool sleeping = automatic;
  while (Time::now() < deadline) {
    pollfd fds[] = {{control, POLLIN, 0}, {socket.fd(), POLLIN, 0}, {draining ? -1 : tun, POLLIN, 0}};
    // A GRO read can leave complete datagrams buffered after the socket
    // becomes empty. Still check the supervisor between bounded turns.
    bool pending_rx = io && io->pending();
    auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - Time::now()).count();
    int timeout = std::clamp<int>(remaining, 0, sleeping ? 1000 : 100);
    int n = poll(fds, 3, pending_rx ? 0 : timeout);
    if (n < 0 && errno == EINTR) continue;
    require(n >= 0, "poll");
    if (Time::now() >= deadline) break;
    if (fds[0].revents) {
      char cmd{};
      if (fds[0].revents != POLLIN || recv(control, &cmd, 1, MSG_TRUNC | MSG_DONTWAIT) != 1 || cmd != 'Q') break;
      draining = true;
      const auto& counts = worker.counters();
      DrainReport report{counts.sent, counts.delivered};
      if (send(control, &report, sizeof(report), MSG_NOSIGNAL | MSG_DONTWAIT) != sizeof(report)) break;
      fds[2].revents = 0;
    }
    require(!worker.sweep(1), "session expired");
    for (auto& f : fds) require(!(f.revents & (POLLERR | POLLNVAL | POLLHUP)), "descriptor lost");
    if (automatic) {
      if (!pending_rx && !n) {
        if (io) io->idle();
        pool.reset();
        tx.idle();
        rx.idle();
        transmit = receive = Drain{};
        sleeping = true;
        continue;
      }
      sleeping = false;
    }
    if (pending_rx || (fds[1].revents & POLLIN)) {
      // Drain only already available records. Always return to control and
      // the opposite direction after a bounded number of nonblocking reads.
      auto limit = automatic ? rx.limit(receive.limit) : batch ? receive.limit : 1;
      Shape shape;
      size_t records = 0;
      for (; records < limit; ++records) {
        if (!worker.receive(handle, [&](std::span<const Bytes> packets) {
              for (auto p : packets) {
                if (automatic) shape.add(p.size());
                require(p.size() <= inner_mtu && write(tun, p.data(), p.size()) == ssize_t(p.size()), "TUN write");
              }
            }))
          break;
      }
      if (batch) receive.observe(records);
      if (automatic) {
        rx.observe(shape);
        if (via_bio && rx.mode() == Mode::performance) {
          accelerate();
          io->enable_gro();
        }
      }
    }
    if (fds[2].revents & POLLIN) {
      if (!pool) pool = std::make_unique<Pool>();
      Shape shape;
      size_t count = 0;
      const size_t limit = automatic ? tx.limit(transmit.limit) : batch ? transmit.limit : balanced.limit;
      for (size_t i = 0; i < limit; ++i) {
        auto& b = pool->writable(i);
        auto len = read(tun, b.data(), b.size());
        if (len < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        require(len > 0, "TUN read");
        if (size_t(len) <= inner_mtu && route.permits(Bytes(b).first(len))) {
          pending[count++] = {uint16_t(i), uint16_t(len)};
          if (automatic) shape.add(len);
        }
      }
      if (batch) transmit.observe(count);
      auto ready = std::span(pending).first(count);
      bool group = via_bio && segments && count > 1;
      if (automatic) {
        group = tx.observe(shape) && via_bio;
        if (group) accelerate();
      }
      group = group && io->begin();
      if (automatic && count > 1) {
        require(worker.transmit_drain(handle, *pool, ready), "drain failed");
      } else {
        while (!ready.empty()) {
          auto sent = worker.transmit(handle, *pool, ready);
          require(sent > 0, "send failed");
          ready = ready.subspan(sent);
        }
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
    if (argc == 2 && std::string_view(argv[1]) == "--cipher-info") {
#ifdef FW_AEGIS_LOOPBACK
      std::printf("preferred_record=%s\n", experimental::hardware_available() ? "AEGIS-128L" : "DTLS");
#endif
      return vpn::lab::print_cipher_info();
    }
    if (argc == 2 && std::string_view(argv[1]) == "--version") {
      std::puts("FortisWire lab v1 (fortiswire/1)");
      return 0;
    }
    require((argc == 2 || argc == 3) && (!std::strcmp(argv[1], "client") || !std::strcmp(argv[1], "server")),
            "expected client or server");
    run(!std::strcmp(argv[1], "server"), argc == 2 ? Processing::automatic : processing(argv[2]));
  } catch (const std::exception& e) {
    std::fprintf(stderr, "FortisWire stopped: %s\n", e.what());
    return 1;
  }
}
