#include "session.hpp"
#include "fixture.hpp"
#include <algorithm>
#include <cstdio>
#include <random>
using namespace vpn;
using namespace vpn::lab;

int main() {
  Credentials c("client", Suite::aes128), s("server", Suite::aes128);
  puts("profile,session,sequence,inner,udp_payload,elapsed_ns,record_type,setup_ns");
  for (int i = 0; i < 64; ++i)
    for (bool padded : {false, true}) {
      auto start = Time::now();
      Pair pair(c, s);
      require(pair.establish(), "handshake");
      auto setup = std::chrono::duration_cast<std::chrono::nanoseconds>(Time::now() - start).count();
      Pool pool;
      auto q = std::array{synthetic(pool, 0, 64), synthetic(pool, 1, 96)};
      Buffer plain{}, captured{};
      std::array<Byte, 16384> decrypted{};
      std::array<int, 64> labels{};
      std::fill_n(labels.begin(), 32, 1);
      std::mt19937 rng(12345 + i);
      std::shuffle(labels.begin(), labels.end(), rng);
      for (size_t j = 0; j < labels.size(); ++j) {
        auto& p = q[labels[j]];
        auto from = Time::now();
        auto r = encode(pool, std::span(&p, 1), forward, padded ? enhanced : single, plain);
        require(r.count == 1 && pair.client.write(Bytes(plain).first(r.length)), "write");
        auto n = recv(pair.link.b.fd(), captured.data(), captured.size(), MSG_PEEK | MSG_TRUNC);
        auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Time::now() - from).count();
        require(n == ssize_t(r.length + 37) && captured[0] == 23, "wire format");
        require(decode(pair.server.read(decrypted), forward).count == 1, "read");
        printf("%s,%d,%zu,%u,%zd,%lld,%u,%lld\n", padded ? "bucket" : "single", i, j, unsigned(p.length), n,
               (long long)ns, unsigned(captured[0]), (long long)setup);
      }
    }
}
