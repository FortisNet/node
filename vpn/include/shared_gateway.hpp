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
  int request(int channel, unsigned index) {
    slot = index + 1;
    require(send(channel, &slot, 1, MSG_NOSIGNAL) == 1 &&
            recvmsg(channel, &msg, MSG_CMSG_CLOEXEC) == 1, "adapter request");
    auto* h = CMSG_FIRSTHDR(&msg);
    if (!h) return -1;
    require(slot == index + 1 && !(msg.msg_flags & MSG_CTRUNC) && h->cmsg_level == SOL_SOCKET &&
            h->cmsg_type == SCM_RIGHTS && h->cmsg_len == CMSG_LEN(sizeof(int)), "adapter identity");
    int fd;
    std::memcpy(&fd, CMSG_DATA(h), sizeof(fd));
    return fd;
  }
};

struct Association {
  Socket socket;
  Endpoint ep;
  Assignment assignment;
  std::optional<PointState> state;
  Time::time_point timeout = Time::now() + 6s, wake{};
  unsigned steps = 0;
  const bool dual;

  Association(Socket&& sock, const Credentials& keys, unsigned slot)
      : socket(std::move(sock)), ep(keys, socket, true), assignment(true, slot),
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
  std::unique_ptr<Association> current, candidate;
  std::unique_ptr<File> tun;
  Time::time_point earliest{};
  bool enabled = true;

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
    if (!candidate && (f[0].revents & POLLIN) && select_peer(*d.udp, d.allowed)) {
      candidate = std::make_unique<Association>(std::move(*d.udp), keys, i + 1);
      d.udp.reset();
      earliest = Time::now() + 250ms;
    }
    if (candidate && (f[3].revents || candidate->wake <= Time::now())) {
      try {
        if (candidate->advance(f[3].revents, *d.pin, buf, -1, d.internet)) {
          require(admitted(i), "revoked");
          if (!tun) tun = std::make_unique<File>(Rights{}.request(channel, i));
          // Single owner. Never consume a readiness event belonging to
          // the previous socket after exchanging the association.
          candidate->control(Time::now());
          current = std::move(candidate);
          std::fprintf(stderr, "Private point active\n");
        }
      } catch (const std::exception& error) {
        std::fprintf(stderr, "Admission ended (%s)\n", error.what());
        candidate.reset();
        if (!current) tun.reset();
      }
    }
    if (!candidate && !d.udp) {
      d.udp.emplace();
      reusable(*d.udp);
      listen_on(*d.udp, d.local);
    }
  }
};

void dispatch(std::vector<Device>& devices, int channel) {
  const bool internet = devices.front().internet;
  Credentials keys("server", device_suites(), BufferMode::compact,
                   internet && dual_stack() ? fortiswire::Profile::dual :
                   internet ? fortiswire::Profile::internet : fortiswire::Profile::pool);
  const char* offload = std::getenv("FORTIS_DOCKER_RX_OFFLOAD");
  const bool finish = offload && !std::strcmp(offload, "yes");
  std::vector<GatewaySlot> slots(devices.size());
  std::vector<pollfd> fds(4 * slots.size() + 1);
  fds.back() = {channel, POLLIN, 0};
  alignas(16) Scratch scratch{};
  auto check = Time::now();
  while (!stopping) {
    auto now = Time::now();
    if (now >= check) {
      for (unsigned i = 0; i < slots.size(); ++i) slots[i].enabled = admitted(i);
      check = now + 200ms;
    }
    auto until = check;
    for (unsigned i = 0; i < slots.size(); ++i) {
      auto& s = slots[i];
      auto* f = &fds[i * 4];
      auto& sock = devices[i].udp;
      f[0] = {sock && now >= s.earliest ? sock->fd() : -1, POLLIN, 0};
      f[1] = {s.current ? s.current->socket.fd() : -1, POLLIN, 0};
      f[2] = {s.tun ? s.tun->fd : -1, POLLIN, 0};
      f[3] = {s.candidate ? s.candidate->socket.fd() : -1, POLLIN, 0};
      if (s.current) until = std::min(until, s.current->wake);
      if (s.candidate) until = std::min(until, s.candidate->wake);
      if (!s.enabled && (s.current || s.candidate)) until = now;
    }
    auto ms = std::chrono::ceil<std::chrono::milliseconds>(until - now).count();
    int n = poll(fds.data(), fds.size(), std::max(0, int(ms)));
    if (n < 0 && errno == EINTR) continue;
    require(n >= 0, "gateway poll");
    if (fds.back().revents || stopping) break;
    for (unsigned i = 0; i < slots.size(); ++i)
      slots[i].run(devices[i], i, keys, channel, &fds[4 * i], scratch, finish);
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
      restrict_worker(devices.front().udp->fd());
      dispatch(devices, worker.fd);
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
