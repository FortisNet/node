// Standalone Linux microbenchmark. Registration and application work are excluded.
// c++ -O2 -std=c++17 tests/https_readiness_benchmark.cpp -o /tmp/readiness
#include <poll.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
void check(bool ok) {
  if (!ok) {
    std::fprintf(stderr, "socket setup failed or readiness count changed\n");
    std::exit(1);
  }
}

template <typename Wait>
double measure(int ready, Wait wait) {
  constexpr int iterations = 1000;
  check(wait() == ready);
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < iterations; ++i) check(wait() == ready);
  const auto elapsed = std::chrono::steady_clock::now() - start;
  return std::chrono::duration<double, std::micro>(elapsed).count() / iterations;
}

void compare(int count) {
  const int queue = epoll_create1(EPOLL_CLOEXEC);
  check(queue >= 0);
  std::vector<pollfd> readers(count);
  std::vector<int> writers(count);
  std::vector<epoll_event> events(count);
  for (int i = 0; i < count; ++i) {
    int pair[2];
    check(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    readers[i] = {pair[0], POLLIN, 0};
    writers[i] = pair[1];
    epoll_event interest{};
    interest.events = EPOLLIN;
    interest.data.fd = pair[0];
    check(epoll_ctl(queue, EPOLL_CTL_ADD, pair[0], &interest) == 0);
  }
  // Unread bytes keep exactly the chosen descriptors level-triggered.
  int written = 0;
  for (int ready : {1, count}) {
    while (written < ready) check(write(writers[written++], "x", 1) == 1);
    const double scan = measure(ready, [&] { return poll(readers.data(), readers.size(), 0); });
    const double indexed = measure(ready, [&] { return epoll_wait(queue, events.data(), count, 0); });
    std::printf("%d,%d,%.3f,%.3f\n", count, ready, scan, indexed);
  }
  close(queue);
  for (int fd : writers) close(fd);
  for (const auto& reader : readers) close(reader.fd);
}
}  // namespace

int main() try {
  std::puts("sockets,ready,poll_us,epoll_us");
  for (int count : {64, 256, 1024, 4096}) compare(count);
} catch (...) {
  std::fputs("readiness benchmark failed\n", stderr);
  return 1;
}
