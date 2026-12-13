#include "stream.hpp"
#include "fixture.hpp"
#include "worker.hpp"
#include <csignal>
#include <cstdio>

using namespace vpn;
using namespace vpn::lab;
namespace {
struct Tcp {
  int fd;
  explicit Tcp(int value = socket(AF_INET, SOCK_STREAM, 0)) : fd(value) { require(fd >= 0, "TCP socket"); }
  Tcp(const Tcp&) = delete;
  ~Tcp() { close(fd); }
};
bool establish(Stream& a, Stream& b, int client, int server) {
  for (int i = 0; i < 24; ++i) {
    if (!a.step() || !b.step()) return false;
    if (a.ready() && b.ready()) return true;
    pollfd fds[] = {{client, POLLIN, 0}, {server, POLLIN, 0}};
    if (poll(fds, 2, 250) <= 0) break;
  }
  return false;
}
void fragments() {
  for (int size : {0, 1, 2, 33, 34, 1435, 1436, 65535}) {
    StreamFrame parser;
    parser.requested()[0] = Byte(size >> 8);
    require(parser.commit(1).empty() && parser.requested().size() == 1, "partial header");
    parser.requested()[0] = Byte(size);
    require(parser.commit(1).empty(), "header alone");
    if (size < 34 || size > 1435) {
      require(parser.invalid() && parser.requested().empty(), "bad stream length");
      continue;
    }
    require(parser.requested().size() == size_t(size), "body requested");
    for (int i = 0; i < size; ++i) {
      parser.requested()[0] = Byte(i);
      auto frame = parser.commit(1);
      if (i + 1 < size) require(frame.empty(), "partial body");
      else require(frame.size() == size_t(size) && frame.back() == Byte(i), "complete body");
    }
    require(parser.requested().size() == 2 && !parser.invalid(), "next frame");
  }
}
void trial(bool negative) {
  Tcp dialer;
  auto listener = std::make_unique<Tcp>();
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t len = sizeof(addr);
  require(bind(listener->fd, reinterpret_cast<sockaddr*>(&addr), len) == 0 && listen(listener->fd, 1) == 0 &&
              getsockname(listener->fd, reinterpret_cast<sockaddr*>(&addr), &len) == 0 &&
              connect(dialer.fd, reinterpret_cast<sockaddr*>(&addr), len) == 0,
          "loopback");
  Tcp peer(accept(listener->fd, nullptr, nullptr));
  listener.reset();
  StreamCredentials c(negative ? "outsider" : "client"), s("server");
  auto tx = std::make_unique<Stream>(c, dialer.fd, false), rx = std::make_unique<Stream>(s, peer.fd, true);
  bool established = establish(*tx, *rx, dialer.fd, peer.fd);
  if (negative) {
    require(!established, "identity");
    return;
  }
  require(established, "TLS handshake");
  Pool pool;
  Packet p = synthetic(pool, 0, 64);
  Worker<Stream> left(1, 1), right(2, 1);
  auto expiry = Time::now() + std::chrono::seconds(3);
  auto a = left.admit(0, {forward, expiry, single, Carrier::stream}, std::move(tx));
  auto b = right.admit(0, {reverse, expiry, single, Carrier::stream}, std::move(rx));
  require(a && b, "explicit transport");
  for (int i = 0; i < 3; ++i) {
    pool.writable(0)[63] = Byte(i);
    require(left.transmit(a, pool, std::span(&p, 1)) == 1, "write");
  }
  int delivered = 0;
  while (delivered < 3 && Time::now() < expiry) {
    right.receive(b, [&](std::span<const Bytes> packets) {
      require(packets.size() == 1 && packets[0].back() == delivered, "framing");
      ++delivered;
    });
    if (delivered < 3) {
      pollfd f{peer.fd, POLLIN, 0};
      poll(&f, 1, 2);
    }
  }
  require(delivered == 3, "stream delivery");
}
}  // namespace
int main() {
  std::signal(SIGPIPE, SIG_IGN);
  fragments();
  trial(true);
  trial(false);
  puts("TLS 1.3 loopback, client rejection and consecutive frames passed");
}
