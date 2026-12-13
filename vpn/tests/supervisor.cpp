#include "tun_fixture.hpp"
#include "child.hpp"
namespace {
void trial(bool mismatch, const char* policy) {
  Tun left(1), right(2);
  Link link;
  Child server("server", link.b.fd(), right.fd(), -1, policy);
  Child client("client", link.a.fd(), left.fd(), -1, policy);
  if (mismatch) {
    require(!server.ready() && server.stop() == 1, "alternate pin accepted");
    require(client.ready() && client.stop() == 1, "other side did not fail closed");
    puts("FortisWire rejected a different same-name certificate");
    return;
  }
  require(client.ready() && server.ready(), "startup");
  Socket a, b;
  auto x = endpoint(a.fd(), 1), y = endpoint(b.fd(), 2);
  std::array<Byte, 1392> packet{}, received{};
  // An inner packet can arrive while approval is pending. It must stay queued.
  packet[0] = 42;
  require(sendto(a.fd(), packet.data(), 36, 0, reinterpret_cast<sockaddr*>(&y), sizeof(y)) == 36, "before activation");
  require(!b.readable(100), "forwarded before activation");
  client.activate();
  server.activate();
  require(b.readable(1000) && recv(b.fd(), received.data(), received.size(), MSG_TRUNC) == 36 &&
              !std::memcmp(packet.data(), received.data(), 36),
          "queued delivery");
  for (unsigned round = 0; round < 256; ++round) {
    auto& from = round % 2 ? a : b;
    auto& to = round % 2 ? b : a;
    auto& dest = round % 2 ? y : x;
    size_t length = round % 4 < 2 ? 36 : packet.size();
    for (size_t i = 0; i < length; ++i) packet[i] = Byte(i * 31 + round);
    require(sendto(from.fd(), packet.data(), length, 0, reinterpret_cast<sockaddr*>(&dest), sizeof(dest)) ==
                ssize_t(length),
            "send");
    require(to.readable(1000) && recv(to.fd(), received.data(), received.size(), MSG_TRUNC) == ssize_t(length) &&
                !std::memcmp(received.data(), packet.data(), length),
            "delivery");
  }
  require(client.stop() == 0 && server.stop() == 0, "shutdown");
  puts("FortisWire client and server verified 256 bidirectional packets, inner sizes 64 and 1420");
}
}  // namespace
int main(int argc, char** argv) {
  alarm(20);
  const char* lab = std::getenv("FORTIS_DISPOSABLE_LAB");
  require(lab && !strcmp(lab, "yes") && argc == 2, "isolated lab only");
  check_namespace();
  const char* batch = getenv("FW_BATCH_TEST");
  const char* policy = nullptr;
  if (batch && !strcmp(batch, "1")) policy = "--batch";
  else if (batch && !strcmp(batch, "segments")) policy = "--segments";
  else if (batch && !strcmp(batch, "auto")) policy = "--auto";
  else if (batch && !strcmp(batch, "scalar")) policy = "--scalar";
  else require(!batch || !strcmp(batch, "0"), "invalid policy");
  trial(!strcmp(argv[1], "mismatch"), policy);
}
