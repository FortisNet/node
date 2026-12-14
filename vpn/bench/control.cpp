// Measurement controls only. The authenticated session implementation never selects these.
#include "tun_fixture.hpp"
int main(int argc, char** argv) {
  const char* lab = std::getenv("FORTIS_DISPOSABLE_LAB");
  require(lab && !strcmp(lab, "yes") && argc == 2, "lab only");
  check_namespace();
  const bool framing = !strcmp(argv[1], "framing");
  require(framing || !strcmp(argv[1], "raw"), "control");
  Tun left(1), right(2);
  Pool pool;
  Buffer record{}, received{};
  Link link;
  exercise(
      [&](bool reverse, int width) {
        auto route = reverse ? Route{path.destination, path.source} : path;
        int in = reverse ? right.fd() : left.fd(), out = reverse ? left.fd() : right.fd();
        int total = 0;
        for (int i = 0; i < width; ++i) {
          auto& buffer = pool.writable(0);
          auto n = read(in, buffer.data(), buffer.size());
          require(n >= 28 && n <= 1420, "tun read");
          Bytes data = Bytes(buffer).first(n);
          if (framing) {
            Packet packet{0, uint16_t(n)};
            auto encoded = encode(pool, std::span(&packet, 1), route, single, record);
            require(encoded.count == 1, "frame");
            auto count = ssize_t(encoded.length);
            require(send(link.a.fd(), record.data(), count, 0) == count &&
                        recv(link.b.fd(), received.data(), received.size(), 0) == count,
                    "local UDP");
            auto result = decode(Bytes(received).first(count), route);
            require(result.count == 1, "parse");
            data = result.members[0];
            total += count + 28;
          } else {
            require(route.permits(data), "source");
            total += n;
          }
          require(write(out, data.data(), data.size()) == n, "sink");
        }
        return total;
      },
      framing ? "tun-frame-control" : "tun-raw");
}
