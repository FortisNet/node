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
  Channel tun(SOCK_DGRAM), gateway(SOCK_DGRAM);
  for (int cycle = 0; cycle < 2; ++cycle) {
    Link link;
    Traffic tx, rx;
    Channel client(SOCK_STREAM), server(SOCK_STREAM);
    std::thread remote([&] {
      transfer(true, link.b, gateway.pair[1], true, 1, nullptr, true, {server.pair[1], server.pair[1], "", false, false, &rx});
    });
    std::thread local([&] {
      transfer(false, link.a, tun.pair[1], true, 0, nullptr, true, {client.pair[1], client.pair[1], "", true, false, &tx});
    });
    client.expect('P');
    client.expect(1);
    client.grant();
    server.expect('P');
    server.grant();
    client.expect(device_suites() == Suite::aes_preferred ? 'A' : 'C');
    client.expect('R');
    server.expect('R');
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
    if (!cycle && std::getenv("FW_LONG_RENEWAL")) client.expect('N', 220000);
    else require(write(client.pair[0], "X", 1) == 1, "disconnect");
    local.join();
    remote.join();
    require(tx.sent == 2048 && rx.received == 2048 && tx.received == 0 && rx.sent == 0,
            "per-association inner byte counters");
  }
  std::puts("Mobile suite signal, grants and fresh associations on retained adapter passed");
}
