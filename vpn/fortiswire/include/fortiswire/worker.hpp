#pragma once
#include "record.hpp"
#include <chrono>
#include <limits>
#include <memory>
#include <vector>

namespace vpn {
// Local handles come only from trusted control-plane registration, never from a packet.
struct Handle {
  uint32_t worker = 0, slot = 0;
  uint64_t generation = 0;
  explicit operator bool() const { return generation != 0; }
};
struct Counters {
  uint64_t sent = 0, delivered = 0, denied = 0, malformed = 0, write_failures = 0;
};

using Clock = std::chrono::steady_clock;
struct Lease {
  Route outbound;
  Clock::time_point until;
  Policy policy;
  Carrier carrier = Carrier::datagram;
};
template <class Transport, class Timer = Clock>
class Worker {
  struct Slot {
    std::unique_ptr<Transport> session;
    uint64_t generation = 0;
    Lease lease{};
  };
  uint32_t owner_;
  std::vector<Slot> slots_;
  Counters counters_{};
  size_t sweep_ = 0;
  Buffer plain_{};
  std::array<Byte, 16384> scratch_{};
  Slot* find(Handle h) {
    if (!h || h.worker != owner_ || h.slot >= slots_.size()) return nullptr;
    Slot& s = slots_[h.slot];
    if (!s.session || s.generation != h.generation) return nullptr;
    if (Timer::now() >= s.lease.until || !s.session->ready()) {
      s.session.reset();
      return nullptr;
    }
    return &s;
  }

 public:
  static constexpr size_t slot_bytes = sizeof(Slot);
  Worker(uint32_t owner, uint32_t capacity) : owner_(owner), slots_(capacity) {}
  Worker(const Worker&) = delete;
  Worker& operator=(const Worker&) = delete;
  const Counters& counters() const { return counters_; }

  // Owner-only lookup for trusted local routing and polling. A caller
  // holding an old handle must still use that exact generation.
  Handle current(uint32_t index) const {
    if (index >= slots_.size()) return {};
    const auto& slot = slots_[index];
    if (!slot.session || Timer::now() >= slot.lease.until || !slot.session->ready()) return {};
    return {owner_, index, slot.generation};
  }
  uint64_t next_generation(uint32_t index) const {
    return index < slots_.size() ? slots_[index].generation + 1 : 0;
  }

  // Call during idle turns too, so cold expired sessions release their secrets.
  size_t sweep(size_t budget) {
    size_t removed = 0;
    const auto now = Timer::now();
    for (size_t i = 0; i < std::min(budget, slots_.size()); ++i) {
      Slot& s = slots_[sweep_];
      if (s.session && (now >= s.lease.until || !s.session->ready())) {
        s.session.reset();
        ++removed;
      }
      if (++sweep_ == slots_.size()) sweep_ = 0;
    }
    return removed;
  }
  // Transport must already be mutually authenticated. Its bound socket outlives the lease.
  Handle admit(uint32_t index, Lease lease, std::unique_ptr<Transport> session) {
    if ((lease.carrier == Carrier::stream && (lease.policy.limit != 1 || lease.policy.bucket)) ||
        lease.carrier != Transport::carrier || index >= slots_.size() || !session || !session->ready() ||
        !lease.policy.supported() || lease.until <= Timer::now())
      return {};
    Slot& s = slots_[index];
    if (s.generation == std::numeric_limits<uint64_t>::max()) return {};
    if (s.session && s.lease.until > Timer::now() && s.session->ready()) return {};
    s.session = std::move(session);
    s.lease = lease;
    return {owner_, index, ++s.generation};
  }
  // Single-owner handover. Preserve the lease and policy, even when the new
  // transport has a later cryptographic deadline. Never reuse an old handle.
  Handle renew(Handle current, std::unique_ptr<Transport> replacement) {
    Slot* s = find(current);
    if (!s || !replacement || !replacement->ready() || s->generation == std::numeric_limits<uint64_t>::max() ||
        !s->session->same_association(*replacement) || Timer::now() >= s->lease.until)
      return {};
    s->session = std::move(replacement);
    return {owner_, current.slot, ++s->generation};
  }
  // Synchronous owner-only configuration. No transport pointer escapes the call.
  template <class Configure>
  bool configure(Handle h, Configure apply) {
    Slot* slot = find(h);
    if (!slot) return false;
    apply(*slot->session);
    return true;
  }
  bool revoke(Handle h) {
    Slot* s = find(h);
    if (!s) return false;
    s->session.reset();
    return true;
  }
 private:
  size_t send_record(Slot& slot, size_t budget, const Pool& pool, std::span<const Packet> ready) {
    auto r = encode(pool, ready, slot.lease.outbound, slot.lease.policy, std::span(plain_).first(budget));
    if (!r.count) {
      ++counters_.malformed;
      return 0;
    }
    if (Timer::now() >= slot.lease.until || !slot.session->write(Bytes(plain_).first(r.length))) {
      ++counters_.write_failures;
      slot.session.reset();
      return 0;
    }
    counters_.sent += r.count;
    return r.count;
  }

 public:
  // Process at most one record per turn. The caller owns the remaining descriptors.
  size_t transmit(Handle h, const Pool& pool, std::span<const Packet> ready) {
    Slot* s = find(h);
    if (!s) {
      ++counters_.denied;
      return 0;
    }
    return send_record(*s, std::min(max_plain, s->session->capacity()), pool, ready);
  }

  // One owner, no callbacks or handover within a drain. The transport must
  // enforce its current capacity and lifetime on each write. A failure can
  // follow an already sent prefix, so the caller must never replay the drain.
  bool transmit_drain(Handle h, const Pool& pool, std::span<const Packet> ready) {
    if (ready.empty() || ready.size() > max_batch) return false;
    Slot* s = find(h);
    if (!s) {
      ++counters_.denied;
      return false;
    }
    const auto budget = std::min(max_plain, s->session->capacity());
    while (!ready.empty()) {
      auto sent = send_record(*s, budget, pool, ready);
      if (!sent) return false;
      ready = ready.subspan(sent);
    }
    return true;
  }
  // A synchronous, non-reentrant consumer may borrow views only for this call.
  template <class Consumer>
  size_t receive(Handle h, Consumer consume) {
    Slot* s = find(h);
    if (!s) {
      ++counters_.denied;
      return 0;
    }
    auto bytes = s->session->read(scratch_);
    if (bytes.empty()) return 0;
    const auto& r = s->lease.outbound;
    auto d = decode(bytes, {r.destination, r.source});
    const auto policy = s->lease.policy;
    if (!d.count || d.count > policy.limit || (!policy.bucket && read16(bytes, 2))) {
      ++counters_.malformed;
      return 0;
    }
    if (Timer::now() >= s->lease.until) {
      ++counters_.denied;
      return 0;
    }
    consume(std::span<const Bytes>(d.members).first(d.count));
    counters_.delivered += d.count;
    return d.count;
  }
};
}  // namespace vpn
