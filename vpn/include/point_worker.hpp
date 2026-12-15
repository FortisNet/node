#pragma once
// Explicitly provisioned point-to-point transport. No discovery or route privileges.
// The supervisor passes a nonblocking packet descriptor and controls stdin.
#include "session.hpp"
#include "point_state.hpp"
#include "point_lease.hpp"
#include "exit_route.hpp"
#include <atomic>
#include <charconv>
#include <cstdio>
#include <csignal>
#include <string_view>
#ifdef __linux__
#include <linux/capability.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif

namespace vpn::point {
using namespace vpn::lab;
using namespace std::chrono_literals;
constexpr Route outbound{{192, 0, 2, 1}, {192, 0, 2, 2}};

inline unsigned integer(std::string_view text, unsigned maximum) {
  unsigned value{};
  auto last = text.data() + text.size();
  auto parsed = std::from_chars(text.data(), last, value);
  require(parsed.ec == std::errc{} && parsed.ptr == last && value && value <= maximum, "invalid number");
  return value;
}

inline sockaddr_in address(const char* host, const char* port) {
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

// Optional per-association counters. Count accepted inner IP bytes only.
struct Traffic {
  std::atomic<uint64_t> sent{0}, received{0}, adapter_drops{0};
};

// Embedded clients supply their own control channel and credential directory.
// They never redirect process-wide stdio or change the working directory.
struct Supervisor {
  int input = STDIN_FILENO;
  int output = STDOUT_FILENO;
  std::string directory;
  bool mobile = false;
  bool overlap = false;
  Traffic* traffic = nullptr;
  EVP_PKEY* private_key = nullptr;
  bool mobile_dual = false;
  // Optional second descriptor owned by the embedded controller. A candidate
  // starts on a private datagram socket. Only T can grant it the actual TUN.
  int promoted_adapter = -1;
  void notify(char state) const {
    require(write(output, &state, 1) == 1, "supervisor unavailable");
  }
};

inline void handshake(Endpoint& ep, int fd, int control) {
  auto deadline = Time::now() + 6s;
  for (int i = 0; i < 128 && Time::now() < deadline; ++i) {
    require(ep.step(), "handshake refused");
    if (ep.ready()) return;
    auto wake = ep.wakeup(deadline);
    auto wait = std::chrono::ceil<std::chrono::milliseconds>(wake - Time::now()).count();
    pollfd events[]{{control, POLLIN, 0}, {fd, POLLIN, 0}};
    auto n = poll(events, 2, std::max(0, int(wait)));
    if (n < 0 && errno == EINTR) continue;
    require(n >= 0 && !events[0].revents, "setup cancelled");
    if (Time::now() >= wake) require(ep.on_timeout(), "handshake timer");
  }
  throw std::runtime_error("handshake expired");
}

inline void restrict_worker(int packets) {
#ifdef __linux__
  __user_cap_header_struct hdr{_LINUX_CAPABILITY_VERSION_3, 0};
  __user_cap_data_struct caps[2]{};
  require(!prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) && !syscall(SYS_capset, &hdr, caps), "drop privileges");
#endif
  auto flags = fcntl(packets, F_GETFL);
  require(packets > 2 && flags >= 0 && (flags & O_NONBLOCK), "packet adapter required");
}

// The packet descriptor carries whole datagrams. A full adapter should
// lose only this packet, never block the DTLS control loop. A short write
// or a permanent descriptor error still terminates the worker.
inline void deliver_packet(int fd, Bytes packet, Traffic* traffic = nullptr) {
  auto n = write(fd, packet.data(), packet.size());
  if (n < 0 && errno == EINTR) n = write(fd, packet.data(), packet.size());
  if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS || errno == EINTR)) {
    if (traffic) traffic->adapter_drops.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  require(n == ssize_t(packet.size()), "packet write");
  if (traffic) traffic->received.fetch_add(packet.size(), std::memory_order_relaxed);
}

inline void transfer(bool server, Socket& sock, int packets, bool pooled = false, Byte slot = 0,
                     const PeerCertificate* pinned = nullptr, bool internet = false, const Supervisor& supervisor = {}) {
  require(!internet || pooled, "exit requires a pinned lease");
  const auto* offload = std::getenv("FORTIS_DOCKER_RX_OFFLOAD");
  const bool finish_checksum = internet && server && offload && !std::strcmp(offload, "yes");
  Assignment assignment(server, server && !pooled ? 1 : slot);
  const bool dual = internet && (supervisor.mobile ? supervisor.mobile_dual : dual_stack());
  const auto profile = dual ? fortiswire::Profile::dual : internet ? fortiswire::Profile::internet : pooled ? fortiswire::Profile::pool : fortiswire::Profile::point;
  const auto& prefix = supervisor.directory;
  Credentials credentials(prefix + (server ? "server" : "client"), device_suites(), BufferMode::compact, profile,
                          (prefix + "ca.pem").c_str(), supervisor.private_key);
  std::optional<PeerCertificate> expected;
  if (!pinned) pinned = &expected.emplace((prefix + (server ? "client.pem" : "server.pem")).c_str());
  Endpoint ep(credentials, sock, server);
  handshake(ep, sock.fd(), supervisor.input);
  require(ep.authorized_peer(*pinned), "peer pin");
  auto route = server ? Route{outbound.destination, outbound.source} : outbound;
  Route reverse{route.destination, route.source};
  const auto start = Time::now();
  auto next = start;
  PointState state(server, start);
  using Event = PointState::Event;
  alignas(16) std::array<Byte, 16384> scratch{};
  auto send_control = [&](bool closing = false) {
    auto control = state.message(closing);
    if (!pooled) return ep.write(control);
    std::array<Byte, 8> extended{};
    std::copy(control.begin(), control.end(), extended.begin());
    extended.back() = assignment.slot();
    return ep.write(extended);
  };
  auto transmit = [&](Bytes record) {
    if (record.empty()) return;
    require(ep.write(record), "packet send");
    if (supervisor.traffic)
      supervisor.traffic->sent.fetch_add(record.size() - single_header, std::memory_order_relaxed);
  };
  uint32_t received = 0;
  bool requested = false;
  // Only opportunistically drain a nonblocking adapter. A duplex wakeup
  // gets one record per direction. No packet waits for a batch to fill.
  Drain drain;
  const auto flags = fcntl(packets, F_GETFL);
  const bool burst = flags >= 0 && (flags & O_NONBLOCK);
  while (ep.ready()) {
    auto now = Time::now();
    require(state.valid(now), "lease or peer expired");
    if (supervisor.mobile && !requested && state.refresh_due(now, ep.writes_left(), received)) {
      requested = true;
      if (!supervisor.overlap) require(send_control(true), "close before refresh");
      supervisor.notify('N');
      if (!supervisor.overlap) return;
    }
    if (now >= next) {
      require(send_control(), "control write");
      next = now + state.control_interval(now);
    }
    pollfd fds[]{{supervisor.input, POLLIN, 0}, {sock.fd(), POLLIN, 0}, {state.active() ? packets : -1, POLLIN, 0}};
    auto delay = std::chrono::ceil<std::chrono::milliseconds>(next - now).count();
    auto n = poll(fds, 3, int(delay));
    if (n < 0 && errno == EINTR) continue;
    require(n >= 0, "wait");
    now = Time::now();
    require(state.valid(now), "expired");
    if (fds[0].revents) {
      char command{};
      if (read(supervisor.input, &command, 1) != 1 || command == 'X') {
        send_control(true);
        return;
      }
      if (command == 'T' && supervisor.mobile && !server && pooled && state.active() &&
          supervisor.promoted_adapter >= 0 && packets != supervisor.promoted_adapter) {
        packets = supervisor.promoted_adapter;
        supervisor.notify('T');
        continue; // Discard readiness from the isolated socket.
      }
      // A different gateway has its own lease. Stop consuming packets before
      // acknowledging M, then release this lease when the controller commits.
      if (command == 'M' && supervisor.mobile && !server && pooled && state.active()) {
        supervisor.notify('M');
        pollfd release{supervisor.input, POLLIN, 0};
        char disposition{};
        if (poll(&release, 1, 3000) == 1 && read(supervisor.input, &disposition, 1) == 1 &&
            disposition == 'U' && state.valid(Time::now())) {
          // Controller has joined the failed candidate. No new lease or
          // counter reset. Recheck expiry before reading the adapter again.
          supervisor.notify('U');
          next = Time::now();
          continue;
        }
        send_control(true);
        return;
      }
      // The local controller has authenticated a successor on a different
      // socket. Relinquish the adapter without closing the peer's route.
      if (command == 'H' && !server && pooled && state.active()) {
        supervisor.notify('H');
        // Park the old socket until cutover so a final heartbeat cannot
        // encounter a closed port. No adapter or DTLS I/O after H.
        pollfd release{supervisor.input, POLLIN, 0};
        poll(&release, 1, 6000);
        return;
      }
      require(command == 'G' && state.grant(), "invalid grant");
      next = now;
    }
    for (auto& fd : fds) require(!(fd.revents & (POLLNVAL | POLLERR | POLLHUP)), "descriptor lost");
    if (fds[1].revents & POLLIN) {
      auto data = ep.read(scratch);
      if (data.empty()) continue;
      ++received;
      if (data[0] == 2) {
        if (pooled) {
          require(data.size() == 8 && assignment.observe(data[7], data[2] == 0 && read16(data, 5) == 0),
                  "invalid assignment");
          data = data.first(7);
        }
        switch (state.observe(data, now)) {
          case Event::configure:
            if (pooled) {
              auto assigned = lease_route(assignment.slot());
              route = server ? Route{assigned.destination, assigned.source} : assigned;
              reverse = Route{route.destination, route.source};
            }
            supervisor.notify('P');
            if (pooled && !server) supervisor.notify(char(assignment.slot()));
            break;
          case Event::ready:
            if (supervisor.mobile) {
              const auto suite = ep.data_suite();
              if (suite == name(Suite::aes128)) supervisor.notify('A');
              else if (suite == name(Suite::chacha)) supervisor.notify('C');
#if defined(FW_AEGIS_LOOPBACK) || defined(FW_AEGIS_LONDON)
              else if (suite == experimental::data_cipher) supervisor.notify('L');
#endif
              else require(false, "unsupported mobile cipher");
            }
            supervisor.notify('R');
            next = now;
            break;
          case Event::stop: return;
          case Event::none: break;
        }
      } else if (state.active()) {
        // Exit mode deliberately carries a single member with no padding.
        if (dual && data.size() > single_header && data[single_header] >> 4 == 6) {
          auto packet = decode_v6(data, assignment.slot(), server);
          if (!packet.empty()) deliver_packet(packets, packet, supervisor.traffic);
          continue;
        }
        auto inbound = reverse;
        if (internet && (data.size() < 6 || data[1] != 1 || read16(data, 4) != data.size() - 6 ||
                         !exit_route(inbound, data.subspan(6), server))) continue;
        auto decoded = decode(data, inbound);
        if (!decoded.count || decoded.count > balanced.limit || read16(data, 2)) continue;
        const auto members = std::span(decoded.members).first(decoded.count);
        if (std::any_of(members.begin(), members.end(), [](Bytes p) { return p.size() > inner_mtu; })) continue;
        for (auto p : members) deliver_packet(packets, p, supervisor.traffic);
      }
    }
    if (fds[2].revents & POLLIN) {
      // Inbound views have all been delivered synchronously. Keep headroom
      // beyond the MTU so a truncated oversized datagram is still rejected.
      static_assert(max_packet > inner_mtu);
      // Keep the IPv4 header aligned for checksum and address reads.
      auto frame = std::span(scratch).subspan<16 - single_header>();
      auto buf = frame.subspan<single_header, max_packet>();
      const size_t budget = burst && !fds[1].revents ? std::min<size_t>(4, drain.limit) : 1;
      size_t ready = 0;
      for (; ready < budget; ++ready) {
        auto len = read(packets, buf.data(), buf.size());
        if (len < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) break;
        require(len > 0, "adapter closed");
        if (size_t(len) > inner_mtu) continue;
        if (dual && buf[0] >> 4 == 6) {
          auto record = encode_v6(frame.first(single_header + len), assignment.slot(), !server);
          transmit(record);
          continue;
        }
        auto outbound_route = route;
        if (internet && !exit_route(outbound_route, Bytes(buf).first(len), !server)) continue;
        if (finish_checksum) finish_tcp_checksum(buf.first(len));
        auto record = encode_single_in_place(frame.first(single_header + len), outbound_route);
        transmit(record);
      }
      if (burst && !fds[1].revents) {
        drain.observe(ready);
        drain.limit = std::min<size_t>(4, drain.limit);
      }
    }
  }
  throw std::runtime_error("session ended");
}
}  // namespace vpn::point
