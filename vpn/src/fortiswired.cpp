// Linux foreground supervisor for managed gateways and disposable point tests.
// Only the child handles DTLS or inner packets. No forwarding or DNS changes.
#include "point_worker.hpp"
#include <linux/if_tun.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <vector>
#include <grp.h>
#include <iostream>
#include <ctime>
#include <sstream>
#include <sys/file.h>
#include <openssl/x509v3.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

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
  explicit Adapter(unsigned index) {
    std::snprintf(req_.ifr_name, IFNAMSIZ, "fwpoint%u", index);
    req_.ifr_flags = static_cast<short>(IFF_TUN | IFF_NO_PI | IFF_TUN_EXCL);
    require(ioctl(fd(), TUNSETIFF, &req_) == 0, "exclusive TUN");
  }
  int fd() const { return file_.fd; }
  void activate(unsigned slot, bool dual = false) {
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
    set(SIOCSIFDSTADDR, 0xc0000200 + client_host(slot));
    req_.ifr_mtu = vpn::inner_mtu;
    require(ioctl(control.fd(), SIOCSIFMTU, &req_) == 0, "MTU");
    req_.ifr_flags = IFF_UP | IFF_POINTOPOINT | IFF_NOARP;
    require(ioctl(control.fd(), SIOCSIFFLAGS, &req_) == 0, "activate");
    if (dual) {
      File ipv6(socket(AF_INET6, SOCK_DGRAM | SOCK_CLOEXEC, 0));
      struct Address6 {
        in6_addr address{};
        uint32_t prefix = 64;
        int index{};
      } local;
      local.index = int(if_nametoindex(req_.ifr_name));
      auto& ip = local.address.s6_addr;
      ip[0] = 0xfd;
      ip[1] = 0x46;
      ip[2] = 0x57;
      ip[5] = static_cast<unsigned char>(slot);
      ip[15] = 2;
      require(local.index && ioctl(ipv6.fd, SIOCSIFADDR, &local) == 0, "IPv6 lease route");
    }
  }
};

// The configured address constrains admission. Only a verified certificate
// and a reciprocal protected acknowledgement can cause the route to go up.
void listen_on(Socket& udp, const sockaddr_in& local) {
  require(bind(udp.fd(), reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == 0, "listen");
}

// A slot may have several operator-approved uplinks. Only a fresh
// authenticated association can replace its current transport.
class PeerSources {
  std::array<in_addr_t, 4> sources_{};
  size_t count_ = 0;

 public:
  bool roaming = false;
  bool allows(in_addr peer) const {
    for (size_t i = 0; i < count_; ++i)
      if (sources_[i] == peer.s_addr) return true;
    return false;
  }

  static PeerSources parse(std::string_view list, in_addr local) {
    PeerSources result;
    if (list == "roam") {
      result.roaming = true;
      return result;
    }
    for (;;) {
      auto end = list.find(',');
      require(result.count_ < result.sources_.size(), "too many gateway sources");
      auto ip = address(std::string(list.substr(0, end)).c_str(), "1").sin_addr;
      require(ip.s_addr != local.s_addr && !result.allows(ip), "distinct endpoints");
      result.sources_[result.count_++] = ip.s_addr;
      if (end == list.npos) return result;
      list.remove_prefix(end + 1);
    }
  }
};

bool select_peer(Socket& udp, const PeerSources& allowed) {
  sockaddr_in peer{};
  socklen_t size = sizeof(peer);
  unsigned char first{};
  auto bytes = recvfrom(udp.fd(), &first, 1, MSG_PEEK | MSG_TRUNC, reinterpret_cast<sockaddr*>(&peer), &size);
  if (bytes < 0 && (errno == EAGAIN || errno == EINTR)) return false;
  require(bytes >= 0, "receive");
  if (!allowed.allows(peer.sin_addr) || !peer.sin_port || bytes < 25 || bytes > 1500 || first != 22) {
    recv(udp.fd(), &first, 1, 0);
    return false;
  }
  require(connect(udp.fd(), reinterpret_cast<sockaddr*>(&peer), size) == 0, "connect");
  return true;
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

#include "gateway_registry.hpp"

// Operator-owned credential directory. A marker of any type (even a
// dangling symlink) denies the slot. Unexpected lookup errors fail closed.
bool admitted(unsigned index) {
  if (registry::managed) {
    auto id = registry::active(index);
    return !id.empty() && registry::permitted(index,id) && (registry::loaded[index].empty() || registry::loaded[index] == id);
  }
  struct stat info{};
  auto marker = "revoked-" + std::to_string(index + 1);
  return lstat(marker.c_str(), &info) < 0 && errno == ENOENT;
}

void serve(Socket& udp, unsigned index, const PeerCertificate* pin, bool internet) {
  Adapter tun(index);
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
      transfer(true, udp, tun.fd(), pin != nullptr, pin ? index + 1 : 0, pin, internet);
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
  while (!stopping && Time::now() < deadline && admitted(index)) {
    pollfd event{channel.fd, POLLIN, 0};
    auto n = poll(&event, 1, 200);
    if (!n || (n < 0 && errno == EINTR)) continue;
    char value{};
    if (n < 0 || event.revents != POLLIN || read(channel.fd, &value, 1) != 1 ||
        !expected || value != expected || stopping) break;
    if (!admitted(index)) break;
    if (value == 'P') {
      tun.activate(index + 1, internet && dual_stack());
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
// Each device has a dedicated port, pin and address reservation. Clients
// behind the same NAT can use independent leases. Bind all ports before
// starting any supervisor, so a bad configuration cannot partially start.
struct Device {
  std::optional<Socket> udp{std::in_place};
  sockaddr_in local;
  PeerSources allowed;
  std::optional<PeerCertificate> pin;
  bool internet = false;
};

void reusable(Socket& socket) {
  int yes = 1;
  require(!setsockopt(socket.fd(), SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)), "gateway bind");
}

#include "shared_gateway.hpp"

void service(Device& device, unsigned index) {
  while (!stopping) {
    pollfd event{device.udp->fd(), POLLIN, 0};
    auto n = poll(&event, 1, 500);
    if (!n || (n < 0 && errno == EINTR)) continue;
    require(n > 0 && event.revents == POLLIN, "listen poll");
    if (!admitted(index)) {
      unsigned char discard{};
      recv(device.udp->fd(), &discard, 1, 0);
      continue;
    }
    if (!select_peer(*device.udp, device.allowed)) continue;
    auto earliest = Time::now() + 250ms;
    serve(*device.udp, index, device.pin ? &*device.pin : nullptr, device.internet);
    if (stopping) break;
    if (Time::now() < earliest) usleep(250000);
    device.udp.emplace();
    listen_on(*device.udp, device.local);
  }
}

struct Supervisors {
  std::array<pid_t, max_devices> ids{};
  ~Supervisors() {
    for (auto id : ids) if (id > 0) kill(id, SIGTERM);
    for (auto id : ids) if (id > 0) {
      while (waitpid(id, nullptr, 0) < 0 && errno == EINTR) {}
    }
  }
};

void pool(std::vector<Device>& devices) {
  Supervisors children;
  auto parent = getpid();
  for (unsigned i = 0; i < devices.size(); ++i) {
    if (stopping) return;
    auto pid = fork();
    require(pid >= 0, "supervisor fork");
    if (!pid) {
      if (prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() != parent) _exit(2);
      // Do not retain any sibling listener in a supervisor or its worker.
      for (unsigned j = 0; j < devices.size(); ++j)
        if (i != j) devices[j].udp.reset();
      try {
        service(devices[i], i);
        _exit(0);
      } catch (const std::exception& error) {
        std::fprintf(stderr, "Device supervisor stopped (%s)\n", error.what());
        _exit(1);
      }
    }
    children.ids[i] = pid;
    devices[i].udp.reset();
  }
  while (!stopping) {
    auto pid = waitpid(-1, nullptr, WNOHANG);
    if (pid < 0 && errno == EINTR) continue;
    if (pid > 0) {
      for (auto& id : children.ids) if (id == pid) id = 0;
    }
    require(pid == 0, "device supervisor lost");
    poll(nullptr, 0, 200);
  }
}
}  // namespace

#ifdef FW_KERNEL_GUEST_TEST
#include "../tests/kernel_guest.hpp"
#endif
int main(int argc, char** argv) {
#ifdef FW_KERNEL_GUEST_TEST
  // This diagnostic build cannot serve a managed or public gateway.
  return kernel_guest::run();
#endif
  try {
#ifdef FW_AEGIS_LONDON
    require(argc == 5 && std::string_view(argv[1]) == "--exit" &&
            std::string_view(argv[2]) == "138.68.172.190" && std::string_view(argv[3]) == "41212" &&
            experimental::hardware_available(), "London qualification only");
    alarm(getenv("FW_LONDON_SOAK") && std::string_view(getenv("FW_LONDON_SOAK")) == "yes" ? 4200 : 150);
#endif
    if (argc == 2 && std::string_view(argv[1]) == "--cipher-info") return vpn::lab::print_cipher_info();
    if (argc == 2 && std::string_view(argv[1]) == "--leases") {
      registry::config();
      return registry::accept_leases();
    }
    if (argc == 2 && std::string_view(argv[1]) == "--manage") return registry::manage();
    std::vector<std::string> config;
    std::vector<char*> args;
    if (argc == 2 && std::string_view(argv[1]) == "--gateway") {
      config = registry::config();
      struct stat st{};
      require(!lstat("server.key", &st) && S_ISREG(st.st_mode) && !st.st_uid &&
              !(st.st_mode & 0077), "server key permissions");
      registry::managed = true;
      config[0] = config[0] == "exit" ? "--exit" : "--pool";
      config.insert(config.begin() + 2, "41202");
      args.push_back(argv[0]);
      for (auto& arg : config) args.push_back(arg.data());
      argc = int(args.size());
      argv = args.data();
      unsetenv("FW_DUAL_STACK");
      const auto* disposable = std::getenv("FORTIS_DISPOSABLE_LAB");
      if (!disposable || std::strcmp(disposable, "yes")) unsetenv("FORTIS_DOCKER_RX_OFFLOAD");
    }
    auto lab = std::getenv("FORTIS_DISPOSABLE_LAB");
    const bool internet = argc >= 5 && !std::strcmp(argv[1], "--exit");
    const bool pooled = internet || (argc >= 5 && !std::strcmp(argv[1], "--pool"));
    require(registry::managed || (lab && !std::strcmp(lab, "yes") && (pooled || argc == 4)),
            "lab only: fortiswired [--pool|--exit] LOCAL BASE_PORT CLIENT_IP ...");
    if (pooled) { --argc; ++argv; }
    auto count = unsigned(argc - 3);
    auto local = address(argv[1], argv[2]);
    auto base = ntohs(local.sin_port);
    require(count <= max_devices && base >= 1024 && base + count <= 65536, "port or device limit");
    require(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0, "privileges");
    std::signal(SIGTERM, stop);
    std::signal(SIGINT, stop);
    std::signal(SIGPIPE, SIG_IGN);
    std::vector<Device> devices(count);
    for (unsigned i = 0; i < count; ++i) {
      auto& device = devices[i];
      device.internet = internet;
      require(registry::managed || (!std::strchr(argv[i + 3], ',') && std::strcmp(argv[i + 3], "roam")), "single lab peer required");
      device.allowed = PeerSources::parse(argv[i + 3], local.sin_addr);
      device.local = local;
      device.local.sin_port = htons(base + i);
      if (pooled && !registry::managed) {
        device.pin.emplace(("client-" + std::to_string(i + 1) + ".pem").c_str());
        for (unsigned j = 0; j < i; ++j)
          require(!device.pin->same_pin(*devices[j].pin), "duplicate client certificate");
      }
      listen_on(*device.udp, device.local);
    }
#ifdef FW_AEGIS_LONDON
    // One test lease, distinct from the existing gateway slots 1 through 8.
    service(devices.front(), 10);
    return 0;
#endif
    const char* shared = std::getenv("FW_SHARED_GATEWAY");
    if (registry::managed || (pooled && shared && !std::strcmp(shared, "yes"))) shared_gateway(devices);
    else if (pooled) pool(devices);
    else service(devices.front(), 0);
  } catch (const std::exception& error) {
    std::fprintf(stderr, "FortisWire supervisor stopped (%s)\n", error.what());
    return 1;
  }
}
