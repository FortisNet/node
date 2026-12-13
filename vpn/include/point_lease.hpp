#pragma once
#include "record.hpp"
#include <stdexcept>

namespace vpn::point {
// Slot zero is reserved for the legacy fixed pair. The gateway owns .2.
constexpr Byte max_devices = 32;
constexpr Byte client_host(unsigned slot) {
  if (!slot || slot > max_devices) throw std::invalid_argument("invalid device slot");
  return slot == 1 ? 1 : Byte(slot + 1);
}
constexpr Route lease_route(unsigned slot) {
  return {{192, 0, 2, client_host(slot)}, {192, 0, 2, 2}};
}

// The encrypted control extension contains one byte. A new client starts
// unassigned and echoes the authenticated offer before asking for a route.
class Assignment {
  bool server_;
  Byte slot_;

 public:
  Assignment(bool server, Byte slot) : server_(server), slot_(slot) {
    if (server != bool(slot) || slot > max_devices) throw std::invalid_argument("invalid initial slot");
  }
  Byte slot() const { return slot_; }
  bool observe(Byte value, bool initial) {
    if (server_) return value == slot_ || (!value && initial);
    if (!value || value > max_devices || (slot_ && value != slot_)) return false;
    slot_ = value;
    return true;
  }
};
}  // namespace vpn::point
