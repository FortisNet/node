#pragma once
#include "record.hpp"
#include <chrono>
#include <stdexcept>

namespace vpn::lab {
// The caller must verify the DTLS certificate and provisioned pin first.
// Sequence numbers are scoped to a single short-lived DTLS association.
class PointState {
 public:
  using Instant = std::chrono::steady_clock::time_point;
  enum class Event { none, configure, ready, stop };
  enum class Phase : Byte { pinned, granted, closed };

 private:
  bool server_, offered_ = false, granted_ = false, active_ = false;
  uint16_t sent_ = 0, received_ = 0, ack_ = 0;
  Instant start_, last_ack_;

 public:
  PointState(bool server, Instant start) : server_(server), start_(start), last_ack_(start) {}
  bool active() const { return active_; }
  std::chrono::milliseconds control_interval(Instant now) const {
    using namespace std::chrono_literals;
    // A lost control in either direction can stall a round trip. Probe
    // more often only while waiting for a fresh authenticated acknowledgement.
    if (!active_) return 200ms;
    return now - last_ack_ >= 2500ms ? 250ms : 1000ms;
  }
  bool valid(Instant now) const {
    using namespace std::chrono_literals;
    return now < start_ + 4min && now < last_ack_ + 6s && (active_ || now < start_ + 6s);
  }
  // Received records are a lower bound on peer writes when packets are lost.
  bool refresh_due(Instant now, uint32_t writes_left, uint32_t received) const {
    using namespace std::chrono_literals;
    constexpr uint32_t reserve = 1u << 16;
    return !server_ && active_ && valid(now) &&
           (now >= start_ + 210s || writes_left <= reserve || received >= (1u << 20) - reserve);
  }
  bool grant() {
    if (!offered_ || granted_) return false;
    granted_ = true;
    return true;
  }
  std::array<Byte, 7> message(bool stop = false) {
    if (sent_ == UINT16_MAX) throw std::runtime_error("control limit");
    auto phase = stop ? Phase::closed : (granted_ ? Phase::granted : Phase::pinned);
    std::array<Byte, 7> control{2, Byte(server_), Byte(phase)};
    write16(control, 3, ++sent_);
    write16(control, 5, received_);
    return control;
  }
  Event observe(Bytes data, Instant now) {
    if (!valid(now) || data.size() != 7 || data[0] != 2 || data[1] != Byte(!server_) ||
        data[2] >= Byte(Phase::closed)) return Event::stop;
    auto peer = read16(data, 3), ack = read16(data, 5);
    if (!peer || ack > sent_) return Event::stop;
    if (peer <= received_) return Event::none;
    received_ = peer;
    if (ack > ack_) {
      ack_ = ack;
      last_ack_ = now;
    }
    if (!offered_ && ack_) {
      offered_ = true;
      return Event::configure;
    }
    if (granted_ && data[2] == Byte(Phase::granted) && !active_) {
      active_ = true;
      return Event::ready;
    }
    return Event::none;
  }
};
}  // namespace vpn::lab
