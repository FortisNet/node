// Linux foreground supervisor for one pinned point peer in a private lab.
// Only the child handles DTLS or inner packets. No forwarding or DNS changes.
#include "point_worker.hpp"
#include <linux/if_tun.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/wait.h>

namespace {
using namespace vpn::point;
volatile std::sig_atomic_t stopping = 0;
void stop(int) { stopping = 1; }

struct File {
  int fd;
  explicit File(int descriptor) : fd(descriptor) { require(fd >= 0, "descriptor"); }
  File(const File&) = delete;
  void reset() {
    if (fd >= 0) close(std::exchange(fd, -1));
  }
  ~File() { reset(); }
};

class Adapter {
  File file_{open("/dev/net/tun", O_RDWR | O_NONBLOCK | O_CLOEXEC)};
  ifreq req_{};

 public:
  Adapter() {
    std::strcpy(req_.ifr_name, "fwpoint0");
    req_.ifr_flags = static_cast<short>(IFF_TUN | IFF_NO_PI | IFF_TUN_EXCL);
    require(ioctl(fd(), TUNSETIFF, &req_) == 0, "exclusive TUN");
  }
  int fd() const { return file_.fd; }
  void activate() {
    Socket control;
    auto set = [&](unsigned long operation, uint32_t ip) {
      sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_addr.s_addr = htonl(ip);
      std::memcpy(&req_.ifr_addr, &addr, sizeof(addr));
      require(ioctl(control.fd(), operation, &req_) == 0, "point route");
    };
    set(SIOCSIFADDR, 0xc0000202);
    set(SIOCSIFNETMASK, 0xffffffff);
    set(SIOCSIFDSTADDR, 0xc0000201);
    req_.ifr_mtu = vpn::inner_mtu;
    require(ioctl(control.fd(), SIOCSIFMTU, &req_) == 0, "MTU");
    req_.ifr_flags = IFF_UP | IFF_POINTOPOINT | IFF_NOARP;
    require(ioctl(control.fd(), SIOCSIFFLAGS, &req_) == 0, "activate");
  }
};

// The configured address constrains admission. Only a verified certificate
// and a reciprocal protected acknowledgement can cause the route to go up.
bool accept_peer(Socket& udp, const sockaddr_in& local, in_addr allowed) {
  require(bind(udp.fd(), reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == 0, "listen");
  while (!stopping) {
    pollfd event{udp.fd(), POLLIN, 0};
    auto n = poll(&event, 1, 500);
    if (!n || (n < 0 && errno == EINTR)) continue;
    require(n > 0 && event.revents == POLLIN, "listen poll");
    sockaddr_in peer{};
    socklen_t size = sizeof(peer);
    unsigned char first{};
    auto bytes = recvfrom(udp.fd(), &first, 1, MSG_PEEK | MSG_TRUNC, reinterpret_cast<sockaddr*>(&peer), &size);
    if (bytes < 0 && (errno == EAGAIN || errno == EINTR)) continue;
    require(bytes >= 0, "receive");
    if (peer.sin_addr.s_addr != allowed.s_addr || !peer.sin_port || bytes < 25 || bytes > 1500 || first != 22) {
      recv(udp.fd(), &first, 1, 0);
      continue;
    }
    require(connect(udp.fd(), reinterpret_cast<sockaddr*>(&peer), size) == 0, "connect");
    return true;
  }
  return false;
}

struct Child {
  pid_t pid;
  explicit Child(pid_t id) : pid(id) {}
  Child(const Child&) = delete;
  ~Child() {
    // Bound shutdown even if the worker is stalled.
    for (int i = 0; i < 50; ++i) {
      if (waitpid(pid, nullptr, WNOHANG) == pid) return;
      usleep(10000);
    }
    kill(pid, SIGKILL);
    while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
  }
};

void serve(Socket& udp) {
  Adapter tun;
  int pair[2];
  require(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0, "control");
  File supervisor(pair[0]), worker(pair[1]);
  auto parent = getpid();
  auto pid = fork();
  require(pid >= 0, "fork");
  if (!pid) {
    std::signal(SIGTERM, SIG_DFL);
    std::signal(SIGINT, SIG_DFL);
    supervisor.reset();
    if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != parent ||
        dup2(worker.fd, 0) < 0 || dup2(worker.fd, 1) < 0) _exit(2);
    worker.reset();
    try {
      restrict_worker(tun.fd());
      transfer(true, udp, tun.fd());
      _exit(0);
    } catch (const std::exception& error) {
      std::fprintf(stderr, "Point session ended (%s)\n", error.what());
      _exit(1);
    }
  }
  worker.reset();
  Child child(pid);
  File channel(std::exchange(supervisor.fd, -1));
  auto deadline = Time::now() + 13s;
  char expected = 'P';
  while (!stopping && Time::now() < deadline) {
    pollfd event{channel.fd, POLLIN, 0};
    auto n = poll(&event, 1, 200);
    if (!n || (n < 0 && errno == EINTR)) continue;
    char value{};
    if (n < 0 || event.revents != POLLIN || read(channel.fd, &value, 1) != 1 ||
        !expected || value != expected || stopping) break;
    if (value == 'P') {
      tun.activate();
      if (send(channel.fd, "G", 1, MSG_NOSIGNAL) != 1) break;
      expected = 'R';
    } else {
      expected = 0;
      deadline = Time::now() + 4min;
      std::fprintf(stderr, "Private point active\n");
    }
  }
  send(channel.fd, "X", 1, MSG_NOSIGNAL);
}
}  // namespace

int main(int argc, char** argv) {
  try {
    auto lab = std::getenv("FORTIS_DISPOSABLE_LAB");
    require(lab && !std::strcmp(lab, "yes") && argc == 4, "lab only: fortiswired LOCAL PORT ALLOWED_CLIENT");
    auto local = address(argv[1], argv[2]);
    auto allowed = address(argv[3], "1").sin_addr;
    require(local.sin_addr.s_addr != allowed.s_addr && ntohs(local.sin_port) >= 1024, "distinct endpoints");
    require(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0, "privileges");
    std::signal(SIGTERM, stop);
    std::signal(SIGINT, stop);
    std::signal(SIGPIPE, SIG_IGN);
    while (!stopping) {
      Socket udp;
      if (!accept_peer(udp, local, allowed)) break;
      auto earliest = Time::now() + 250ms;
      serve(udp);
      if (!stopping && Time::now() < earliest) usleep(250000);
    }
  } catch (const std::exception& error) {
    std::fprintf(stderr, "FortisWire supervisor stopped (%s)\n", error.what());
    return 1;
  }
}
