// Exercise the JNI supervisor contract over real loopback DTLS, without host routes.
#include "point_worker.hpp"
#include "fixture.hpp"
#include <thread>
using namespace vpn;
using namespace vpn::point;

struct Channel {
  int pair[2];
  explicit Channel(int kind) {
    require(!socketpair(AF_UNIX, kind, 0, pair), "test socketpair");
    require(!fcntl(pair[1], F_SETFL, O_NONBLOCK), "nonblocking adapter");
  }
  ~Channel() { close(pair[0]); close(pair[1]); }
  void expect(char expected, int timeout = 8000) {
    pollfd f{pair[0], POLLIN, 0};
    char value{};
    require(poll(&f, 1, timeout) == 1 && read(pair[0], &value, 1) == 1 && value == expected,
            "unexpected mobile event");
  }
  void grant() { require(write(pair[0], "G", 1) == 1, "grant"); }
};

int main() {
  alarm(250);
  {
    Channel congested(SOCK_DGRAM);
    Traffic traffic;
    std::array<Byte, 1400> packet{};
    for (int i = 0; i < 4096 && !traffic.adapter_drops; ++i)
      deliver_packet(congested.pair[1], packet, &traffic);
    require(traffic.adapter_drops == 1 && traffic.received > 0, "bounded pressure accounting");
  }
  Channel tun(SOCK_DGRAM), gateway(SOCK_DGRAM);
  for (int cycle = 0; cycle < 2; ++cycle) {
    const bool dual = cycle == 1;
    const bool overlap = !dual && std::getenv("FW_LONG_RENEWAL");
    require(!setenv("FW_DUAL_STACK", dual ? "yes" : "no", 1), "gateway profile");
    Link link;
    Traffic tx, rx;
    Channel client(SOCK_STREAM), server(SOCK_STREAM);
    std::thread remote([&] {
      transfer(true, link.b, gateway.pair[1], true, 1, nullptr, true, {server.pair[1], server.pair[1], "", false, false, &rx});
    });
    std::thread local([&] {
      transfer(false, link.a, tun.pair[1], true, 0, nullptr, true, {client.pair[1], client.pair[1], "", true, overlap, &tx, nullptr, dual});
    });
    client.expect('P');
    client.expect(1);
    client.grant();
    server.expect('P');
    server.grant();
    client.expect(device_suites() == Suite::aes_preferred ? 'A' : 'C');
    client.expect('R');
    server.expect('R');
    std::array<Byte, 48> ip6{};
    ip6[0] = 0x60;
    ip6[5] = ip6[45] = 8;
    ip6[6] = 17;
    ip6[7] = 64;
    ip6[47] = 1;
    require(inet_pton(AF_INET6, "fd46:5700:1::1", ip6.data() + 8) == 1 &&
            inet_pton(AF_INET6, "2606:4700:4700::1111", ip6.data() + 24) == 1, "mobile lease");
    require(write(tun.pair[0], ip6.data(), 48) == 48, "IPv6 enqueue");
    if (dual) {
      std::array<Byte, 49> delivered{};
      require(read(gateway.pair[0], delivered.data(), delivered.size()) == 48 &&
              !std::memcmp(ip6.data(), delivered.data(), 48), "mobile IPv6");
    }
    // An IPv4-only worker must drop the previous IPv6 member.
    Pool pool;
    synthetic(pool, 0, 128, Route{{192, 0, 2, 1}, {1, 1, 1, 1}});
    const auto& packet = pool.writable(0);
    for (int i = 0; i < 16; ++i)
      require(write(tun.pair[0], packet.data(), 128) == 128, "packet enqueue");
    for (int i = 0; i < 16; ++i) {
      Byte bytes[1500];
      require(read(gateway.pair[0], bytes, sizeof(bytes)) == 128 &&
              !std::memcmp(packet.data(), bytes, 128), "packet delivery");
    }
    if (overlap) {
      client.expect('N', 220000);
      require(write(tun.pair[0], packet.data(), 128) == 128, "renewal enqueue");
      Byte bytes[1500];
      require(read(gateway.pair[0], bytes, sizeof(bytes)) == 128 &&
              !std::memcmp(packet.data(), bytes, 128), "incumbent stopped at renewal");
      require(write(client.pair[0], "H", 1) == 1, "handoff");
      client.expect('H');
      require(write(server.pair[0], "X", 1) == 1 && write(client.pair[0], "X", 1) == 1, "release");
    } else require(write(client.pair[0], "X", 1) == 1, "disconnect");
    local.join();
    remote.join();
    require(tx.sent == (dual ? 2096u : overlap ? 2176u : 2048u) && rx.received == tx.sent && tx.received == 0 && rx.sent == 0,
            "per-association inner byte counters");
  }
  std::puts("Mobile suite signal, grants and fresh associations on retained adapter passed");
}
