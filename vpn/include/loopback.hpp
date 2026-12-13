#pragma once
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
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
  static int open_socket() {
#ifdef __APPLE__
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd >= 0 && (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || fcntl(fd, F_SETFL, O_NONBLOCK) < 0)) {
      close(fd);
      return -1;
    }
    return fd;
#else
    return socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
#endif
  }
  int fd_ = open_socket();

 public:
  Socket() { require(fd_ >= 0, "socket"); }
  Socket(const Socket&) = delete;
  Socket& operator=(const Socket&) = delete;
  Socket(Socket&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
  ~Socket() {
    if (fd_ >= 0) close(fd_);
  }
  int fd() const { return fd_; }
  bool readable(int timeout_ms) const {
    pollfd descriptor{fd_, POLLIN, 0};
    return poll(&descriptor, 1, timeout_ms) == 1 && (descriptor.revents & POLLIN);
  }
  sockaddr_in bind_local() const {
    sockaddr_in address{};
    address.sin_family = AF_INET;
#ifdef __APPLE__
    address.sin_len = sizeof(address);
#endif
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t n = sizeof(address);
    require(bind(fd_, reinterpret_cast<sockaddr*>(&address), n) == 0, "bind");
    require(getsockname(fd_, reinterpret_cast<sockaddr*>(&address), &n) == 0, "getsockname");
    return address;
  }
  void connect_local(const sockaddr_in& peer) const {
    require(peer.sin_addr.s_addr == htonl(INADDR_LOOPBACK) &&
                connect(fd_, reinterpret_cast<const sockaddr*>(&peer), sizeof(peer)) == 0,
            "connect");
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
}  // namespace vpn::lab
