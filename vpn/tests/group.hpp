#pragma once
#include "child.hpp"
#include <memory>
#include <vector>

namespace vpn::lab {
// Disposable lab only. Caller pauses the generator and drains all deliveries
// before replacing a generation. Never reuse a failed group's TUN queues.
class Group {
  struct Lane {
    Link link;
    Child server, client;
    Lane(int left, int right) : server("server", link.b.fd(), right), client("client", link.a.fd(), left) {
      require(server.ready() && client.ready(), "generation authentication");
    }
  };
  std::vector<std::unique_ptr<Lane>> lanes_;
  Steady::time_point expiry_;
  bool active_ = false;

 public:
  template <class Device>
  Group(Device& left, Device& right, size_t count, Steady::time_point expiry) : expiry_(expiry) {
    require(count && count <= 2 && expiry > Steady::now(), "group lease");
    for (size_t i = 0; i < count; ++i) lanes_.push_back(std::make_unique<Lane>(left.fd(i), right.fd(i)));
  }
  Group(const Group&) = delete;
  ~Group() { stop(); }
  void stop() {
    // Notify every role before waiting for any role.
    for (auto& l : lanes_)
      for (auto* c : {&l->server, &l->client}) shutdown(c->channel, SHUT_RDWR);
    lanes_.clear();
    active_ = false;
  }
  bool healthy(int timeout = 0) {
    if (lanes_.empty()) return false;
    pollfd fds[4]{};
    int n = 0;
    for (auto& l : lanes_)
      for (auto* c : {&l->server, &l->client}) fds[n++] = {c->channel, POLLIN, 0};
    if (poll(fds, n, timeout) == 0 && Steady::now() < expiry_) return true;
    stop();
    return false;
  }
  void activate() {
    require(!active_ && healthy(), "generation unavailable");
    try {
      for (auto& l : lanes_) {
        l->server.activate(expiry_);
        l->client.activate(expiry_);
      }
      active_ = true;
    } catch (...) {
      stop();
      throw;
    }
  }
  template <class Device>
  void renew(Device& left, Device& right) {
    require(active_ && healthy(), "inactive generation");
    Group next(left, right, lanes_.size(), expiry_);
    require(healthy() && next.healthy(), "generation lost");
    stop();
    lanes_.swap(next.lanes_);
    activate();
  }
  pid_t first_worker() const { return lanes_.at(0)->server.pid; }
};
}  // namespace vpn::lab
