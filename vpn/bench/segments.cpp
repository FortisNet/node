// Socket-only experiment with immutable, equal-sized DTLS datagrams.
// Never combine different peers or pass a GRO buffer directly to OpenSSL.
#include "fixture.hpp"
#include "session.hpp"
#include <linux/udp.h>
#include <cstdio>
#include <ctime>

using namespace vpn;
using namespace vpn::lab;
namespace {
constexpr unsigned count = 32768;
enum Mode { messages, segment, coalesce };
struct Vector {
  std::array<Buffer, max_batch> data;
  std::array<iovec, max_batch> iov{};
  std::array<mmsghdr, max_batch> headers{};
  Vector() {
    for (size_t i = 0; i < max_batch; ++i) {
      iov[i] = {data[i].data(), max_packet};
      headers[i].msg_hdr.msg_iov = &iov[i];
      headers[i].msg_hdr.msg_iovlen = 1;
    }
  }
  Vector(const Vector&) = delete;
};
struct Trial {
  Link transport;
  Vector tx, rx;
  std::array<Byte, max_batch * max_packet> merged;
  size_t length = 0;
  unsigned width;
  Mode mode;
  Trial(unsigned group, Mode variant) : width(group), mode(variant) {}
  void setup(Pair& pair, size_t size) {
    Pool pool;
    Packet p = synthetic(pool, 0, size);
    for (unsigned i = 0; i < width; ++i) {
      pool.writable(0)[28] = Byte(i);
      Buffer record;
      auto r = encode(pool, std::span(&p, 1), forward, single, record);
      require(r.count == 1 && pair.client.write(Bytes(record).first(r.length)), "seal");
      auto n = recv(pair.link.b.fd(), tx.data[i].data(), max_packet, MSG_TRUNC);
      require(n > 0 && n <= 1472 && (!i || size_t(n) == length), "record length");
      length = n;
      tx.iov[i].iov_len = length;
    }
    if (mode != messages) {
      int bytes = int(length), on = 1;
      require(setsockopt(transport.a.fd(), IPPROTO_UDP, UDP_SEGMENT, &bytes, sizeof(bytes)) == 0, "UDP_SEGMENT");
      if (mode == coalesce)
        require(setsockopt(transport.b.fd(), IPPROTO_UDP, UDP_GRO, &on, sizeof(on)) == 0, "UDP_GRO");
    }
    // Verify split records once against the original authenticated association.
    std::array<Byte, 16384> scratch{};
    cycle([&](unsigned i, const Byte* wire) {
      require(send(pair.link.a.fd(), wire, length, 0) == ssize_t(length), "deliver");
      auto r = decode(pair.server.read(scratch), forward);
      pool.writable(0)[28] = Byte(i);
      require(r.count == 1 && std::ranges::equal(r.members[0], pool.view(p)), "record integrity");
    });
  }
  template <class Consumer>
  unsigned cycle(Consumer consume) {
    if (mode == messages) require(sendmmsg(transport.a.fd(), tx.headers.data(), width, 0) == int(width), "sendmmsg");
    else {
      msghdr msg{};
      msg.msg_iov = tx.iov.data();
      msg.msg_iovlen = width;
      require(sendmsg(transport.a.fd(), &msg, 0) == ssize_t(width * length), "segment");
    }
    unsigned groups = 0;
    auto verify = [&](unsigned i, const Byte* data) {
      require(i < width && !std::memcmp(data, tx.data[i].data(), length), "ciphertext mismatch");
      consume(i, data);
    };
    if (mode != coalesce) {
      require(recvmmsg(transport.b.fd(), rx.headers.data(), width, 0, nullptr) == int(width), "recvmmsg");
      for (unsigned i = 0; i < width; ++i) {
        require(rx.headers[i].msg_len == length && !(rx.headers[i].msg_hdr.msg_flags & MSG_TRUNC), "boundary");
        verify(i, rx.data[i].data());
      }
      return width;
    }
    unsigned seen = 0;
    while (seen < width) {
      alignas(cmsghdr) unsigned char control[CMSG_SPACE(sizeof(int))]{};
      iovec span{merged.data(), merged.size()};
      msghdr msg{};
      msg.msg_iov = &span;
      msg.msg_iovlen = 1;
      msg.msg_control = control;
      msg.msg_controllen = sizeof(control);
      auto n = recvmsg(transport.b.fd(), &msg, 0);
      require(n > 0 && !(msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)), "truncated GRO");
      int stride = 0;
      for (auto* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
        require(c->cmsg_level == IPPROTO_UDP && c->cmsg_type == UDP_GRO && c->cmsg_len == CMSG_LEN(sizeof(stride)) &&
                    !stride,
                "unexpected control");
        std::memcpy(&stride, CMSG_DATA(c), sizeof(stride));
      }
      require((stride ? stride : n) == ssize_t(length) && size_t(n) % length == 0, "GRO boundary");
      for (size_t offset = 0; offset < size_t(n); offset += length) verify(seen++, merged.data() + offset);
      ++groups;
    }
    return groups;
  }
};

void run(Pair& pair, unsigned width, unsigned size, Mode mode, int trial) {
  Trial test(width, mode);
  test.setup(pair, size);
  auto cycle = [&] { return test.cycle([](unsigned, const Byte*) {}); };
  for (unsigned i = 0; i < 1024; i += width) cycle();
  unsigned groups = 0;
  auto cpu = std::clock();
  auto start = Time::now();
  for (unsigned i = 0; i < count; i += width) groups += cycle();
  auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Time::now() - start).count();
  auto used = std::clock() - cpu;
  std::printf("%d,%s,%u,%zu,%u,%u,%u,%lld,%.0f\n", trial,
              mode == messages  ? "mmsg"
              : mode == segment ? "gso"
                                : "gso_gro",
              size, test.length, width, count, groups, (long long)elapsed, 1e9 * used / CLOCKS_PER_SEC);
}
}  // namespace
int main() {
  Credentials c("client", Suite::aes128), s("server", Suite::aes128);
  Pair pair(c, s);
  require(pair.establish(), "DTLS");
  puts("trial,mode,inner_bytes,record_bytes,width,packets,receive_groups,wall_ns,cpu_ns");
  for (int trial = 1; trial <= 3; ++trial)
    for (unsigned size : {64, 512, 1400})
      for (unsigned width : {4, 16, 32})
        for (int i = 0; i < 3; ++i) run(pair, width, size, Mode((trial - 1 + i) % 3), trial);
}
