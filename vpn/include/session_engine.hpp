#pragma once
#include "receiver.hpp"
#include "../fortiswire/include/fortiswire/access.hpp"

namespace vpn::lab {
// One owner, one epoll queue, a contiguous allocation of peer IPv4 addresses.
// The controller provides the credential and its approved certificate together.
// Route checks in Worker still apply to every member of every record.
class SessionEngine {
 public:
  using Address = std::array<Byte, 4>;

 private:
  static uint32_t number(Address a) {
    return (uint32_t(a[0]) << 24) | (uint32_t(a[1]) << 16) | (uint32_t(a[2]) << 8) | a[3];
  }
  static uint32_t checked(uint32_t first, uint32_t count) {
    require(count && count <= 65536 && count - 1 <= UINT32_MAX - first, "peer range");
    return count;
  }
  uint32_t first_, count_;
  AccessPolicy policy_;
  Receiver peers_;
  uint32_t index(Address a) const {
    auto ip = number(a);
    return ip < first_ ? count_ : ip - first_;
  }

 public:
  SessionEngine(uint32_t owner, Address first, uint32_t count, AccessPolicy policy)
      : first_(number(first)), count_(checked(first_, count)), policy_(policy), peers_(owner, count_) {}

  Handle admit(Bytes key, Lease lease, const PeerCertificate& pin, std::unique_ptr<Endpoint> endpoint) {
    auto slot = index(lease.outbound.destination);
    if (slot >= count_ || !canConnect(key, policy_)) return {};
    return peers_.admit(slot, lease, pin, std::move(endpoint));
  }
  Handle renew(Handle old, Bytes key, std::unique_ptr<Endpoint> endpoint) {
    if (!canConnect(key, policy_)) return {};
    return peers_.renew(old, std::move(endpoint));
  }
  bool revoke(Handle h) { return peers_.revoke(h); }
  const Counters& counters() const { return peers_.counters(); }

  // The caller owns the pool. Look up the destination only for newly
  // submitted packets. Never rewrite a queued handle after renewal.
  Handle route(Bytes packet) const {
    if (packet.size() < 20 || packet[0] != 0x45) return {};
    auto slot = index({packet[16], packet[17], packet[18], packet[19]});
    return slot < count_ ? peers_.current(slot) : Handle{};
  }
  size_t transmit(Handle h, const Pool& pool, std::span<const Packet> packets) {
    return peers_.transmit(h, pool, packets);
  }
  template <class Consumer>
  size_t turn(int timeout_ms, Consumer consume) {
    return peers_.turn(timeout_ms, consume);
  }
};
}  // namespace vpn::lab
