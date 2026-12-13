// Loopback TCP apps separated by two TUNs. All dial and bind destinations are fixed.
#include "tun_fixture.hpp"
#include "receiver.hpp"
#include "worker.hpp"

namespace {
using namespace vpn;
struct File {
  int fd;
  explicit File(int n) : fd(n) { require(fd >= 0, "socket"); }
  File(const File&) = delete;
  File& operator=(const File&) = delete;
  ~File() { close(fd); }
};
template <class Sender, class Receive>
void transfer(int source, int sink, Sender& sender, Receive receive, Handle from, Pool& pool, Drain& drain) {
  std::array<Packet, max_batch> items;
  size_t count = 0;
  for (; count < drain.limit; ++count) {
    auto& buffer = pool.writable(count);
    auto n = read(source, buffer.data(), buffer.size());
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
    require(n >= 40 && n <= 1420 && buffer[9] == 6, "inner TCP");
    items[count] = {uint16_t(count), uint16_t(n)};
  }
  drain.observe(count);
  auto ready = std::span(items).first(count);
  while (!ready.empty()) {
    auto sent = sender.transmit(from, pool, ready);
    require(sent, "send");
    auto received = receive([&](std::span<const Bytes> decoded) {
      for (auto p : decoded) require(write(sink, p.data(), p.size()) == ssize_t(p.size()), "TUN write");
    });
    require(received == sent, "receive");
    ready = ready.subspan(sent);
  }
}
}  // namespace
int main() {
  const char* lab = std::getenv("FORTIS_DISPOSABLE_LAB");
  require(lab && !strcmp(lab, "yes"), "lab only");
  check_namespace();
  Credentials c("client", Suite::aes128), s("server", Suite::aes128);
  Pair pair(c, s);
  require(pair.establish(), "auth");
  Worker<Endpoint> client(0, 1);
  Receiver server(1, 1);
  PeerCertificate pin("client.pem");
  auto expiry = Time::now() + std::chrono::seconds(30);
  auto a = client.admit(0, {path, expiry, balanced}, pair.take_client());
  auto b = server.admit(0, {{path.destination, path.source}, expiry, balanced}, pin, pair.take_server());
  require(a && b, "initial admission");
  Tun left(1), right(2);
  File listener(socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0)),
      dialer(socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0));
  auto dest = endpoint(listener.fd, 2);
  endpoint(dialer.fd, 1);
  require(listen(listener.fd, 1) == 0, "listen");
  require(connect(dialer.fd, reinterpret_cast<sockaddr*>(&dest), sizeof(dest)) < 0 && errno == EINPROGRESS, "connect");
  Pool pool;
  Drain tx, rx;
  auto pump = [&] {
    require(Time::now() < expiry, "timeout");
    transfer(
        left.fd(), right.fd(), client,
        [&](auto consume) {
          return server.turn(10, [&](Handle h, auto packets) {
            require(h.worker == b.worker && h.slot == b.slot && h.generation == b.generation, "stale server callback");
            consume(packets);
          });
        },
        a, pool, tx);
    transfer(right.fd(), left.fd(), server, [&](auto consume) { return client.receive(a, consume); }, b, pool, rx);
  };
  int accepted = -1;
  while (accepted < 0) {
    pump();
    accepted = accept4(listener.fd, nullptr, nullptr, SOCK_NONBLOCK);
    require(accepted >= 0 || errno == EAGAIN, "accept");
  }
  File peer(accepted);
  constexpr size_t bytes = 1024 * 1024;
  for (bool back : {false, true}) {
    int src = back ? peer.fd : dialer.fd, dst = back ? dialer.fd : peer.fd;
    std::array<Byte, 8192> block{};
    size_t sent = 0, received = 0;
    bool renewed = false;
    while (received < bytes) {
      if (!renewed && received >= bytes / 2) {
        // Both pumps are quiescent. Keep the application sockets and leases.
        Pair fresh(c, s);
        require(fresh.establish(), "mid-stream handshake");
        auto old_a = a, old_b = b;
        a = client.renew(old_a, fresh.take_client());
        b = server.renew(old_b, fresh.take_server());
        require(a && b && !client.revoke(old_a) && !server.revoke(old_b), "mid-stream renewal");
        renewed = true;
      }
      if (sent < bytes) {
        auto n = std::min(block.size(), bytes - sent);
        for (size_t i = 0; i < n; ++i) block[i] = Byte((i + sent) * 31 + back);
        auto wrote = send(src, block.data(), n, MSG_NOSIGNAL);
        require(wrote > 0 || (wrote < 0 && errno == EAGAIN), "app send");
        if (wrote > 0) sent += wrote;
      }
      pump();
      auto n = recv(dst, block.data(), block.size(), 0);
      require(n > 0 || (n < 0 && errno == EAGAIN), "app read");
      for (int i = 0; i < n; ++i) require(block[i] == Byte((received + i) * 31 + back), "payload mismatch");
      if (n > 0) received += n;
    }
    require(renewed && sent == received, "stream size and renewal");
  }
  require(client.counters().delivered > 0 && server.counters().delivered > 0, "both directions");
  printf("verified 1 MiB each direction across two renewals, delivered packets %llu and %llu\n",
         (unsigned long long)client.counters().delivered, (unsigned long long)server.counters().delivered);
}
