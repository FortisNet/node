#pragma once
#include <thread>
#if !defined(FW_KERNEL_GUEST_TEST) || !defined(FW_REQUIRE_AEGIS) || !defined(FW_AEGIS_LOOPBACK)
#error "The native comparison requires the strict guest fixture"
#endif
namespace {
using namespace vpn::lab;
struct NativeSession {
  Credentials c{"client",device_suites()}, s{"server",device_suites()};
  Pair pair{c,s};
  NativeSession() {
    require(pair.establish() && pair.server.data_suite()==experimental::data_cipher, "strict AEGIS");
    int fd = open("/dev/fwlab",O_WRONLY|O_CLOEXEC);
    require(fd>=0 && pair.offload_test_client(fd) && pair.offload_test_server(fd),"pair handoff");
    close(fd);
    require(std::system("/bin/sh /work/up.sh")==0,"interface setup");
  }
  ~NativeSession() {
    if (std::system("ip link set lab1 down && ip link set lab2 down") != 0)
      std::fprintf(stderr,"NATIVE-FAIL teardown\n");
  }
};
}

namespace {
// A second socket pair exercises the opposite direction independently.
// Each reader checks payloads before a shutdown under load.
inline void stress_session(NativeSession& session) {
  using namespace vpn;
  auto& pair = session.pair;
  require(!pair.client.ready() && !pair.server.ready(),"retired endpoint still active");
  std::array<Byte,1500> invalid{};
  invalid[0] = 0xe1;
  for (int fd : {pair.link.a.fd(), pair.link.b.fd()}) {
    for (int n : {0,1,4,5,20,21,54,55,56,1447,1448,1500})
      require(send(fd,invalid.data(),n,0)==n,"malformed datagram fixture");
  }
  std::atomic_int ready{}, failed{};
  auto direction = [&](std::stop_token stop, int id) {
    try {
      Socket src, dst;
      endpoint(src.fd(),id,id);
      const auto target = endpoint(dst.fd(),3-id,id);
      unsigned i = 0;
      while (!stop.stop_requested()) {
        unsigned received = 0;
        int sent = sendto(src.fd(), &i, sizeof i, 0, reinterpret_cast<const sockaddr*>(&target), sizeof target);
        if (i < 1024) {
          require(sent==sizeof i && dst.readable(1500) &&
                  recv(dst.fd(),&received,sizeof received,MSG_TRUNC)==sizeof i &&
                  received==i, "duplex verification");
          if (++i==1024) ++ready;
        } else {
          // During teardown either success or a closed interface is expected.
          recv(dst.fd(), &received, sizeof received, MSG_DONTWAIT);
        }
      }
    } catch (...) { ++failed; }
  };
  std::jthread left(direction,1), right(direction,2);
  const auto deadline=Time::now()+std::chrono::seconds(10);
  while (ready<2 && !failed && Time::now()<deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  require(ready==2 && !failed,"duplex stress");
  require(std::system("ip link set lab1 down && ip link set lab2 down")==0,"shutdown under load");
  left.request_stop();
  right.request_stop();
  left.join();
  right.join();
  require(!failed && std::system("ip link set lab1 up")!=0 &&
          std::system("ip link set lab2 up")!=0,"retired session reopened");
}
}
