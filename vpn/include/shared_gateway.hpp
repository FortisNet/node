#pragma once
using namespace vpn;
// Linux only. Included in the daemon's private namespace after Device.
// The parent knows how to configure a TUN, but never parses DTLS data.
// The child owns every association and all packet I/O on one poll loop.
using Scratch = std::array<unsigned char, 16384>;

struct Rights {
  unsigned char slot{};
  iovec data{&slot, 1};
  alignas(cmsghdr) unsigned char ancillary[CMSG_SPACE(sizeof(int))]{};
  msghdr msg{};
  Rights() {
    msg.msg_iov = &data;
    msg.msg_iovlen = 1;
    msg.msg_control = ancillary;
    msg.msg_controllen = sizeof(ancillary);
  }
  void reply(int channel, int fd) {
    auto* h = CMSG_FIRSTHDR(&msg);
    h->cmsg_level = SOL_SOCKET;
    h->cmsg_type = SCM_RIGHTS;
    h->cmsg_len = CMSG_LEN(sizeof(fd));
    std::memcpy(CMSG_DATA(h), &fd, sizeof(fd));
    require(sendmsg(channel, &msg, MSG_NOSIGNAL) == 1, "adapter reply");
  }
  void request(int channel, unsigned index) {
    slot = index + 1;
    require(send(channel, &slot, 1, MSG_NOSIGNAL | MSG_DONTWAIT) == 1, "adapter request");
  }
  int receive(int channel) {
    require(recvmsg(channel, &msg, MSG_CMSG_CLOEXEC | MSG_DONTWAIT) == 1 &&
            !(msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)), "adapter reply");
    auto* h = CMSG_FIRSTHDR(&msg);
    if (!h) return -1;
    require(h->cmsg_level == SOL_SOCKET &&
            h->cmsg_type == SCM_RIGHTS && h->cmsg_len == CMSG_LEN(sizeof(int)), "adapter identity");
    int fd;
    std::memcpy(&fd, CMSG_DATA(h), sizeof(fd));
    return fd;
  }
};

#include "roaming.hpp"

struct Association {
  Socket socket;
  Endpoint ep;
  Assignment assignment;
  std::optional<PointState> state;
  Time::time_point timeout = Time::now() + 6s, wake{};
  unsigned steps = 0;
  const bool dual;

  Association(Socket&& sock, const Credentials& keys, unsigned slot,
              Endpoint::Handle listener = {nullptr, SSL_free})
      : socket(std::move(sock)), ep(keys, socket, true, std::move(listener)), assignment(true, slot),
        dual(keys.profile() == fortiswire::Profile::dual) {}

  void control(Time::time_point now, bool close = false) {
    auto msg = state->message(close);
    std::array<unsigned char, 8> plain{};
    std::copy(msg.begin(), msg.end(), plain.begin());
    // Only advertise a grant after the adapter is installed. Clients can
    // grant first once they have verified the pinned slot.
    if (!close && !state->active()) plain[2] = static_cast<unsigned char>(PointState::Phase::pinned);
    plain.back() = assignment.slot();
    require(ep.write(plain), "gateway control");
    wake = now + state->control_interval(now);
  }

  // Return true once per association, after both grants. No data is
  // delivered to the packet adapter during admission.
  bool advance(short events, const PeerCertificate& pin, Scratch& buf, int tun, bool internet) {
    auto now = Time::now();
    require(!(events & (POLLERR | POLLNVAL | POLLHUP)), "UDP lost");
    if (!state) {
      require(now < timeout, "handshake expired");
      if (!(events & POLLIN) && now < wake) return false;
      if (steps && now >= wake) require(ep.on_timeout(), "handshake timer");
      require(++steps <= 128 && ep.step(), "handshake refused");
      if (!ep.ready()) {
        wake = ep.wakeup(timeout);
        return false;
      }
      require(ep.authorized_peer(pin), "peer pin");
      state.emplace(true, now);
      control(now);
      return false;
    }
    require(ep.ready() && state->valid(now), "expired");
    if (now >= wake) control(now);
    if (!(events & POLLIN)) return false;
    auto data = ep.read(buf);
    if (data.empty()) return false;
    if (data[0] == 2) {
      require(data.size() == 8 && assignment.observe(data[7], !data[2] && !read16(data, 5)), "assignment");
      switch (state->observe(data.first(7), now)) {
        case PointState::Event::configure:
          require(state->grant(), "grant");
          control(now);
          break;
        case PointState::Event::ready: return true;
        case PointState::Event::stop: throw std::runtime_error("peer closed");
        case PointState::Event::none: break;
      }
    } else if (tun >= 0 && state->active()) {
      if (dual && data.size() > single_header && data[single_header] >> 4 == 6) {
        auto packet = decode_v6(data, assignment.slot(), true);
        if (!packet.empty()) deliver_packet(tun, packet);
        return false;
      }
      auto inbound = lease_route(assignment.slot());
      if (internet && (data.size() < 6 || data[1] != 1 || read16(data, 4) != data.size() - 6 ||
                       !exit_route(inbound, data.subspan(6), true))) return false;
      auto decoded = decode(data, inbound);
      if (!decoded.count || decoded.count > balanced.limit || read16(data, 2)) return false;
      auto members = std::span(decoded.members).first(decoded.count);
      for (auto p : members) if (p.size() > inner_mtu) return false;
      for (auto p : members) deliver_packet(tun, p);
    }
    return false;
  }

  void transmit(int tun, Scratch& scratch, bool internet, bool finish, int budget) {
    auto frame = std::span(scratch).subspan<16 - single_header>();
    auto buf = frame.subspan<single_header, max_packet>();
    const auto leased = lease_route(assignment.slot());
    while (budget--) {
      require(state->valid(Time::now()) && ep.ready(), "expired");
      auto n = read(tun, buf.data(), buf.size());
      if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
      require(n > 0, "adapter closed");
      if (size_t(n) > inner_mtu) continue;
      if (dual && buf[0] >> 4 == 6) {
        auto record = encode_v6(frame.first(single_header + n), assignment.slot(), false);
        if (!record.empty()) require(ep.write(record), "packet send");
        continue;
      }
      Route route{leased.destination, leased.source};
      if (internet && !exit_route(route, Bytes(buf).first(n), false)) continue;
      if (internet && finish) finish_tcp_checksum(buf.first(n));
      auto record = encode_single_in_place(frame.first(single_header + n), route);
      if (!record.empty()) require(ep.write(record), "packet send");
    }
  }
};

struct GatewaySlot {
  std::optional<RoamingCookie> cookie;
  std::unique_ptr<Association> current, candidate;
  std::unique_ptr<File> tun;
  Time::time_point earliest{};
  bool enabled = true, registry_fault = false;
  // A slot cannot reuse a request until its single reply is drained. A
  // cancelled candidate leaves a tombstone so late rights are closed.
  bool pending = false;
  Time::time_point deadline{};

  void promote() {
    const auto now = Time::now();
    require(admitted(candidate->assignment.slot() - 1) && candidate->state->valid(now),
            "admission expired");
    candidate->control(now);
    current = std::move(candidate);
    std::fprintf(stderr, "Private point active\n");
  }

  void complete(int fd) {
    std::unique_ptr<File> received;
    if (fd >= 0) received = std::make_unique<File>(fd);
    require(pending, "unexpected adapter reply");
    pending = false;
    if (!candidate) {
      received.reset();
      std::fprintf(stderr, "Late adapter reply discarded\n");
      return;
    }
    try {
      require(received && enabled && Time::now() < deadline, "adapter denied or late");
      tun = std::move(received);
      promote();
    } catch (const std::exception&) {
      tun.reset();
      candidate.reset();
    }
  }

  void retire() {
    if (current) {
      try { current->control(Time::now(), true); } catch (const std::exception&) {}
      current.reset();
    }
    tun.reset();
  }
  void run(Device& d, unsigned i, const Credentials& keys, int channel, pollfd* f,
           Scratch& buf, bool finish) {
    if (!enabled) {
      candidate.reset();
      retire();
      if (f[0].revents & POLLIN) {
        unsigned char discard{};
        recv(d.udp->fd(), &discard, 1, 0);
      }
      return;
    }
    if (current && (f[1].revents || f[2].revents || current->wake <= Time::now())) {
      try {
        require(!(f[2].revents & (POLLERR | POLLNVAL | POLLHUP)), "adapter lost");
        current->advance(f[1].revents, *d.pin, buf, tun->fd, d.internet);
        if (f[2].revents & POLLIN)
          current->transmit(tun->fd, buf, d.internet, finish, f[1].revents ? 1 : 4);
      } catch (const std::exception&) { retire(); }
    }
    if (!pending && !candidate && (f[0].revents & POLLIN)) {
      Endpoint::Handle hello(nullptr, SSL_free);
      if (cookie) {
        earliest = Time::now() + 25ms;
        hello = cookie->listen(*d.udp, keys, d.local);
      }
      if (hello || (!cookie && select_peer(*d.udp, d.allowed))) {
        candidate = std::make_unique<Association>(std::move(*d.udp), keys, i + 1, std::move(hello));
        d.udp.reset();
        earliest = Time::now() + 250ms;
      }
    }
    if (pending) {
      if (candidate && Time::now() >= deadline) {
        candidate.reset();
        std::fprintf(stderr, "Adapter request expired\n");
      }
      return;
    }
    if (candidate && (f[3].revents || candidate->wake <= Time::now())) {
      try {
        if (candidate->advance(f[3].revents, *d.pin, buf, -1, d.internet)) {
          require(admitted(i), "revoked");
          if (tun) {
            promote();
          } else {
            Rights{}.request(channel, i);
            pending = true;
            deadline = Time::now() + 2s;
          }
        }
      } catch (const std::exception& error) {
        std::fprintf(stderr, "Admission ended (%s)\n", error.what());
        candidate.reset();
        if (!current) tun.reset();
      }
    }
    if (!pending && !candidate && !d.udp) {
      d.udp.emplace();
      reusable(*d.udp);
      listen_on(*d.udp, d.local);
    }
  }
};

// Refresh permissions even when there is no traffic. Retire both the
// established flow and any renewal before installing a different pin.
void refresh_pin(Device& device, GatewaySlot& slot, unsigned i) {
  auto id = registry::active(i);
  if (!registry::permitted(i,id)) id.clear();
  if (id != registry::loaded[i]) {
    slot.candidate.reset();
    slot.retire();
    device.pin.reset();
    if (!id.empty()) {
      device.pin.emplace(("pin-" + id + ".pem").c_str());
      require(registry::fingerprint(device.pin->certificate()) == id, "stored pin digest");
    }
    registry::loaded[i] = id;
  }
  slot.enabled = device.pin && device.pin->current();
}

void dispatch(std::vector<Device>& devices, int channel, pid_t parent) {
  const bool internet = devices.front().internet;
  if (!registry::managed) restrict_worker(devices.front().udp->fd());
  Credentials keys("server", device_suites(), BufferMode::compact,
                   internet && dual_stack() ? fortiswire::Profile::dual :
                   internet ? fortiswire::Profile::internet : fortiswire::Profile::pool);
  if (registry::managed) {
    // Load the server key before giving up filesystem and network privileges.
    require(!setgroups(0, nullptr) && !setgid(65533) && !setuid(65533) &&
            !prctl(PR_SET_PDEATHSIG, SIGKILL) && getppid() == parent, "gateway identity");
    restrict_worker(devices.front().udp->fd());
  }
  const char* offload = std::getenv("FORTIS_DOCKER_RX_OFFLOAD");
  const bool finish = offload && !std::strcmp(offload, "yes");
  std::vector<GatewaySlot> slots(devices.size());
  if (registry::managed) {
    keys.configure_listener(RoamingCookie::configure);
    for (size_t i = 0; i < devices.size(); ++i)
      if (devices[i].allowed.roaming) slots[i].cookie.emplace();
  }
  std::vector<pollfd> fds(4 * slots.size() + 1);
  fds.back() = {channel, POLLIN, 0};
  alignas(16) Scratch scratch{};
  auto check = Time::now();
  while (!stopping) {
    auto now = Time::now();
    if (now >= check) {
      registry::refresh_leases();
      for (unsigned i = 0; i < slots.size(); ++i) {
        auto& slot = slots[i];
        if (!registry::managed) {
          slot.enabled = admitted(i);
          continue;
        }
        try {
          refresh_pin(devices[i], slot, i);
          slot.registry_fault = false;
        } catch (const std::runtime_error&) {
          // An unreadable or malformed grant must never retain its previous
          // authority. Keep the broker alive for independently pinned slots.
          if (!slot.registry_fault) std::fprintf(stderr, "Gateway slot disabled: registry error\n");
          slot.registry_fault = true;
          slot.enabled = false;
          slot.candidate.reset();
          slot.retire();
          devices[i].pin.reset();
          registry::loaded[i].clear();
        }
      }
      check = now + 200ms;
    }
    auto until = check;
    for (unsigned i = 0; i < slots.size(); ++i) {
      auto& s = slots[i];
      auto* f = &fds[i * 4];
      auto& sock = devices[i].udp;
      f[0] = {sock && !s.pending && now >= s.earliest ? sock->fd() : -1, POLLIN, 0};
      f[1] = {s.current ? s.current->socket.fd() : -1, POLLIN, 0};
      f[2] = {s.tun ? s.tun->fd : -1, POLLIN, 0};
      f[3] = {s.candidate && !s.pending ? s.candidate->socket.fd() : -1, POLLIN, 0};
      if (sock && s.earliest > now) until = std::min(until, s.earliest);
      if (s.current) until = std::min(until, s.current->wake);
      if (s.candidate) until = std::min(until, s.pending ? s.deadline : s.candidate->wake);
      if (!s.enabled && (s.current || s.candidate)) until = now;
    }
    auto ms = std::chrono::ceil<std::chrono::milliseconds>(until - now).count();
    int n = poll(fds.data(), fds.size(), std::max(0, int(ms)));
    if (n < 0 && errno == EINTR) continue;
    require(n >= 0, "gateway poll");
    if ((fds.back().revents & (POLLHUP | POLLERR | POLLNVAL)) || stopping) break;
    for (unsigned i = 0; i < slots.size(); ++i)
      slots[i].run(devices[i], i, keys, channel, &fds[4 * i], scratch, finish);
    // Finish after consuming the readiness snapshot for the previous owners.
    if (fds.back().revents & POLLIN) {
      Rights reply;
      int fd = reply.receive(channel);
      require(reply.slot && reply.slot <= slots.size(), "adapter slot");
      slots[reply.slot - 1].complete(fd);
    }
  }
  for (auto& s : slots) s.retire();
}

void shared_gateway(std::vector<Device>& devices) {
  for (auto& d : devices) reusable(*d.udp);
  int pair[2];
  require(!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair), "gateway channel");
  File supervisor(pair[0]), worker(pair[1]);
  auto parent = getpid();
  auto pid = fork();
  require(pid >= 0, "gateway fork");
  if (!pid) {
    supervisor.reset();
    if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != parent) _exit(2);
    try {
      dispatch(devices, worker.fd, parent);
      _exit(0);
    } catch (const std::exception& e) {
      std::fprintf(stderr, "Gateway stopped (%s)\n", e.what());
      _exit(1);
    }
  }
  worker.reset();
  for (auto& d : devices) d.udp.reset();
  Child child(pid);
  while (!stopping) {
    pollfd p{supervisor.fd, POLLIN, 0};
    int n = poll(&p, 1, 250);
    if (!n || (n < 0 && errno == EINTR)) continue;
    unsigned char slot{};
    require(n > 0 && recv(supervisor.fd, &slot, 1, 0) == 1 && slot && slot <= devices.size(),
            "gateway worker lost");
    try {
      registry::refresh_leases();
      require(admitted(slot - 1), "revoked");
      Adapter tun(slot - 1);
      tun.activate(slot, devices.front().internet && dual_stack());
      Rights reply;
      reply.slot = slot;
      reply.reply(supervisor.fd, tun.fd());
    } catch (const std::exception&) {
      require(send(supervisor.fd, &slot, 1, MSG_NOSIGNAL) == 1, "gateway denied");
    }
  }
  supervisor.reset();
}
