#include "tun_fixture.hpp"
#include "session.hpp"
namespace {
void trial(Suite suite, Policy policy, const char* label) {
  Credentials c("client", suite), s("server", suite);
  Pair pair(c, s);
  require(pair.establish(), "auth");
  Worker<Endpoint> client(0, 1), server(1, 1);
  auto expiry = Time::now() + std::chrono::minutes(4);
  auto a = client.admit(0, {path, expiry, policy}, std::make_unique<Endpoint>(std::move(pair.client)));
  auto b = server.admit(0, {{path.destination, path.source}, expiry, policy},
                        std::make_unique<Endpoint>(std::move(pair.server)));
  require(a && b, "admission");
  Tun left(1), right(2);
  Pool pool;
  std::array<Packet, max_batch> packets;
  exercise(
      [&](bool reverse, int width) {
        int in = reverse ? right.fd() : left.fd(), out = reverse ? left.fd() : right.fd();
        auto& sender = reverse ? server : client;
        auto& receiver = reverse ? client : server;
        for (int i = 0; i < width; ++i) {
          auto& buffer = pool.writable(i);
          auto n = read(in, buffer.data(), buffer.size());
          require(n >= 28 && n <= 1420, "TUN read");
          packets[i] = {uint16_t(i), uint16_t(n)};
        }
        auto ready = std::span(packets).first(width);
        int wire = 0;
        while (!ready.empty()) {
          auto sent = sender.transmit(reverse ? b : a, pool, ready);
          require(sent, "policy or DTLS send");
          wire += (suite == Suite::chacha ? 57 : 65) + 4;
          for (auto p : ready.first(sent)) wire += 2 + p.length;
          auto received = receiver.receive(reverse ? a : b, [&](std::span<const Bytes> data) {
            for (auto p : data) require(write(out, p.data(), p.size()) == ssize_t(p.size()), "TUN delivery");
          });
          require(received == sent, "DTLS receive");
          ready = ready.subspan(sent);
        }
        return wire;
      },
      label);
}
}  // namespace
int main(int argc, char** argv) {
  const char* lab = std::getenv("FORTIS_DISPOSABLE_LAB");
  require(lab && !strcmp(lab, "yes") && argc == 2, "lab only");
  check_namespace();
  if (!strcmp(argv[1], "single")) trial(Suite::aes128, single, "tun-single");
  else if (!strcmp(argv[1], "balanced")) trial(Suite::aes128, balanced, "tun-balanced");
  else if (!strcmp(argv[1], "chacha")) trial(Suite::chacha, single, "tun-chacha");
  else if (!strcmp(argv[1], "aes256")) trial(Suite::aes256, single, "tun-aes256");
  else throw std::runtime_error("unknown profile");
}
