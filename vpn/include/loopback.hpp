#pragma once
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <stdexcept>
#include <utility>

namespace vpn::lab {
inline void require(bool ok, const char* reason) {
  if (!ok) throw std::runtime_error(reason);
}

// No externally supplied endpoint, wildcard bind, TUN or routing privileges.
class Socket {
  int fd_ = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
 public:
  Socket() { require(fd_ >= 0, "socket"); }
  Socket(const Socket&) = delete;
  Socket& operator=(const Socket&) = delete;
  ~Socket() { close(fd_); }
  int fd() const { return fd_; }
  sockaddr_in bind_local() const {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t n = sizeof(address);
    require(bind(fd_, reinterpret_cast<sockaddr*>(&address), n) == 0, "bind");
    require(getsockname(fd_, reinterpret_cast<sockaddr*>(&address), &n) == 0, "getsockname");
    return address;
  }
  void connect_local(const sockaddr_in& peer) const {
    require(peer.sin_addr.s_addr == htonl(INADDR_LOOPBACK) &&
            connect(fd_, reinterpret_cast<const sockaddr*>(&peer), sizeof(peer)) == 0, "connect");
  }
};
struct Link {
  Socket a, b;
  Link() {
    auto left = a.bind_local(), right = b.bind_local();
    a.connect_local(right);
    b.connect_local(left);
  }
};
}
