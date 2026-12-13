// Explicitly provisioned point-to-point transport. No discovery or route privileges.
// The supervisor passes a nonblocking packet descriptor and controls stdin.
#include "session.hpp"
#include "point_state.hpp"
#include <charconv>
#include <cstdio>
#include <csignal>
#include <string_view>
#ifdef __linux__
#include <linux/capability.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif

namespace {
using namespace vpn;
using namespace vpn::lab;
using namespace std::chrono_literals;
constexpr Route outbound{{192, 0, 2, 1}, {192, 0, 2, 2}};

unsigned integer(std::string_view text, unsigned maximum) {
  unsigned value{};
  auto last = text.data() + text.size();
  auto parsed = std::from_chars(text.data(), last, value);
  require(parsed.ec == std::errc{} && parsed.ptr == last && value && value <= maximum, "invalid number");
  return value;
}

sockaddr_in address(const char* host, const char* port) {
  sockaddr_in result{};
#ifdef __APPLE__
  result.sin_len = sizeof(result);
#endif
  result.sin_family = AF_INET;
  result.sin_port = htons(integer(port, 65535));
  require(inet_pton(AF_INET, host, &result.sin_addr) == 1, "literal IPv4 required");
  auto ip = ntohl(result.sin_addr.s_addr);
  require(ip >= 0x01000000 && ip < 0xe0000000 && (ip >> 8) != 0xc00002, "invalid outer address");
  return result;
}

void notify(char state) {
  require(write(STDOUT_FILENO, &state, 1) == 1, "supervisor unavailable");
}

void handshake(Endpoint& ep, int fd) {
  auto deadline = Time::now() + 6s;
  for (int i = 0; i < 128 && Time::now() < deadline; ++i) {
    require(ep.step(), "handshake refused");
    if (ep.ready()) return;
    auto wake = ep.wakeup(deadline);
    auto wait = std::chrono::ceil<std::chrono::milliseconds>(wake - Time::now()).count();
    pollfd events[]{{0, POLLIN, 0}, {fd, POLLIN, 0}};
    auto n = poll(events, 2, std::max(0, int(wait)));
    if (n < 0 && errno == EINTR) continue;
    require(n >= 0 && !events[0].revents, "setup cancelled");
    if (Time::now() >= wake) require(ep.on_timeout(), "handshake timer");
  }
  throw std::runtime_error("handshake expired");
}

void run(bool server, const sockaddr_in& local, const sockaddr_in& remote, int packets) {
#ifdef __linux__
  __user_cap_header_struct hdr{_LINUX_CAPABILITY_VERSION_3, 0};
  __user_cap_data_struct caps[2]{};
  require(!prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) && !syscall(SYS_capset, &hdr, caps), "drop privileges");
#endif
  auto flags = fcntl(packets, F_GETFL);
  require(packets > 2 && flags >= 0 && (flags & O_NONBLOCK), "packet adapter required");
  require(local.sin_addr.s_addr != remote.sin_addr.s_addr || local.sin_port != remote.sin_port, "same endpoint");
  Socket sock;
  require(bind(sock.fd(), reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == 0 &&
              connect(sock.fd(), reinterpret_cast<const sockaddr*>(&remote), sizeof(remote)) == 0, "endpoint");
  Credentials credentials(server ? "server" : "client", Suite::aes128, BufferMode::compact, fortiswire::Profile::point);
  PeerCertificate expected(server ? "client.pem" : "server.pem");
  Endpoint ep(credentials, sock, server);
  handshake(ep, sock.fd());
  require(ep.authorized_peer(expected), "peer pin");
  auto route = server ? Route{outbound.destination, outbound.source} : outbound;
  const Route reverse{route.destination, route.source};
  const auto start = Time::now();
  auto next = start;
  PointState state(server, start);
  using Event = PointState::Event;
  Pool pool;
  Buffer encoded;
  std::array<Byte, 16384> scratch{};
  while (ep.ready()) {
    auto now = Time::now();
    require(state.valid(now), "lease or peer expired");
    if (now >= next) {
      require(ep.write(state.message()), "control write");
      next = now + (state.active() ? 1s : 200ms);
    }
    pollfd fds[]{{0, POLLIN, 0}, {sock.fd(), POLLIN, 0}, {state.active() ? packets : -1, POLLIN, 0}};
    auto delay = std::chrono::ceil<std::chrono::milliseconds>(next - now).count();
    auto n = poll(fds, 3, int(delay));
    if (n < 0 && errno == EINTR) continue;
    require(n >= 0, "wait");
    now = Time::now();
    require(state.valid(now), "expired");
    if (fds[0].revents) {
      char command{};
      if (read(0, &command, 1) != 1 || command == 'X') {
        ep.write(state.message(true));
        return;
      }
      require(command == 'G' && state.grant(), "invalid grant");
      next = now;
    }
    for (auto& fd : fds) require(!(fd.revents & (POLLNVAL | POLLERR | POLLHUP)), "descriptor lost");
    if (fds[1].revents & POLLIN) {
      auto data = ep.read(scratch);
      if (data.empty()) continue;
      if (data[0] == 2) {
        switch (state.observe(data, now)) {
          case Event::configure: notify('P'); break;
          case Event::ready: notify('R'); next = now; break;
          case Event::stop: return;
          case Event::none: break;
        }
      } else if (state.active()) {
        auto decoded = decode(data, reverse);
        if (!decoded.count || decoded.count > balanced.limit || read16(data, 2)) continue;
        const auto members = std::span(decoded.members).first(decoded.count);
        if (std::any_of(members.begin(), members.end(), [](Bytes p) { return p.size() > inner_mtu; })) continue;
        for (auto p : members) {
          require(write(packets, p.data(), p.size()) == ssize_t(p.size()), "packet write");
        }
      }
    }
    if (fds[2].revents & POLLIN) {
      auto& buf = pool.writable(0);
      auto len = read(packets, buf.data(), buf.size());
      if (len < 0 && (errno == EINTR || errno == EAGAIN)) continue;
      require(len > 0, "adapter closed");
      if (size_t(len) > inner_mtu) continue;
      Packet item{0, uint16_t(len)};
      auto r = encode(pool, std::span(&item, 1), route, single, encoded);
      if (r.count) require(ep.write(Bytes(encoded).first(r.length)), "packet send");
    }
  }
  throw std::runtime_error("session ended");
}
}  // namespace

int main(int argc, char** argv) {
  std::signal(SIGPIPE, SIG_IGN);
  try {
    require(argc == 7 && (!std::strcmp(argv[1], "client") || !std::strcmp(argv[1], "server")), "role and endpoints");
    run(std::string_view(argv[1]) == "server", address(argv[2], argv[3]), address(argv[4], argv[5]),
        integer(argv[6], 1048575));
  } catch (const std::exception& error) {
    std::fprintf(stderr, "FortisWire link stopped (%s)\n", error.what());
    return 1;
  }
}
