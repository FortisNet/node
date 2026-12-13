#include "batch.hpp"
#include "loopback.hpp"
#include "metrics.hpp"
#include <cstring>
using namespace vpn;
using namespace vpn::lab;
int main() {
  header();
  Link sockets;
  Pool tx, rx;
  Batch batch;
  std::array<Packet, max_batch> output{};
  for (int trial = 0; trial < 3; ++trial)
    for (int size : sizes)
      for (int width : {1, 4, 16, 32}) {
        auto cycle = [&](int start) {
          int bytes = 0;
          for (int i = 0; i < width; ++i) {
            int id = start + i, n = size_at(size, id);
            std::memcpy(tx.writable(i).data(), &id, sizeof(id));
            require(batch.enqueue(tx, {uint16_t(i), uint16_t(n)}), "queue");
            bytes += n;
          }
          require(batch.flush(sockets.a.fd()) == width, "short batch");
          size_t dropped = 0;
          require(batch.receive(sockets.b.fd(), rx, std::span(output).first(width), dropped) == width && !dropped,
                  "loss");
          for (int i = 0; i < width; ++i) {
            auto n = size_at(size, start + i);
            require(output[i].length == n && !std::memcmp(tx.writable(i).data(), rx.view(output[i]).data(), n),
                    "corrupt");
          }
          return bytes;
        };
        for (int i = 0; i < 1024; i += width) cycle(i);
        constexpr int count = 30720;
        int64_t bytes = 0;
        Meter meter(count / width);
        for (int i = 0; i < count; i += width) {
          auto now = Clock::now();
          bytes += cycle(i);
          meter.sample(now);
        }
        meter.report("mmsg" + std::to_string(width), size, trial, count, bytes, bytes + count * 28);
      }
}
