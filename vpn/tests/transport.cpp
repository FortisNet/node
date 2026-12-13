#include "session.hpp"
#include "point_state.hpp"
#include "fixture.hpp"
#include <cstdio>
using namespace vpn;
using namespace vpn::lab;
namespace {
void point_tests() {
  using namespace std::chrono_literals;
  using Event = PointState::Event;
  const auto now = Time::now();
  PointState c(false, now), s(true, now);
  require(!c.grant() && !s.grant() && !c.active(), "premature grant");
  auto one = c.message();
  require(s.observe(one, now) == Event::none && c.observe(one, now) == Event::stop, "role binding");
  auto reply = s.message();
  require(c.observe(reply, now) == Event::configure && c.grant() && !c.grant(), "client approval");
  require(c.observe(reply, now) == Event::none && !c.active(), "duplicate");
  require(s.observe(c.message(), now) == Event::configure && !s.active() && s.grant(), "server approval");
  require(c.observe(s.message(), now) == Event::ready && s.observe(c.message(), now) == Event::ready,
          "both ready");
  require(c.active() && s.active() && c.valid(now + 5s) && !c.valid(now + 6s), "ack deadline");
  auto stalled = s.message();
  require(c.observe(stalled, now + 1s) == Event::none && c.observe(stalled, now + 5s) == Event::none &&
              !c.valid(now + 7s), "duplicate does not extend lifetime");
  auto bogus = s.message();
  write16(bogus, 5, 65535);
  require(c.observe(bogus, now + 2s) == Event::stop && c.observe({}, now + 2s) == Event::stop,
          "malformed controls");
  for (int i = 2; i < 240; ++i) {
    auto t = now + std::chrono::seconds(i);
    require(c.observe(s.message(), t) == Event::none && s.observe(c.message(), t) == Event::none,
            "heartbeat");
  }
  require(c.observe(s.message(true), now + 239s) == Event::stop && !s.valid(now + 240s), "lease and close");
  Credentials client("client", Suite::aes128), server("server", Suite::aes128);
  Credentials point_client("client", Suite::aes128, BufferMode::compact, fortiswire::Profile::point);
  Credentials point_server("server", Suite::aes128, BufferMode::compact, fortiswire::Profile::point);
  Pair wrong(client, point_server), reverse_wrong(point_client, server), good(point_client, point_server);
  require(!wrong.establish() && !reverse_wrong.establish() && good.establish(), "separate ALPN");
}
void version_tests() {
  for (bool absent : {false, true}) {
    Credentials client("client", Suite::aes128), server("server", Suite::aes128);
    // Override only the test client's offer before constructing the pair.
    std::unique_ptr<SSL, decltype(&SSL_free)> probe(client.create(), SSL_free);
    constexpr unsigned char unknown[] =
        "\x0c"
        "fortiswire/2";
    require(probe && SSL_CTX_set_alpn_protos(SSL_get_SSL_CTX(probe.get()), absent ? nullptr : unknown,
                                             absent ? 0 : sizeof(unknown) - 1) == 0,
            "test offer");
    Pair rejected(client, server);
    require(!rejected.establish() && !rejected.client.ready() && !rejected.server.ready(), "version downgrade");
  }
  Socket unbound;
  bool rejected = false;
  try {
    auto invalid = Socket::from_local(unbound.fd());
  } catch (const std::runtime_error&) { rejected = true; }
  require(rejected, "unconnected socket");
}
struct Capture {
  Buffer wire{};
  size_t size;
  explicit Capture(Pair& pair) {
    require(pair.link.b.readable(100), "capture timeout");
    int n = recv(pair.link.b.fd(), wire.data(), wire.size(), 0);
    require(n > 0 && n <= 1472, "wire size");
    size = n;
  }
  void deliver(Pair& pair) const {
    require(send(pair.link.a.fd(), wire.data(), size, 0) == ssize_t(size), "inject own test datagram");
    require(pair.link.b.readable(100), "delivery timeout");
  }
};
}  // namespace
int main() {
  version_tests();
  point_tests();
  Lifetime life;
  require(!life.valid(life.deadline), "expiry");
  life.remaining = 0;
  require(!life.valid(Time::now()), "counter limit");
  std::array<Byte, 16384> scratch{};
  Pool pool;
  std::array<Packet, 1> q{synthetic(pool, 0, 1429)};
  Buffer record{};
  auto size = encode(pool, q, forward, single, record).length;
  auto payload = Bytes(record).first(size);
  for (auto suite : {Suite::aes128, Suite::aes256, Suite::chacha}) {
    Credentials client("client", suite), server("server", suite), outsider("outsider", suite);
    if (suite == Suite::aes128) {
      Pair delayed(client, server);
      require(delayed.client.step(), "initial flight");
      Capture lost(delayed);
      require(delayed.establish() && delayed.client.write(payload) && delayed.link.b.readable(500) &&
                  std::ranges::equal(delayed.server.read(scratch), payload),
              "handshake retransmission");
      Pair expired(client, server);
      require(expired.client.step(), "deadline flight");
      Capture dropped(expired);
      require(!expired.establish(Time::now() + std::chrono::milliseconds(10)) && !expired.client.step() &&
                  !expired.server.step(),
              "handshake deadline");
    }
    Pair bad(outsider, server);
    require(!bad.establish() && !bad.client.write(payload), "wrong client");
    Pair wrong(client, outsider);
    require(!wrong.establish(), "wrong server");
    Pair pair(client, server);
    require(!pair.client.write(payload), "unauthenticated");
    require(pair.establish(), "handshake");
    require(!pair.client.write(record), "MTU");
    require(pair.client.write(payload), "write");
    Capture first(pair);
    auto modified = first;
    modified.wire[modified.size - 1] ^= 1;
    modified.deliver(pair);
    require(pair.server.read(scratch).empty(), "modified ciphertext");
    require(pair.client.write(payload), "second write");
    Capture second(pair);
    second.deliver(pair);
    require(decode(pair.server.read(scratch), forward).count == 1, "out of order");
    first.deliver(pair);
    require(decode(pair.server.read(scratch), forward).count == 1, "earlier authentic record");
    first.deliver(pair);
    require(pair.server.read(scratch).empty(), "replay");
    require(pair.server.write(payload) && pair.link.a.readable(100) && pair.client.read(scratch).size() == size,
            "reverse");
    Pair renewed(client, server);
    require(renewed.establish(), "fresh handshake");
    first.deliver(renewed);
    require(renewed.server.read(scratch).empty(), "old session");
    require(
        renewed.client.write(payload) && renewed.link.b.readable(100) && renewed.server.read(scratch).size() == size,
        "new session");
    pair.client.retire();
    require(!pair.client.write(payload), "retired");
  }
  for (auto mode : {BufferMode::compact, BufferMode::library}) {
    Credentials client("client", Suite::aes128, mode);
    Credentials server("server", Suite::aes128,
                       mode == BufferMode::compact ? BufferMode::library : BufferMode::compact);
    Pair mixed(client, server);
    require(mixed.establish() && mixed.client.write(payload) && mixed.link.b.readable(100) &&
                std::ranges::equal(mixed.server.read(scratch), payload),
            "mixed buffer policies");
  }
  Credentials c("client", Suite::aes128), s("server", Suite::chacha);
  require(!Pair(c, s).establish(), "no common suite");
  puts("mutual auth, full MTU, tamper, reorder, replay, renewal and cipher checks passed");
}
