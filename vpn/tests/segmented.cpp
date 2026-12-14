#include "adaptive.hpp"
#include "segmented_io.hpp"
#include "fixture.hpp"
#include <cstdio>
using namespace vpn;
using namespace vpn::lab;
namespace {
ssize_t unsupported(int, const msghdr*, int) {
  errno = EOPNOTSUPP;
  return -1;
}
void transitions() {
  static_assert(sizeof(Adaptive) * 2 + sizeof(SegmentedIo) < 16384);
  Adaptive control;
  Shape uniform, mixed, sparse;
  sparse.add(1400);
  for (int i = 0; i < 16; ++i) {
    uniform.add(1400);
    mixed.add(i % 2 ? 512 : 1400);
  }
  require(control.mode() == Mode::economy, "initial mode");
  for (int i = 0; i < 64; ++i) require(!control.observe(mixed), "mixed traffic");
  require(control.mode() == Mode::balanced && control.limit(max_batch) == 8 &&
              control.limit(2) == 2, "mixed turns respect both budgets");
  require(!control.observe(sparse) && control.limit(max_batch) == 8, "one packet cannot classify a burst");
  require(!control.observe(uniform) && !control.observe(uniform) && control.observe(uniform), "promotion");
  require(control.limit(max_batch) == max_batch, "uniform turns regain full budget");
  require(!control.observe(mixed) && control.mode() == Mode::performance && control.limit(max_batch) == 8,
          "shorten mixed turns before offload demotion");
  require(!control.observe(mixed) && control.mode() == Mode::balanced, "demotion");
  for (int i = 0; i < 8; ++i) require(!control.observe(sparse), "sparse");
  require(control.mode() == Mode::economy && control.limit(max_batch) == max_batch, "quiet mode");
  for (int i = 0; i < 100; ++i) { require(!control.observe(uniform) && !control.observe(mixed), "oscillation"); }
  control.idle();
  require(control.mode() == Mode::economy && !control.observe(uniform), "reset");
}
void switching(Credentials& c, Credentials& s) {
  Pair pair(c, s);
  require(pair.establish(), "establish");
  auto tx = SegmentedIo::attach(pair.client, ::sendmsg, false);
  auto rx = SegmentedIo::attach(pair.server, ::sendmsg, false);
  std::array<Byte, 512> data{};
  std::array<Byte, 16384> scratch{};
  for (int pass = 0; pass < 4; ++pass) {
    require(!tx->reserved() && !rx->reserved(), "idle allocation");
    rx->enable_gro();
    bool group = tx->begin();
    for (int i = 0; i < 16; ++i) {
      data[0] = Byte(i);
      require(pair.client.write(data), "write");
    }
    if (group) require(tx->finish(), "flush");
    for (int i = 0; i < 16; ++i) {
      if (i == pass) rx->idle();
      data[0] = Byte(i);
      require(std::ranges::equal(pair.server.read(scratch), data), "transition delivery");
    }
    require(!rx->pending() && pair.server.read(scratch).empty(), "extra transition delivery");
    tx->idle();
    rx->idle();
  }
}
void mixed_after_promotion(Credentials& c, Credentials& s) {
  Pair pair(c, s);
  require(pair.establish(), "handshake");
  auto rx = SegmentedIo::attach(pair.server);
  std::array<Byte, 16384> scratch{};
  Buffer payload{};
  for (size_t length : {1u, 128u, 1435u, 17u, 512u, 1420u}) {
    for (size_t i = 0; i < length; ++i) payload[i] = Byte(length + i);
    auto bytes = Bytes(payload).first(length);
    require(pair.client.write(bytes) && std::ranges::equal(pair.server.read(scratch), bytes) && !rx->pending(),
            "mixed single datagram after promotion");
  }
}
void metadata() {
  msghdr msg{};
  require(SegmentedIo::segment_length(msg, 1472) == 1472 && !SegmentedIo::segment_length(msg, 1473) &&
              !SegmentedIo::segment_length(msg, 0),
          "unsegmented bounds");
  alignas(cmsghdr) unsigned char ctrl[CMSG_SPACE(sizeof(int))]{};
  msg.msg_control = ctrl;
  msg.msg_controllen = sizeof(ctrl);
  auto* c = CMSG_FIRSTHDR(&msg);
  c->cmsg_level = IPPROTO_UDP;
  c->cmsg_type = UDP_GRO;
  c->cmsg_len = CMSG_LEN(sizeof(int));
  auto length = [&](int n) {
    std::memcpy(CMSG_DATA(c), &n, sizeof(n));
    return SegmentedIo::segment_length(msg, 2001);
  };
  require(length(1000) == 1000 && !length(0) && !length(-1) && !length(1473), "GRO stride");
  for (int flags : {MSG_TRUNC, MSG_CTRUNC}) {
    msg.msg_flags = flags;
    require(!length(1000), "truncation");
  }
  msg.msg_flags = 0;
  --c->cmsg_len;
  require(!length(1000), "malformed control");
}
void failures(Credentials& c, Credentials& s) {
  Pair pair(c, s);
  bool rejected = false;
  try {
    SegmentedIo::attach(pair.server);
  } catch (const std::runtime_error&) { rejected = true; }
  require(rejected && pair.establish(), "pre-authentication");
  auto partial = [](int, const msghdr*, int) -> ssize_t { return 1; };
  auto tx = SegmentedIo::attach(pair.client, partial);
  std::array<Byte, 128> data{};
  tx->begin();
  require(pair.client.write(data) && pair.client.write(data), "enqueue");
  require(!tx->finish() && !tx->finish() && !tx->stats().fallback && !pair.link.b.readable(5),
          "ambiguous send must never retry");
}
void loss(Credentials& c, Credentials& s) {
  Pair pair(c, s);
  require(pair.establish(), "establish");
  auto tx = SegmentedIo::attach(pair.client);
  auto rx = SegmentedIo::attach(pair.server);
  std::array<Byte, 128> data{};
  std::array<Byte, 16384> scratch{};
  Buffer lost{}, wire{};
  require(pair.client.write(data) && recv(pair.link.b.fd(), lost.data(), lost.size(), 0) > 0, "drop");
  data[0] = 42;
  require(pair.client.write(data), "next");
  auto n = recv(pair.link.b.fd(), wire.data(), wire.size(), 0);
  require(n > 0, "capture");
  for (int i = 0; i < 2; ++i) {
    require(send(pair.link.a.fd(), wire.data(), n, 0) == n, "send");
    auto r = pair.server.read(scratch);
    require(i ? r.empty() : std::ranges::equal(r, data), "loss and replay");
  }
  tx->begin();
  require(pair.client.write(data) && pair.client.write(data) && tx->finish(), "resume");
  for (int i = 0; i < 2; ++i) require(std::ranges::equal(pair.server.read(scratch), data), "resume delivery");
}
void exercise(Credentials& c, Credentials& s, SegmentedIo::Sender sender) {
  Pair pair(c, s);
  require(pair.establish(), "handshake");
  auto tx = SegmentedIo::attach(pair.client, sender);
  auto rx = SegmentedIo::attach(pair.server, ::sendmsg, sender != unsupported);
  std::array<Byte, 16384> scratch{};
  std::array<Byte, max_plain> data{};
  tx->begin();
  for (int i = 0; i < 32; ++i) {
    data[0] = Byte(i);
    require(pair.client.write(Bytes(data).first(i < 16 ? max_plain : 128)), "write");
  }
  require(tx->finish(), "flush");
  for (int i = 0; i < 32; ++i) {
    auto r = pair.server.read(scratch);
    require(r.size() == (i < 16 ? max_plain : 128) && r.front() == i, "boundary");
  }
  require(!rx->pending() && pair.server.read(scratch).empty(), "extra data");
  printf("grouped=%lu split=%lu fallback=%lu\n", tx->stats().grouped, rx->stats().split, tx->stats().fallback);
  if (sender == unsupported) require(tx->stats().fallback == 1 && !tx->stats().grouped && !tx->begin(), "fallback");
  else
    require(tx->stats().grouped == 32 || (!tx->stats().grouped && tx->stats().fallback == 1),
            "grouping or unsupported kernel");
}
}  // namespace
int main() {
  transitions();
  metadata();
  for (auto suite : {Suite::aes128, Suite::chacha}) {
    Credentials c("client", suite), s("server", Suite::aes_preferred);
    switching(c, s);
    mixed_after_promotion(c, s);
    failures(c, s);
    loss(c, s);
    exercise(c, s, ::sendmsg);
    exercise(c, s, unsupported);
  }
}
