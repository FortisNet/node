#pragma once
#include "workload.hpp"
#include "record.hpp"
#include <memory>
#include "worker.hpp"
#include <fcntl.h>
#include <linux/if_tun.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <ifaddrs.h>
#include <cstdlib>

namespace {
using namespace vpn;
// A disposable point-to-point link. No persistent devices or default route.
class Tun {
  struct File {
    int fd = open("/dev/net/tun", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    ~File() {
      if (fd >= 0) close(fd);
    }
    File() = default;
    File(const File&) = delete;
    File& operator=(const File&) = delete;
  };
  std::vector<File> queues_;

 public:
  explicit Tun(int index, size_t count = 1) : queues_(checked_count(count)) {
    Socket control;
    ifreq req{};
    req.ifr_flags = static_cast<short>(IFF_TUN | IFF_NO_PI | IFF_TUN_EXCL | (count > 1 ? IFF_MULTI_QUEUE : 0));
    std::snprintf(req.ifr_name, IFNAMSIZ, "lab%d", index);
    require(fd() >= 0 && ioctl(fd(), TUNSETIFF, &req) == 0, "exclusive tun");
    // Only attach additional queues to the device we just created exclusively.
    req.ifr_flags &= ~IFF_TUN_EXCL;
    for (size_t i = 1; i < count; ++i) require(fd(i) >= 0 && ioctl(fd(i), TUNSETIFF, &req) == 0, "attach TUN queue");
    auto configure = [&](unsigned long cmd, uint32_t address) {
      sockaddr_in in{};
      in.sin_family = AF_INET;
      in.sin_addr.s_addr = htonl(address);
      std::memcpy(&req.ifr_addr, &in, sizeof(in));
      require(ioctl(control.fd(), cmd, &req) == 0, "tun address");
    };
    configure(SIOCSIFADDR, 0xc0000200 + index);
    configure(SIOCSIFNETMASK, 0xffffffff);
    configure(SIOCSIFDSTADDR, 0xc0000200 + 3 - index);
    req.ifr_mtu = 1420;
    require(ioctl(control.fd(), SIOCSIFMTU, &req) == 0, "tun mtu");
    req.ifr_flags = IFF_UP | IFF_POINTOPOINT | IFF_NOARP;
    require(ioctl(control.fd(), SIOCSIFFLAGS, &req) == 0, "tun up");
  }
  Tun(const Tun&) = delete;
  Tun& operator=(const Tun&) = delete;
  static size_t checked_count(size_t count) {
    require(count >= 1 && count <= 4, "TUN queue count");
    return count;
  }
  int fd(size_t queue = 0) const { return queues_.at(queue).fd; }
};
constexpr Route path{{192, 0, 2, 1}, {192, 0, 2, 2}};
void check_namespace() {
  ifaddrs* list = nullptr;
  require(getifaddrs(&list) == 0, "interface check");
  std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> interfaces(list, freeifaddrs);
  for (auto* it = list; it; it = it->ifa_next)
    require(!(it->ifa_flags & IFF_UP) || (it->ifa_flags & IFF_LOOPBACK), "requires isolated network");
}
}  // namespace
