#pragma once
#include "session.hpp"
#include "worker.hpp"
#include <sys/epoll.h>

namespace vpn::lab {
// Linux, one owner thread. Only pre-authorized connected sockets can register.
// Level triggering keeps a busy peer eligible for later turns without draining
// its queue ahead of other peers. The consumer must not reenter this receiver.
class Receiver {
  struct Registration {
    Handle handle{};
    uint32_t serial = 0;
  };
  Worker<Endpoint> worker_;
  std::vector<Registration> registrations_;
  int poller_ = epoll_create1(EPOLL_CLOEXEC);
  Time::time_point sweep_at_{};
  bool watch(uint32_t slot, const Endpoint& ep) {
    auto& reg = registrations_[slot];
    if (ep.owned_fd() < 0 || reg.serial == UINT32_MAX) return false;
    epoll_event event{};
    event.events = EPOLLIN;
    event.data.u64 = (uint64_t(reg.serial + 1) << 32) | slot;
    return epoll_ctl(poller_, EPOLL_CTL_ADD, ep.owned_fd(), &event) == 0;
  }

 public:
  Receiver(uint32_t owner, uint32_t slots) : worker_(owner, slots), registrations_(slots) {
    require(poller_ >= 0, "epoll");
  }
  Receiver(const Receiver&) = delete;
  Receiver& operator=(const Receiver&) = delete;
  ~Receiver() { close(poller_); }
  Handle admit(uint32_t slot, Lease lease, const PeerCertificate& expected, std::unique_ptr<Endpoint> endpoint) {
    if (slot >= registrations_.size() || !endpoint || !endpoint->authorized_server(expected) || !watch(slot, *endpoint))
      return {};
    auto h = worker_.admit(slot, lease, std::move(endpoint));
    // A rejected candidate closes its own socket and drops its epoll watch.
    if (h) {
      auto& reg = registrations_[slot];
      ++reg.serial;
      reg.handle = h;
    }
    return h;
  }
  Handle renew(Handle old, std::unique_ptr<Endpoint> endpoint) {
    if (old.slot >= registrations_.size() || !endpoint || !watch(old.slot, *endpoint)) return {};
    auto h = worker_.renew(old, std::move(endpoint));
    if (h) {
      auto& reg = registrations_[old.slot];
      ++reg.serial;
      reg.handle = h;
    }
    return h;
  }
  const Counters& counters() const { return worker_.counters(); }
  bool revoke(Handle h) { return worker_.revoke(h); }
  size_t transmit(Handle h, const Pool& pool, std::span<const Packet> packets) {
    return worker_.transmit(h, pool, packets);
  }
  template <class Consumer>
  size_t turn(int timeout_ms, Consumer consume) {
    require(timeout_ms >= 0, "wait bound");
    std::array<epoll_event, max_batch> events{};
    auto now = Time::now();
    if (now >= sweep_at_) {
      worker_.sweep(128);
      sweep_at_ = now + std::chrono::milliseconds(10);
    }
    auto wait = std::chrono::ceil<std::chrono::milliseconds>(sweep_at_ - now);
    int n = epoll_wait(poller_, events.data(), int(events.size()), std::min(timeout_ms, int(wait.count())));
    if (n < 0 && errno == EINTR) return 0;
    require(n >= 0, "epoll wait");
    size_t count = 0;
    for (int i = 0; i < n; ++i) {
      auto tag = events[i].data.u64;
      const auto& reg = registrations_.at(uint32_t(tag));
      if (reg.serial != uint32_t(tag >> 32)) continue;
      auto h = reg.handle;
      count += worker_.receive(h, [&](auto packets) { consume(h, packets); });
    }
    return count;
  }
};
}  // namespace vpn::lab
